#include <cassert>
#include <dlfcn.h>
#include <filesystem>
#include <iostream>
#include <set>
#include <sstream>
#include <sys/stat.h>

#include "display_controller.hpp"
#include "hooked_functions.h"
#include "main_menu.hpp"
#include "so_app_loader.hpp"

namespace fs = std::filesystem;

Clay_Dimensions display_controller::measure_text(const Clay_StringSlice &text,
                                                 const Clay_TextElementConfig &config) const {
  if (config.fontId >= font_registry.size()) {
    std::cerr << "Invalid font ID: " << config.fontId << '\n';
    return {}; // the renderer skips it too
  }
  const auto [width, height] = font_registry[config.fontId]->measure({ text.chars, static_cast<size_t>(text.length) });
  return { static_cast<float>(width), static_cast<float>(height) };
}

display_controller::display_controller() {
  timer_create_ex = reinterpret_cast<uint32_t (*)(uint32_t, uint32_t, void (*)(void *), void *)>(
    dlsym(RTLD_DEFAULT, "osa_timer_create_ex"));
  timer_delete_ex = reinterpret_cast<uint32_t (*)(uint32_t)>(dlsym(RTLD_DEFAULT, "osa_timer_delete_ex"));
  get_msgQ_id = reinterpret_cast<uint32_t (*)(uint32_t)>(dlsym(RTLD_DEFAULT, "osa_get_msgQ_id"));
  msgQex_send = reinterpret_cast<uint32_t (*)(uint32_t, uint32_t *, uint32_t, uint32_t)>(
    dlsym(RTLD_DEFAULT, "osa_msgQex_send"));
  assert(timer_create_ex != nullptr && "Failed to locate osa_timer_create_ex");
  assert(timer_delete_ex != nullptr && "Failed to locate osa_timer_delete_ex");
  assert(get_msgQ_id != nullptr && "Failed to locate osa_get_msgQ_id");
  assert(msgQex_send != nullptr && "Failed to locate osa_msgQex_send");

  Clay_Initialize(arena, Clay_Dimensions{ 128, 128 }, errHandler);
  Clay_SetMeasureTextFunction(
    [](const Clay_StringSlice text, Clay_TextElementConfig *config, void *userptr) {
      return static_cast<const display_controller *>(userptr)->measure_text(text, *config);
    },
    this);
  load_apps();
}

display_controller::~display_controller() {
  set_active_app(std::nullopt);
  app_loaders.clear();
  for (auto &[descriptor, userptr, folder] : apps) {
    if (descriptor.on_teardown)
      descriptor.on_teardown(userptr, this);
  }
}

