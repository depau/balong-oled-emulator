#include <algorithm>
#include <cstring>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "adapter.hpp"
#include "ui/actions/label.hpp"
#include "ui/screens/loading_screen.hpp"

static std::string trim(const std::string &text) {
  constexpr auto SPACES = " \t\r\n";
  const size_t start = text.find_first_not_of(SPACES);
  if (start == std::string::npos)
    return "";
  return text.substr(start, text.find_last_not_of(SPACES) - start + 1);
}

void shell_script_adapter::on_enter(const app_api_t) {
  debugf("shell_script_binding: entering %s app\n", shell_path.c_str());
  // This is also called when waking up, while the app is already open
  const bool first_time = !std::exchange(entered, true);
  if (first_time) {
    selected_entry = 0;
    show_loading_screen();
  }
  ui_session_app::on_enter(controller_api);
  if (first_time)
    run_process();
}

void shell_script_adapter::on_leave(const app_api_t) {
  debugf("shell_script_binding: leaving %s app\n", shell_path.c_str());
  ui_session_app::on_leave(controller_api);
  entered = false;

  if (poll_timer_id != 0)
    controller_api->cancel_timer(std::exchange(poll_timer_id, 0));
  if (process.is_alive()) {
    // Give the script some time to clean up, then the destructor kills it
    process.terminate();
    controller_api->schedule_timer(
      1000, false, [old_process = std::make_shared<subprocess::process>(std::move(process))] {});
  }
}

void shell_script_adapter::show_loading_screen() {
  if (!std::exchange(loading, true))
    get_ui_session().replace_screen(std::make_unique<ui::screens::loading_screen>());
}

void shell_script_adapter::on_action(const std::string &arg) {
  // The menu remains visible for a moment while the previous action is running
  if (poll_timer_id != 0)
    return;
  const auto screen = get_ui_session().get_top_screen();
  selected_entry = static_cast<ui::screens::menu_screen &>(screen->get()).get_active_entry();
  run_process(arg);
}

void shell_script_adapter::run_process(const std::optional<std::string> &arg) {
  std::vector<std::string> argv{ shell_path };
  if (arg.has_value())
    argv.push_back(*arg);
  debugf("shell_script_binding: running '%s' '%s'\n", shell_path.c_str(), arg.value_or("").c_str());

  if (const auto error = process.run(argv))
    return controller_api->fatal_error(std::string("Failed to run script: ") + strerror(*error));
  process_start_time = std::chrono::steady_clock::now();
  poll_timer_id = controller_api->schedule_timer(100, true, [this] { poll_process(); });
}

void shell_script_adapter::add_items(const std::vector<std::string> &items) {
  // The checked radio button is enclosed in <>
  const bool is_radio_group = std::any_of(items.begin(), items.end(), [](const std::string &item) {
    return item.starts_with("<") && item.find(">:") != std::string::npos;
  });
  for (const std::string &item : items) {
    const size_t separator = item.find(':');
    if (separator == std::string::npos) {
      std::cerr << "Invalid item line: item:" << item << std::endl;
      continue;
    }
    std::string text = item.substr(0, separator);
    const std::string arg = item.substr(separator + 1);

    if (is_radio_group) {
      const bool checked = text.starts_with('<') && text.ends_with('>');
      if (checked)
        text = text.substr(1, text.size() - 2);
      actions.push_back(std::make_unique<ui::actions::toggle>(
        trim(text),
        [this, arg](bool) { on_action(arg); },
        checked,
        ui::actions::toggle::display_mode::RADIO_BUTTON));
    } else {
      actions.push_back(std::make_unique<ui::actions::button>(trim(text), [this, arg] { on_action(arg); }));
    }
  }
}

std::string shell_script_adapter::parse_output(const std::string &output) {
  actions.clear();
  actions.push_back(
    std::make_unique<ui::actions::button>(GLYPH_ARROW_BACK " Back", [this] { controller_api->goto_main_menu(); }));

  std::string title = default_title;
  std::vector<std::string> items; // adjacent items, that may be a radio group
  std::istringstream stream(output);
  std::string line;

  while (std::getline(stream, line)) {
    if (line.starts_with("item:")) {
      items.push_back(line.substr(5));
      continue;
    }
    add_items(std::exchange(items, {}));

    if (line.starts_with("title:"))
      title = line.substr(6);
    else if (line.starts_with("text:"))
      actions.push_back(std::make_unique<ui::actions::label>(line.substr(5)));
    else if (line.starts_with("pagebreak:"))
      actions.push_back(std::make_unique<ui::actions::page_break>());
  }
  add_items(items);

  debugf("shell_script_binding: parsed %zu actions\n", actions.size());
  return title;
}

void shell_script_adapter::poll_process() {
  if (process.is_alive()) {
    show_loading_screen();
    if (std::chrono::steady_clock::now() - process_start_time > TIMEOUT)
      controller_api->fatal_error("Script timed out"); // leaving the app stops the script
    return;
  }

  controller_api->cancel_timer(std::exchange(poll_timer_id, 0));
  const int exit_code = process.get_exit_code().value_or(-1);
  debugf("shell_script_binding: script exited with code %d\n", exit_code);
  if (exit_code != 0)
    return controller_api->fatal_error("Script failed with code " + std::to_string(exit_code));

  const size_t prev_action_count = actions.size();
  const std::string title = parse_output(process.take_stdout());

  auto screen = std::make_unique<ui::screens::menu_screen>(actions, title);
  // Heuristic: if the number of actions didn't change, keep the same selection index
  if (prev_action_count == actions.size())
    screen->set_active_entry(selected_entry);
  get_ui_session().replace_screen(std::move(screen));
  loading = false;
}
