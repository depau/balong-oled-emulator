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
#include "wifi_client.hpp"

/**
 * Shows the Wi-Fi networks, turns the radios on and off, and starts the WPS pairing.
 */
class wifi_app : public ui::ui_session_app<wifi_app> {
  using actions_t = ui::screens::menu_screen::actions_vector_t;

  app_api_t controller_api = nullptr;
  ui::background_tasks tasks;
  bool running = false;
  wifi::status status;

  /**
   * Make a change on a background thread, behind a loading screen, then show the new state.
   *
   * @param text The text of the loading screen
   * @param change Function to run, that must not access the app's data. If it fails, the user can try again.
   */
  void run(const std::string &text, const std::function<void()> &change) {
    get_ui_session().replace_screen(
      std::make_unique<ui::screens::loading_screen>([this](int) { controller_api->goto_main_menu(); }, text));
    tasks.run([this, text, change](const ui::background_tasks::context &context) {
      try {
        change();
        context.post([this, result = wifi::read_status()] {
          status = result;
          show_status();
        });
      } catch (const wifi::error &e) {
        context.post([this, text, change, message = std::string(e.what())] { show_error(message, text, change); });
      }
    });
  }

  void refresh() {
    run("Reading Wi-Fi", [] {});
  }

  void show_menu(actions_t &&actions, const std::string &title, const size_t active_entry = 0) {
    auto screen = std::make_unique<ui::screens::menu_screen>(std::move(actions), title);
    screen->set_active_entry(active_entry);
    get_ui_session().replace_screen(std::move(screen));
  }

  void show_error(const std::string &message, const std::string &text, const std::function<void()> &change) {
    actions_t actions;
    actions.emplace_back(
      std::make_unique<ui::actions::button>(GLYPH_ARROW_BACK " Back", [this] { controller_api->goto_main_menu(); }));
    actions.emplace_back(std::make_unique<ui::actions::label>(message));
    actions.emplace_back(
      std::make_unique<ui::actions::button>(GLYPH_REFRESH " Retry", [this, text, change] { run(text, change); }));
    show_menu(std::move(actions), "Wi-Fi error");
  }

  void show_status() {
    actions_t actions;
    actions.emplace_back(
      std::make_unique<ui::actions::button>(GLYPH_ARROW_BACK " Back", [this] { controller_api->goto_main_menu(); }));
    if (status.restore_pending) {
      actions.emplace_back(std::make_unique<ui::actions::label>("Wi-Fi will turn back on within 2 minutes", false));
      actions.emplace_back(std::make_unique<ui::actions::button>("Keep it off", [this] {
        confirm("It won't turn back on by itself.", "Keep Wi-Fi off?", "Saving", wifi::keep_off);
      }));
    }
    for (const wifi::radio &radio : status.radios) {
      actions.emplace_back(std::make_unique<ui::actions::toggle>(
        std::string(radio.name()) + "\n" + radio.ssid,
        [this, id = radio.id, name = radio.name()](const bool enable) {
          if (enable)
            return run("Turning on", [id] { wifi::enable(id); });
          confirm("This may disconnect the UI.", "Turn off " + std::string(name) + "?", "Turning off", [id] {
            wifi::disable(id);
          });
        },
        radio.enabled,
        ui::actions::toggle::display_mode::SWITCH));
      if (radio.enabled) {
        actions.emplace_back(std::make_unique<ui::actions::button>((radio.wps_active ? "Stop WPS " : "Start WPS ") +
                                                                     std::string(radio.name()),
                                                                   [this, id = radio.id, start = !radio.wps_active] {
                                                                     run(start ? "Starting WPS" : "Stopping WPS",
                                                                         [id, start] { wifi::set_wps(id, start); });
                                                                   }));
      }
    }
    actions.emplace_back(std::make_unique<ui::actions::button>(GLYPH_REFRESH " Refresh", [this] { refresh(); }));
    show_menu(std::move(actions), "Wi-Fi");
  }

  void confirm(const std::string &warning,
               const std::string &question,
               const std::string &text,
               const std::function<void()> &change) {
    actions_t actions;
    // Small displays only have room for the question, but the user can scroll to the warning
    actions.emplace_back(std::make_unique<ui::actions::label>(warning));
    actions.emplace_back(std::make_unique<ui::actions::label>(question, false));
    actions.emplace_back(std::make_unique<ui::actions::button>(GLYPH_ARROW_BACK " No", [this] { show_status(); }));
    actions.emplace_back(std::make_unique<ui::actions::button>("Yes", [this, text, change] { run(text, change); }));
    show_menu(std::move(actions), "Wi-Fi", 2);
  }

public:
  explicit wifi_app(const app_api_t controller_api) :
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

DECLARE_CPP_APP("Wi-Fi", wifi_app);
