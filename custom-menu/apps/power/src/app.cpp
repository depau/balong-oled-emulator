#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <sys/ioctl.h>
#include <unistd.h>
#include <utility>
#include <vector>

#include "apps/app_api.hpp"
#include "symbols.h"
#include "ui/actions/button.hpp"
#include "ui/actions/label.hpp"
#include "ui/at_client.hpp"
#include "ui/background_tasks.hpp"
#include "ui/screens/loading_screen.hpp"
#include "ui/screens/menu_screen.hpp"
#include "ui/ui_session_app.hpp"

// Must come last: its LED_* macros clash with the ones in hooked_functions.h
#include <linux/input.h>

namespace fs = std::filesystem;

namespace {

/** Verified on the device: it goes down right away, without replying */
constexpr const char *AT_REBOOT_COMMAND = "AT^RESET";

/**
 * TBD: NOT VERIFIED ON THE DEVICE. The stock `device` daemon uses it to power off, according to its strings. Others can
 * be tried without rebuilding, by setting POWER_OFF_CMD to the whole AT command.
 */
constexpr const char *AT_POWEROFF_COMMAND = "AT+CFUN=8";

/** How long to wait for the device to go down before trying the next method */
constexpr int GRACE_PERIOD_MS = 20000;

/** The stock key handler powers the device off when the power key is held for 2 seconds */
constexpr int LONG_PRESS_MS = 3000;

/**
 * Whether this is the real device, rather than the emulator on somebody's computer. Nothing here may have side effects
 * unless this is true: run_methods() is the only place that calls the methods below, and it checks this first.
 */
bool is_device() {
  const char *marker = getenv("BALONG_DEVICE");
  return marker != nullptr && strcmp(marker, "1") == 0;
}

/** A way to perform a power action. Returns whether the request was accepted, not whether it had any effect. */
struct method {
  std::string name;
  bool (*run)(const std::string &argument);
  std::string argument = "";
};

struct power_action {
  const char *name;
  const char *question;
  const char *progress;
  /**
   * The environment variable that selects a single method by name, or that provides a custom AT command to use as the
   * only method. All the methods are tried in order if it isn't set.
   */
  const char *env;
  std::vector<method> methods;
};

bool exit_process(const std::string &) {
  // init starts it again
  _exit(0);
}

bool send_at_command(const std::string &command) {
  // A previous request may still be waiting for the modem
  static std::mutex port_mutex;
  const std::unique_lock lock(port_mutex, std::try_to_lock);
  if (!lock.owns_lock())
    return false;
  ui::at_client port;
  // Don't wait for a reply: the device may go down before sending it
  return port.connect() && port.write_line(command);
}

/**
 * Stop feeding the hardware watchdog.
 *
 * On the stock firmware init restarts watchdogd right away, and it reboots into recovery mode if that happens more than
 * 4 times in 4 minutes: never do this in a loop.
 */
bool kill_watchdog_keeper(const std::string &) {
  bool killed = false;
  std::error_code ec;
  for (auto it = fs::directory_iterator("/proc", ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
    const int pid = atoi(it->path().filename().c_str());
    if (pid <= 1)
      continue;
    std::string name;
    std::getline(std::ifstream(it->path() / "comm"), name);
    if (name == "watchdogd" || name == "watchdog")
      killed |= kill(pid, SIGKILL) == 0;
  }
  return killed;
}

bool send_key(const int fd, const uint16_t code, const int32_t value) {
  input_event events[2]{};
  events[0].type = EV_KEY;
  events[0].code = code;
  events[0].value = value;
  events[1].type = EV_SYN;
  events[1].code = SYN_REPORT;
  return write(fd, events, sizeof(events)) == static_cast<ssize_t>(sizeof(events));
}

/**
 * Hold the power key, as if it was pressed by the user. Not verified on the device.
 */
bool hold_power_key(const std::string &) {
  constexpr size_t LONG_BITS = 8 * sizeof(unsigned long);
  std::error_code ec;
  for (auto it = fs::directory_iterator("/dev/input", ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
    if (!it->path().filename().string().starts_with("event"))
      continue;
    const int fd = open(it->path().c_str(), O_RDWR | O_CLOEXEC);
    if (fd < 0)
      continue;

    unsigned long keys[KEY_MAX / LONG_BITS + 1]{};
    bool pressed = false;
    if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keys)), keys) >= 0 && (keys[KEY_POWER / LONG_BITS] >> (KEY_POWER % LONG_BITS)) & 1) {
      pressed = send_key(fd, KEY_POWER, 1);
      if (pressed)
        usleep(LONG_PRESS_MS * 1000);
      pressed &= send_key(fd, KEY_POWER, 0); // always release it
    }
    close(fd);
    if (pressed)
      return true;
  }
  return false;
}

const power_action RESTART_MENU = {
  .name = "Restart menu",
  .question = "Restart the menu?",
  .progress = "Restarting",
  .env = nullptr,
  .methods = { { "exit", exit_process } },
};

const power_action REBOOT_DEVICE = {
  .name = "Reboot device",
  .question = "Reboot the device?",
  .progress = "Rebooting",
  .env = "POWER_REBOOT_CMD",
  .methods = { { "at", send_at_command, AT_REBOOT_COMMAND }, { "watchdog", kill_watchdog_keeper } },
};

