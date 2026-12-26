#pragma once

#include <chrono>
#include <optional>
#include <string>
#include <vector>

#include "apps/app_api.hpp"
#include "debug.h"
#include "ui/subprocess.hpp"
#include "ui/ui_session_app.hpp"

/**
 * A shell script running as an app. The script prints the contents of a menu and exits. It runs again, with the
 * argument of the selected item, every time that one is selected.
 */
class shell_script_adapter : public ui::ui_session_app<shell_script_adapter> {
  static constexpr std::chrono::seconds TIMEOUT{ 5 };

  app_api_t controller_api;
  const std::string default_title;
  const std::string shell_path;

  bool entered = false;
  bool loading = false;
  ui::screens::menu_screen::actions_vector_t actions;
  size_t selected_entry = 0;

  subprocess::process process;
  std::chrono::steady_clock::time_point process_start_time;
  uint32_t poll_timer_id = 0; // 0 when the script isn't running

  void show_loading_screen();

  void run_process(const std::optional<std::string> &arg = std::nullopt);

  void on_action(const std::string &arg);

  void add_items(const std::vector<std::string> &items);

  /** Replace the actions with those printed by the script, returning the title of the menu. */
  std::string parse_output(const std::string &output);

  void poll_process();

public:
  explicit shell_script_adapter(const app_api_t controller_api, const std::string &title, const std::string &path) :
    ui_session_app(controller_api), controller_api(controller_api), default_title(title), shell_path(path) {}

  void on_enter(app_api_t);
  void on_leave(app_api_t);
};
