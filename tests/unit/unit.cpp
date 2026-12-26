#include "unit.hpp"

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dlfcn.h>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>

#include "fonts/poppins_12.hpp"
#include "fonts/poppins_8.hpp"

namespace fs = std::filesystem;
using std::chrono::steady_clock;

static constexpr auto TIMEOUT = std::chrono::seconds(20); // for a loaded machine: it normally takes milliseconds

// ------------------------------------------------------------
// Tests
// ------------------------------------------------------------

struct failure : std::runtime_error {
  using runtime_error::runtime_error;
};

static std::vector<std::pair<std::string, void (*)()>> &registry() {
  static std::vector<std::pair<std::string, void (*)()>> tests;
  return tests;
}

test_registration::test_registration(const char *name, void (*function)()) {
  registry().emplace_back(name, function);
}

void check(const bool condition, const std::string &message) {
  if (!condition)
    throw failure(message);
}

std::string to_text(const std::string &value) {
  std::string result = "\"";
  for (const char c : value)
    result += static_cast<unsigned char>(c) < ' ' ? '~' : c;
  return result + "\"";
}

std::string to_text(const std::vector<std::string> &values) {
  std::string result = "[";
  for (const std::string &value : values)
    result += (result.size() > 1 ? ", " : "") + to_text(value);
  return result + "]";
}

static void real_sleep_ms(const long ms) {
  const timespec duration{ 0, ms * 1000000 };
  nanosleep(&duration, nullptr);
}

void wait_until(const std::function<bool()> &condition, const std::string &what) {
  for (const auto deadline = steady_clock::now() + TIMEOUT; !condition(); real_sleep_ms(2))
    check(steady_clock::now() < deadline, "timed out waiting for " + what);
}

std::string write_file(const std::string &name, const std::string &content, const bool executable) {
  const fs::path path = fs::current_path() / name;
  std::ofstream(path) << content;
  chmod(path.c_str(), executable ? 0755 : 0644);
  return path;
}

std::string read_file(const std::string &path) {
  std::stringstream content;
  content << std::ifstream(path).rdbuf();
  return content.str();
}

bool is_gone(const int pid) {
  const std::string stat = read_file("/proc/" + std::to_string(pid) + "/stat");
  const size_t name_end = stat.rfind(") ");
  return name_end == std::string::npos || stat[name_end + 2] == 'Z';
}

void check_killed(const std::string &pid_file, const size_t count, const std::function<void()> &while_waiting) {
  std::vector<int> pids;
  std::istringstream stream(read_file(pid_file));
  for (int pid; stream >> pid;)
    pids.push_back(pid);
  check_equal(pids.size(), count, "number of processes");

  const auto all_gone = [&] {
    if (while_waiting)
      while_waiting();
    return std::all_of(pids.begin(), pids.end(), is_gone);
  };
  std::string error;
  try {
    wait_until(all_gone, "the child processes to be killed");
  } catch (const failure &e) {
    error = e.what();
  }
  fakes::unprivileged = false;
  for (const int pid : pids) {
    if (!is_gone(pid))
      kill(pid, SIGKILL);
  }
  check(error.empty(), error);
}

int main(const int argc, char **argv) {
  if (argc != 2) {
    fprintf(stderr, "Usage: %s --list|<test>\n", argv[0]);
    return 2;
  }
  if (std::string(argv[1]) == "--list") {
    for (const auto &[name, function] : registry())
      puts(name.c_str());
    return 0;
  }
  for (const auto &[name, function] : registry()) {
    if (name != argv[1])
      continue;
    int code = 0;
    try {
      function();
    } catch (const std::exception &e) {
      printf("%s\n", e.what());
      if (const auto &modem = fakes::current_modem) {
        std::string commands;
        for (const std::string &command : modem->commands())
          commands += (commands.empty() ? "" : ", ") + command;
        printf("AT commands: %s\n", commands.c_str());
      }
      code = 1;
    }
    fflush(stdout);
    // The apps leave some threads running, that may be waiting for the modem
    _exit(code);
  }
  fprintf(stderr, "Unknown test: %s\n", argv[1]);
  return 2;
}

// ------------------------------------------------------------
// Display controller
// ------------------------------------------------------------