void display_controller::load_apps() {
  assert(apps.empty() && "Apps have already been loaded");

  register_app_loader(".so", load_app_shared_object);

  void *main_menu_userptr = nullptr;
  const app_descriptor &main_menu = *register_main_menu_app(this, &main_menu_userptr);
  apps.push_back({ main_menu, main_menu_userptr });

  struct app_file {
    fs::path path;
    std::string folder; // empty for the main menu
  };
  std::vector<app_file> files;
  std::vector<app_file> dirs;
  for (const auto &path : get_app_lookup_paths())
    dirs.push_back({ path, "" });

  std::set<std::pair<dev_t, ino_t>> seen; // the same file may be reachable through more than one lookup path
  // The folders are appended while iterating, so the files outside of them take precedence
  for (size_t i = 0; i < dirs.size(); i++) {
    const auto [path, folder] = dirs[i];
    std::error_code ec; // directories that can't be accessed must not prevent the menu from loading
    if (!fs::is_directory(path, ec)) {
      std::cerr << "App lookup path is not a directory: " << path << std::endl;
      continue;
    }
    for (const auto &entry : fs::directory_iterator(path, ec)) {
      struct stat info{};
      if (::stat(entry.path().c_str(), &info) != 0)
        continue;
      if (S_ISREG(info.st_mode) && seen.emplace(info.st_dev, info.st_ino).second)
        files.push_back({ entry.path(), folder });
      else if (S_ISDIR(info.st_mode) && folder.empty()) // folders can't be nested
        dirs.push_back({ entry.path(), entry.path().filename().string() });
    }
  }

  // Native apps may register loaders for the other file types, so they must be loaded first
  std::sort(files.begin(), files.end(), [](const app_file &a, const app_file &b) {
    return a.path.filename() < b.path.filename();
  });
  std::stable_partition(files.begin(), files.end(), [](const app_file &f) { return f.path.extension() == ".so"; });

  struct menu_entry {
    std::string file_name;
    std::string folder;
    loaded_app app;
  };
  std::vector<menu_entry> loaded;
  std::map<std::string, size_t> folders; // only the ones with something to show
  for (const auto &[file_path, folder] : files) {
    const std::string ext = file_path.extension().string();
    const auto it = app_loaders.find(ext);
    if (it == app_loaders.end()) {
      std::cerr << "No app loader registered for extension: " << ext << std::endl;
      continue;
    }

    void *app_userptr = nullptr;
    auto &[loader, loader_userptr] = it->second;
    app_descriptor *descriptor = loader(loader_userptr, this, file_path.string().c_str(), &app_userptr);
    if (!descriptor) {
      std::cerr << "Failed to load app: " << file_path << std::endl;
      continue;
    }

    loaded.push_back({ file_path.filename().string(), folder, { *descriptor, app_userptr } });
    if (!folder.empty() && descriptor->on_enter)
      folders[folder] = 0;
    std::cout << "Loaded app: " << descriptor->name << " from " << file_path << std::endl;
  }

  for (const auto &[folder, index] : folders) {
    void *menu_userptr = nullptr;
    const app_descriptor descriptor = create_folder_menu(this, readable_name(folder), &menu_userptr);
    loaded.push_back({ folder, "", { descriptor, menu_userptr } });
  }

  // The menus still follow the file name order, regardless of the app type
  std::stable_sort(loaded.begin(), loaded.end(), [](const menu_entry &a, const menu_entry &b) {
    return a.file_name < b.file_name;
  });
  for (const auto &entry : loaded) {
    if (entry.app.descriptor.on_enter == main_menu.on_enter)
      folders[entry.file_name] = apps.size();
    apps.push_back(entry.app);
  }
  for (size_t i = 0; i < loaded.size(); i++) {
    if (const auto it = folders.find(loaded[i].folder); it != folders.end())
      apps[i + 1].folder = it->second; // the first one is the main menu
  }
}

void display_controller::set_active_app(const std::optional<size_t> app_index) {
  assert(!app_index.has_value() || app_index.value() < apps.size());
  if (app_index == active_app_index)
    return;
  // Clear the index first: on_leave may report a fatal error, which gets back here
  if (const auto prev_index = std::exchange(active_app_index, std::nullopt); prev_index.has_value()) {
    if (auto &[descriptor, userptr, folder] = apps[prev_index.value()]; descriptor.on_leave) {
      descriptor.on_leave(userptr, this);
    }
  }
  active_app_index = app_index;
  if (active_app_index.has_value()) {
    auto &[descriptor, userptr, folder] = apps[active_app_index.value()];
    assert(descriptor.on_enter != nullptr && "Active app must have on_enter callback");
    descriptor.on_enter(userptr, this);
  }
}

std::vector<std::string> display_controller::get_app_lookup_paths() {
  std::vector<std::string> paths;
  if (const char *env_paths = std::getenv("CUSTOM_MENU_APP_PATH")) {
    std::istringstream stream(env_paths);
    for (std::string path; std::getline(stream, path, ':');)
      paths.push_back(path);
  }
  paths.emplace_back("./apps/");
  // Where the apps are deployed on the device, regardless of the install prefix
  paths.emplace_back("/app/hijack/apps/");
  paths.emplace_back(INSTALL_PREFIX "/apps/");
  paths.emplace_back("/online/scripts/");
  return paths;
}

void display_controller::clay_render(const Clay_RenderCommandArray &cmds) {
  if (is_small_screen_mode) {
    ClayBW1Renderer renderer(secret_screen_buf, font_registry);
    renderer.clear();
    renderer.render(cmds);
  } else {
    ClayBGR565Renderer renderer(secret_screen_buf, font_registry);
    renderer.clear();
    renderer.render(cmds);
  }
  lcd_refresh_screen(&secret_screen);
}