const power_action POWER_OFF = {
  .name = "Power off",
  .question = "Power off?",
  .progress = "Powering off",
  .env = "POWER_OFF_CMD",
  .methods = { { "at", send_at_command, AT_POWEROFF_COMMAND }, { "key", hold_power_key } },
};

/** The methods to try, in order. Empty if the environment variable selects one that doesn't exist. */
std::vector<method> selected_methods(const power_action &action) {
  const char *choice = action.env != nullptr ? getenv(action.env) : nullptr;
  if (choice == nullptr || *choice == '\0')
    return action.methods;
  if (strncmp(choice, "AT", 2) == 0)
    return { { "at", send_at_command, choice } };
  for (const method &method : action.methods) {
    if (method.name == choice)
      return { method };
  }
  return {};
}

/**
 * Try the methods in order until the device goes down. If it doesn't, describe what happened.
 */
std::vector<std::string> run_methods(const ui::background_tasks::context &context,
                                     const char *action_name,
                                     const std::vector<method> &methods) {
  std::vector<std::string> outcomes;
  for (const method &method : methods) {
    if (context.stopped())
      break;
    const std::string label = method.argument.empty() ? method.name : method.name + " " + method.argument;

    if (!is_device()) {
      fprintf(stderr, "[power] DRY RUN, %s: would run %s\n", action_name, label.c_str());
      outcomes.push_back("Would run: " + label);
      continue;
    }

    fprintf(stderr, "[power] %s: running %s\n", action_name, label.c_str());
    const bool accepted = method.run(method.argument);
    for (int waited = 0; accepted && waited < GRACE_PERIOD_MS && !context.stopped(); waited += 100)
      usleep(100000);
    outcomes.push_back(label + (accepted ? ": no effect" : ": failed"));
    fprintf(stderr, "[power] %s: %s\n", action_name, outcomes.back().c_str());
  }
  return outcomes;
}

} // namespace

/**
 * Restarts the menu, reboots the device or powers it off, always asking for confirmation.
 */
class power_app : public ui::ui_session_app<power_app> {
  app_api_t controller_api = nullptr;
  ui::background_tasks tasks;
  bool running = false;
  bool busy = false;

  using actions_vector_t = ui::screens::menu_screen::actions_vector_t;

  std::unique_ptr<ui::screens::menu_screen> make_menu() {
    actions_vector_t actions;
    actions.emplace_back(std::make_unique<ui::actions::button>(GLYPH_ARROW_BACK " Back",
                                                               [this] { controller_api->goto_main_menu(); }));
    for (const power_action *action : { &RESTART_MENU, &REBOOT_DEVICE, &POWER_OFF })
      actions.emplace_back(std::make_unique<ui::actions::button>(action->name, [this, action] { confirm(*action); }));
    return std::make_unique<ui::screens::menu_screen>(std::move(actions), "Power");
  }

  void show_menu() { get_ui_session().replace_screen(make_menu()); }

  void confirm(const power_action &action) {
    actions_vector_t actions;
    // Small displays don't show the title
    actions.emplace_back(std::make_unique<ui::actions::label>(action.question, false));
    actions.emplace_back(std::make_unique<ui::actions::button>(GLYPH_ARROW_BACK " No", [this] { show_menu(); }));
    actions.emplace_back(std::make_unique<ui::actions::button>("Yes", [this, &action] { perform(action); }));
    auto screen = std::make_unique<ui::screens::menu_screen>(std::move(actions), action.name);
    screen->set_active_entry(1);
    get_ui_session().replace_screen(std::move(screen));
  }

  void perform(const power_action &action) {
    auto methods = selected_methods(action);
    if (methods.empty()) {
      show_outcome("Error", { std::string("Unknown method in ") + action.env });
      return;
    }

    busy = true;
    // Leaving the app cancels the methods that weren't tried yet
    get_ui_session().replace_screen(std::make_unique<ui::screens::loading_screen>(
      [this](int) { controller_api->goto_main_menu(); }, action.progress));
    tasks.run([this, name = action.name, methods = std::move(methods)](const ui::background_tasks::context &context) {
      auto outcomes = run_methods(context, name, methods);
      context.post([this, outcomes = std::move(outcomes)] {
        busy = false;
        show_outcome(is_device() ? "Failed" : "Dry run", outcomes);
      });
    });
  }

  void show_outcome(const std::string &title, const std::vector<std::string> &outcomes) {
    actions_vector_t actions;
    actions.emplace_back(std::make_unique<ui::actions::button>(GLYPH_ARROW_BACK " Back", [this] { show_menu(); }));
    actions.emplace_back(std::make_unique<ui::actions::label>(title));
    for (const std::string &outcome : outcomes)
      actions.emplace_back(std::make_unique<ui::actions::label>(outcome));
    get_ui_session().replace_screen(std::make_unique<ui::screens::menu_screen>(std::move(actions), "Power"));
  }

public:
  explicit power_app(const app_api_t controller_api) :
    ui_session_app(controller_api), controller_api(controller_api), tasks(controller_api) {}

  void on_enter(app_api_t) {
    // This is also called when the display wakes up
    if (!std::exchange(running, true))
      get_ui_session().replace_screen_norender(make_menu());
    get_ui_session().on_enter();
  }

  void on_leave(app_api_t) {
    get_ui_session().on_leave();
    tasks.stop();
    running = busy = false;
  }

  wake_state_t get_minimum_wake_state(app_api_t) { return busy ? WAKE_STATE_DIM : WAKE_STATE_SLEEP; }
};

DECLARE_CPP_APP("Power", power_app);