fake_controller::fake_controller(const bool small) : small(small), fonts{ &fonts::Poppins_12, &fonts::Poppins_8 } {
  const size_t size = Clay_MinMemorySize();
  clay_memory = std::make_unique<uint8_t[]>(size);
  Clay_Initialize(Clay_CreateArenaWithCapacityAndMemory(size, clay_memory.get()),
                  { 128, small ? 64.0f : 128.0f },
                  { [](const Clay_ErrorData error) {
                     fprintf(stderr, "clay error: %.*s\n", error.errorText.length, error.errorText.chars);
                   },
                    nullptr });
  Clay_SetMeasureTextFunction(
    [](const Clay_StringSlice text, Clay_TextElementConfig *config, void *userptr) {
      const auto [width, height] = static_cast<fake_controller *>(userptr)->clay_measure_text(
        text.chars, static_cast<size_t>(text.length), config);
      return Clay_Dimensions{ width, height };
    },
    this);
}

fake_controller::~fake_controller() {
  leave();
  if (descriptor.on_teardown)
    descriptor.on_teardown(app, this);
  Clay_SetCurrentContext(nullptr); // it's in our memory
}

void fake_controller::load(const std::string &name) {
  for (const auto &entry : fs::directory_iterator(APPS_DIR)) {
    if (!entry.path().filename().string().ends_with("-" + name + ".so"))
      continue;
    void *library = dlopen(entry.path().c_str(), RTLD_NOW | RTLD_LOCAL);
    check(library != nullptr, "cannot load " + name + ": " + (library ? "" : dlerror()));
    const auto register_app = reinterpret_cast<app_descriptor_t *(*) (app_api_t, void **)>(
      dlsym(library, REGISTER_APP_FN_NAME));
    check(register_app != nullptr, name + " is not an app");
    descriptor = *register_app(this, &app);
    return;
  }
  throw failure("no such app: " + name);
}

bool fake_controller::load_script(const std::string &binding,
                                  const std::string &file_name,
                                  const std::string &content,
                                  const bool executable) {
  const std::string path = write_file(file_name, content, executable);
  load(binding);
  const auto [loader, userptr] = loaders.at(fs::path(path).extension());
  const app_descriptor *script = loader(userptr, this, path.c_str(), &app);
  descriptor = script ? *script : app_descriptor{};
  return script != nullptr;
}

void fake_controller::enter() {
  active = true;
  fatal_message.clear();
  descriptor.on_enter(app, this);
}

void fake_controller::leave() {
  if (std::exchange(active, false) && descriptor.on_leave)
    descriptor.on_leave(app, this);
}

void fake_controller::close_with_error(const std::string &message) {
  fatal_message = message;
  leave();
}

void fake_controller::advance(const uint32_t ms) {
  for (const uint64_t end = now + ms; now < end;) {
    now = std::min<uint64_t>(now + 10, end);
    for (auto it = timers.begin(); it != timers.end();) {
      if (!it->cancelled && now >= it->due) {
        it->callback();
        it->due = now + it->interval;
        it->cancelled |= !it->repeat;
      }
      it = it->cancelled ? timers.erase(it) : std::next(it);
    }
  }
}

size_t fake_controller::active_timers() const {
  return static_cast<size_t>(std::count_if(timers.begin(), timers.end(), [](const timer &t) { return !t.cancelled; }));
}

void fake_controller::wait(const std::function<bool()> &condition, const std::string &what) {
  try {
    wait_until(
      [&] {
        if (condition())
          return true;
        advance(10);
        return condition();
      },
      what);
  } catch (const failure &e) {
    throw failure(e.what() + (active ? ", the screen shows " + to_text(screen.text)
                                     : ", but the app was closed with error " + to_text(fatal_message)));
  }
}

void fake_controller::wait_text(const std::string &text) {
  wait([&] { return active && screen.contains(text); }, to_text(text));
}

void fake_controller::wait_selected(const std::string &text) {
  wait([&] { return active && screen.selected == text; }, to_text(text) + " to be selected");
}

void fake_controller::wait_closed() {
  wait([&] { return !active; }, "the app to be closed");
}

void fake_controller::press(const int button) {
  check(active, "the app is closed");
  descriptor.on_keypress(app, this, button);
}

void fake_controller::select(const std::string &entry) {
  for (int i = 0; i < 100; i++) {
    if (screen.selected == entry)
      return press(BUTTON_POWER);
    press(BUTTON_MENU);
  }
  throw failure("no entry " + to_text(entry) + ", the screen shows " + to_text(screen.text));
}