std::optional<uint16_t> display_controller::get_font(const std::string &fontName, int fontSize) const {
  for (uint16_t i = 0; i < font_registry.size(); ++i) {
    const auto &font = font_registry[i];
    if (font->name == fontName && font->size == fontSize)
      return i;
  }
  return std::nullopt;
}

// ReSharper disable once CppDFAConstantParameter
void display_controller::send_msg(const uint32_t msg_type) const {
  constexpr int DEFAULT_QUEUE_ID = 1001;

  const uint32_t msg_queue = get_msgQ_id(DEFAULT_QUEUE_ID);
  if (!msg_queue) {
    fprintf(stderr, "Failed to get message queue to close the menu\n");
    return;
  }
  uint32_t msg[2] = { msg_type, 0 };
  msgQex_send(msg_queue, msg, 2 * sizeof(uint32_t), 0);
}

void display_controller::bump_wake_state() {
  current_wake_state = WAKE_STATE_FULL;
  next_wake_state_due = std::chrono::steady_clock::now() + WAKE_STATE_TIMEOUTS[WAKE_STATE_FULL];
  lcd_control_operate(LED_ON);
  manage_heartbeat_timer(true);
}

void display_controller::cancel_heartbeat_timer_callback(void *userptr) {
  const uint32_t timer_id = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(userptr));
  debugf("display_controller::cancel_heartbeat_timer_callback: cancelling heartbeat timer id=%u\n", timer_id);
  timer_delete_ex(timer_id);
}

void display_controller::heartbeat_timer_callback(void *userptr) {
  static_cast<display_controller *>(userptr)->on_heartbeat_timer();
}

void display_controller::manage_heartbeat_timer(const bool enable) {
  if (enable == heartbeat_timer_id.has_value())
    return;

  if (enable) {
    heartbeat_timer_id = timer_create_ex(FRAME_INTERVAL_MS, true, heartbeat_timer_callback, this);
  } else {
    // OSA timers can't be deleted from their own callback, so do it from another one
    timer_create_ex(0,
                    false,
                    cancel_heartbeat_timer_callback,
                    reinterpret_cast<void *>(static_cast<uintptr_t>(*heartbeat_timer_id)));
    heartbeat_timer_id.reset();
  }
  debugf("display_controller: heartbeat timer %s\n", enable ? "enabled" : "disabled");
}

bool display_controller::is_menu_active() const {
  return active_app_index.has_value() && apps[*active_app_index].descriptor.on_enter == apps[0].descriptor.on_enter;
}

void display_controller::redraw_active_app() {
  if (active_app_index.has_value()) {
    auto &[descriptor, userptr, folder] = apps[*active_app_index];
    descriptor.on_enter(userptr, this);
  }
}

void display_controller::set_active(const bool active) {
  std::scoped_lock lock(ui_mutex);
  if (active == is_active)
    return;

  if (!active) {
    set_active_app(std::nullopt);
    manage_heartbeat_timer(false);
  } else {
    set_active_app(0);

    bump_wake_state();
    // Nothing was displayed so far, since the original UI is still active
    schedule_timer([this] { redraw_active_app(); }, 16);
  }
  is_active = active;

  send_msg(UI_MENU_EXIT);
}

void display_controller::switch_to_small_screen_mode() {
  if (is_small_screen_mode)
    return;

  is_small_screen_mode = true;
  secret_screen = { .sx = 0,
                    .height = height(),
                    .sy = 0,
                    .width = width(),
                    .buf_len = static_cast<uint16_t>(width() * height() / 8),
                    .buf = secret_screen_buf };

  Clay_SetLayoutDimensions(Clay_Dimensions{ 128, 64 });
}

void display_controller::on_keypress(const int button) {
  std::scoped_lock lock(ui_mutex);
  const bool was_sleeping = current_wake_state == WAKE_STATE_SLEEP;
  bump_wake_state();
  if (was_sleeping)
    return redraw_active_app(); // the first press only wakes up the display
  if (active_app_index.has_value()) {
    if (auto &[descriptor, userptr, folder] = apps[active_app_index.value()]; descriptor.on_keypress) {
      descriptor.on_keypress(userptr, this, button);
    }
  }
}

