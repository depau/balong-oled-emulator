#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <utility>

#include "apps/app_api.hpp"
#include "symbols.h"
#include "ui/actions/button.hpp"
#include "ui/actions/label.hpp"
#include "ui/actions/toggle.hpp"
#include "ui/background_tasks.hpp"
#include "ui/screens/loading_screen.hpp"
#include "ui/screens/menu_screen.hpp"
#include "ui/ui_session_app.hpp"
#include "usb_client.hpp"

/**
 * Shows the functions of the USB port, and turns them on and off, always asking for confirmation.
 */
class usb_gadget_app : public ui::ui_session_app<usb_gadget_app> {
  using actions_t = ui::screens::menu_screen::actions_vector_t;

  app_api_t controller_api = nullptr;
  ui::background_tasks tasks;
  bool running = false;
  usb::functions_t functions;

  /**
   * Run some work on a background thread, that is root, then show the enabled functions.
   *
   * @param change Function to run, that must not access the app's data. If it fails, the user can read them again.
   */
  void run(const std::string &text, const std::function<void()> &change) {
    get_ui_session().replace_screen(
      std::make_unique<ui::screens::loading_screen>([this](int) { controller_api->goto_main_menu(); }, text));
    tasks.run([this, change](const ui::background_tasks::context &context) {
      try {
        change();
        context.post([this, result = usb::read_functions()] {
          functions = result;
          show_functions();
        });
      } catch (const usb::error &e) {
        context.post([this, message = std::string(e.what())] { show_error(message); });
      }
    });
  }

  void refresh() {
    run("Reading USB", [] {});
  }

  void show_menu(actions_t &&actions, const std::string &title, const size_t active_entry = 0) {
    auto screen = std::make_unique<ui::screens::menu_screen>(std::move(actions), title);
    screen->set_active_entry(active_entry);
    get_ui_session().replace_screen(std::move(screen));
  }

  void show_error(const std::string &message) {
    actions_t actions;
    actions.emplace_back(
      std::make_unique<ui::actions::button>(GLYPH_ARROW_BACK " Back", [this] { controller_api->goto_main_menu(); }));
    actions.emplace_back(std::make_unique<ui::actions::label>(message));
    actions.emplace_back(std::make_unique<ui::actions::button>(GLYPH_REFRESH " Refresh", [this] { refresh(); }));
    show_menu(std::move(actions), "USB error");
  }

  void add_toggle(actions_t &actions, const std::string &name, const std::string &text) {
    const bool enabled = std::find(functions.begin(), functions.end(), name) != functions.end();
    actions.emplace_back(std::make_unique<ui::actions::toggle>(
      text,
      [this, name, text](const bool enable) { confirm(name, text, enable); },
      enabled,
      ui::actions::toggle::display_mode::CHECKBOX,
      !enabled || functions.size() > 1)); // there must be at least one
  }

  void show_functions() {
    actions_t actions;
    actions.emplace_back(
      std::make_unique<ui::actions::button>(GLYPH_ARROW_BACK " Back", [this] { controller_api->goto_main_menu(); }));
    for (const auto &[name, description] : usb::DEFAULT_FUNCTIONS)
      add_toggle(actions, std::string(name), description);
    for (const std::string &name : functions) {
      if (usb::default_position(name) == usb::DEFAULT_FUNCTIONS.size())
        add_toggle(actions, name, name);
    }
    show_menu(std::move(actions), "USB functions");
  }

  void confirm(const std::string &name, const std::string &text, const bool enable) {
    std::string warning = "USB will disconnect for a moment.";
    if (!enable && name == "ncm")
      warning = "USB networking will stop working.";
    if (!enable && name == "pcui")
      warning = "The serial AT port will disappear.";

    actions_t actions;
    // Small displays only have room for the question, but the user can scroll to the warning
    actions.emplace_back(std::make_unique<ui::actions::label>(warning));
    actions.emplace_back(std::make_unique<ui::actions::label>((enable ? "Enable " : "Disable ") + text + "?", false));
    actions.emplace_back(std::make_unique<ui::actions::button>(GLYPH_ARROW_BACK " No", [this] { show_functions(); }));
    actions.emplace_back(
      std::make_unique<ui::actions::button>("Yes", [this, wanted = usb::with_function(functions, name, enable)] {
        run("Changing USB", [wanted] { usb::write_functions(wanted); });
      }));
    show_menu(std::move(actions), "USB functions", 2);
  }

public:
  explicit usb_gadget_app(const app_api_t controller_api) :
    ui_session_app(controller_api), controller_api(controller_api), tasks(controller_api) {}

  void on_enter(app_api_t) {
    // This is also called when the display wakes up
    if (!std::exchange(running, true))
      refresh();
    get_ui_session().on_enter();
  }

  void on_leave(app_api_t) {
    get_ui_session().on_leave();
    tasks.stop();
    running = false;
  }
};

DECLARE_CPP_APP("USB", usb_gadget_app);