std::vector<std::string> fake_controller::walk() {
  // Long entries need more than one key press
  std::vector<std::string> entries{ screen.selected };
  for (int i = 0; i < 100; i++) {
    press(BUTTON_MENU);
    if (screen.selected == entries.front())
      return entries;
    if (screen.selected != entries.back())
      entries.push_back(screen.selected);
  }
  throw failure("the menu never starts over: " + to_text(entries));
}

std::string fake_controller::read_all() {
  std::string text = screen.text;
  const std::string first = screen.selected;
  for (int i = 0; i < 100; i++) {
    press(BUTTON_MENU);
    text += " " + screen.text;
    if (screen.selected == first)
      break;
  }
  return text;
}

void fake_controller::render(const Clay_RenderCommandArray &commands) {
  if (small) {
    const ClayBW1Renderer renderer(framebuffer.data(), fonts);
    renderer.clear();
    ClayBW1Renderer(renderer).render(commands);
  } else {
    const ClayBGR565Renderer renderer(framebuffer.data(), fonts);
    renderer.clear();
    ClayBGR565Renderer(renderer).render(commands);
  }
  screen = frame(commands);
  frames++;
}

uint32_t fake_controller::schedule(const uint32_t time, const bool repeat, std::function<void()> &&callback) {
  timers.push_back({ next_timer_id, std::move(callback), time, repeat, now + time });
  return next_timer_id++;
}

uint32_t fake_controller::cancel(const uint32_t id) {
  for (timer &timer : timers) {
    if (timer.id == id) {
      timer.cancelled = true;
      return 0;
    }
  }
  return 1;
}

// ------------------------------------------------------------
// App API. The executable's symbols replace those of the custom menu, that the apps are linked to.
// ------------------------------------------------------------

static fake_controller &self(const app_api_t api) {
  return *static_cast<fake_controller *>(api);
}

static const fake_controller &self(const c_app_api_t api) {
  return *static_cast<const fake_controller *>(api);
}

display_mode_t app_api_get_display_mode(const c_app_api_t api) {
  return self(api).small ? DISPLAY_MODE_BW1 : DISPLAY_MODE_BGR565;
}

size_t app_api_get_screen_width(c_app_api_t) {
  return 128;
}

size_t app_api_get_screen_height(const c_app_api_t api) {
  return self(api).small ? 64 : 128;
}

uint16_t app_api_get_font(const c_app_api_t api, const char *name, const int size) {
  const auto &fonts = self(api).fonts;
  for (uint16_t i = 0; i < fonts.size(); i++) {
    if (strcmp(fonts[i]->name, name) == 0 && fonts[i]->size == size)
      return i;
  }
  return FONT_NOT_FOUND;
}

void app_api_clay_render(const app_api_t api, const Clay_RenderCommandArray *commands) {
  self(api).render(*commands);
}

void app_api_draw_frame(app_api_t, const uint16_t *, size_t) {}

void app_api_goto_main_menu(const app_api_t api) {
  self(api).leave();
}

void app_api_fatal_error(const app_api_t api, const char *message, bool) {
  self(api).close_with_error(message);
}

void app_api_register_app_loader(const app_api_t api,
                                 const char *extension,
                                 const app_loader_callback_fn_t loader,
                                 void *userptr) {
  self(api).register_loader(extension, loader, userptr);
}

uint32_t app_api_schedule_timer(const app_api_t api,
                                const uint32_t time,
                                const uint32_t repeat,
                                void (*callback)(void *),
                                void *userptr) {
  return self(api).schedule(time, repeat != 0, [callback, userptr] { callback(userptr); });
}

uint32_t priv_api::app_api_schedule_stdfn_timer(const app_api_t api,
                                                const uint32_t time,
                                                const uint32_t repeat,
                                                std::function<void()> &&callback) {
  return self(api).schedule(time, repeat != 0, std::move(callback));
}

uint32_t app_api_cancel_timer(const app_api_t api, const uint32_t id) {
  return self(api).cancel(id);
}

measure_text_result_t
app_api_clay_measure_text(const app_api_t api, const char *text, const size_t length, Clay_TextElementConfig *config) {
  const auto [width, height] = self(api).fonts.at(config->fontId)->measure({ text, length });
  return { static_cast<float>(width), static_cast<float>(height) };
}