void display_controller::goto_main_menu() {
  assert(!apps.empty() && "No apps loaded, cannot go to main menu");
  // Apps return to the menu that they were opened from
  if (!is_menu_active())
    set_active_app(active_app_index.has_value() ? apps[*active_app_index].folder : 0);
}

void display_controller::fatal_error(const char *message, const bool unload_app) {
  debugf("display_controller::fatal_error: message=\"%s\", unload_app=%d\n", message, unload_app);
  app_error_message = message;
  if (unload_app && active_app_index.has_value() && !is_menu_active()) {
    auto &[descriptor, userptr, folder] = apps[*active_app_index];
    // Apps without on_enter are hidden from the menu. Keep the entry, so that the other indices remain valid.
    descriptor.on_enter = nullptr;
    // The caller is most likely the app itself: wait for it to return before destroying it
    if (const auto on_teardown = std::exchange(descriptor.on_teardown, nullptr))
      schedule_timer([this, on_teardown, userptr = userptr] { on_teardown(userptr, this); }, 0);
  }
  if (is_menu_active())
    redraw_active_app(); // display the message in the current menu
  else if (active_app_index.has_value())
    goto_main_menu();
  // Otherwise the app is being left: the next menu displays it
}

void display_controller::on_heartbeat_timer() {
  // Never block here: the lock holder may be calling into the OSA timer API, which this thread serves. Missed ticks are
  // recovered at the next one.
  const std::unique_lock lock(ui_mutex, std::try_to_lock);
  if (!lock.owns_lock() || !heartbeat_timer_id.has_value())
    return;
  timer_debugf("display_controller::on_heartbeat_timer\n");
  const auto now = std::chrono::steady_clock::now();

  for (auto it = active_timers.begin(); it != active_timers.end();) {
    if (!it->cancelled && now >= it->due) {
      try {
        it->callback();
      } catch (...) {
        std::cerr << "Exception in timer callback\n";
      }
      it->due = now + it->interval;
      if (!it->repeat)
        it->cancelled = true;
    }
    it = it->cancelled ? active_timers.erase(it) : std::next(it);
  }

  // Handle wake state timeout
  if (current_wake_state == WAKE_STATE_SLEEP || now < next_wake_state_due)
    return;

  auto new_wake_state = static_cast<wake_state_t>(current_wake_state - 1);
  if (active_app_index.has_value()) {
    auto &[descriptor, userptr, folder] = apps[*active_app_index];
    if (descriptor.get_minimum_wake_state)
      new_wake_state = std::max(new_wake_state, descriptor.get_minimum_wake_state(userptr, this));
  }

  next_wake_state_due = now + WAKE_STATE_TIMEOUTS[new_wake_state];
  if (std::exchange(current_wake_state, new_wake_state) == new_wake_state)
    return;
  lcd_control_operate(new_wake_state == WAKE_STATE_SLEEP ? LED_SLEEP
                      : new_wake_state == WAKE_STATE_DIM ? LED_DIM
                                                         : LED_ON);
  if (new_wake_state == WAKE_STATE_SLEEP)
    manage_heartbeat_timer(false);
}

uint32_t display_controller::schedule_timer(std::function<void()> &&callback, uint32_t interval_ms, bool repeat) {
  std::scoped_lock lock(ui_mutex);

  const uint32_t id = next_timer_id++;
  const std::chrono::milliseconds interval(interval_ms);
  active_timers.push_back({ id, std::move(callback), interval, repeat, std::chrono::steady_clock::now() + interval });

  timer_debugf("scheduled internal timer: id=%u, interval_ms=%u, repeat=%d\n", id, interval_ms, repeat);
  return id;
}

uint32_t display_controller::cancel_timer(const uint32_t timer_id) {
  std::scoped_lock lock(ui_mutex);

  for (auto &timer : active_timers) {
    if (timer.id == timer_id) {
      timer.cancelled = true;
      timer_debugf("canceled internal timer: id=%u\n", timer_id);
      return 0;
    }
  }

  return 1;
}
