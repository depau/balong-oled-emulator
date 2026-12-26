#include <memory>
#include <mutex>
#include <string>
#include <unistd.h>
#include <utility>
#include <vector>

#include "apps/app_api.hpp"
#include "esim_client.hpp"
#include "ui/actions/button.hpp"
#include "ui/actions/label.hpp"
#include "ui/background_tasks.hpp"
#include "ui/screens/loading_screen.hpp"
#include "ui/screens/menu_screen.hpp"
#include "ui/ui_session_app.hpp"

/**
 * Lists the profiles of an eSIM card, and switches between them.
 *
 * Every operation opens its own session with the card from a background thread, and closes it when done, even if the
 * user leaves the app in the meantime.
 */
class esim_manager_app : public ui::ui_session_app<esim_manager_app> {
  using context_t = ui::background_tasks::context;
  using actions_t = ui::screens::menu_screen::actions_vector_t;

  /** Held while using the card, since the operations of the previous session may still be running */
  static inline std::mutex card_mutex;

  /**
   * Read something from the card, trying again once with a new session if the card is not responding.
   *
   * @param read Function that opens its own session
   */
  template<typename Read>
  static auto read_card(Read read) {
    try {
      return read();
    } catch (const esim::not_responding &) {
      try {
        return read();
      } catch (const esim::error &) {
        // The first error explains what to do
      }
      throw;
    }
  }

  static constexpr int SWITCH_CHECKS = 8;
  static constexpr int SWITCH_CHECK_INTERVAL_S = 3;

  app_api_t controller_api = nullptr;
  ui::background_tasks tasks;
  bool running = false;
  std::vector<esim::profile> profiles;

  /**
   * Run some work on a background thread, behind a loading screen. The work must not access the app's data.
   *
   * @param text The text of the loading screen
   * @param work Function that takes the task context
   * @param show Function that takes the result of the work, on the UI thread
   */
  template<typename Work, typename Show>
  void run(const std::string &text, Work work, Show show) {
    // The modem may take a long time to answer, so allow leaving at any time
    get_ui_session().replace_screen(std::make_unique<ui::screens::loading_screen>(
      [this](int) { controller_api->goto_main_menu(); }, text));
    tasks.run([this, work, show](const context_t &context) {
      const std::scoped_lock lock(card_mutex);
      if (context.stopped())
        return;
      try {
        context.post([show, result = work(context)] { show(result); });
      } catch (const esim::error &e) {
        context.post([this, message = std::string(e.what())] { show_error(message); });
      }
    });
  }

  void show_menu(actions_t &&actions, const std::string &title) {
    get_ui_session().replace_screen(std::make_unique<ui::screens::menu_screen>(std::move(actions), title));
  }

  /**
   * Enable a profile and wait until the card reports it as enabled.
   *
   * @return The updated profiles
   */
  static std::vector<esim::profile> switch_profile(const context_t &context, const esim::profile &profile);

  /** Run some work that returns the profiles, then show them */
  template<typename Work>
  void load_profiles(const std::string &text, Work work) {
    run(text, work, [this](const std::vector<esim::profile> &result) {
      profiles = result;
      show_profiles();
    });
  }

  void load_profiles() {
    load_profiles("Reading eSIM",
                  [](const context_t &) { return read_card([] { return esim::card().get_profiles(); }); });
  }

  void show_profiles();
  void show_profile(const esim::profile &profile);
  void show_info(const esim::card_info &info);
  void show_error(const std::string &message);

public:
  explicit esim_manager_app(const app_api_t controller_api) :
    ui_session_app(controller_api), controller_api(controller_api), tasks(controller_api) {}

  void on_enter(app_api_t) {
    if (!running) {
      running = true;
      load_profiles();
    }
    get_ui_session().on_enter();
  }

  void on_leave(app_api_t) {
    get_ui_session().on_leave();
    running = false;
    tasks.stop();
  }

  wake_state_t get_minimum_wake_state(app_api_t) { return running ? WAKE_STATE_DIM : WAKE_STATE_SLEEP; }
};

std::vector<esim::profile> esim_manager_app::switch_profile(const context_t &context, const esim::profile &profile) {
  std::string failure = "The eSIM accepted the switch, but it is not active yet. Try restarting the router";
  std::string active_profile;
  int checks = SWITCH_CHECKS;
  bool not_responding = false;
  {
    esim::card card;
    card.close_toolkit_screen();
    try {
      card.enable_profile(profile);
    } catch (const esim::no_response &e) {
      // The SIM reset may have swallowed the response: the list of profiles tells whether it worked
      failure = std::string("The profile may not have been switched. ") + e.what();
    } catch (const esim::not_responding &e) {
      // Nothing to wait for, but check which profile is active
      failure = std::string("The switch failed. ") + e.what();
      checks = 1;
    }
  }

  // The card only switches once the modem has reloaded the SIM, and it can't be accessed in the meantime
  for (int i = 0; i < checks && !context.stopped(); i++) {
    sleep(SWITCH_CHECK_INTERVAL_S);
    try {
      esim::card card;
      card.close_toolkit_screen();
      auto profiles = card.get_profiles();
      const std::string active_iccid = card.get_active_iccid();
      for (const esim::profile &current : profiles) {
        if (current.id == profile.id && current.enabled) {
          // The card already says so before the modem reloads the SIM
          if (active_iccid.empty() || profile.iccid.empty() || active_iccid == profile.iccid)
            return profiles;
          continue;
        }
        if (current.enabled)
          active_profile = current.name;
      }
    } catch (const esim::incomplete_response &) {
      // Still reloading
    } catch (const esim::not_responding &) {
      // One new session may help, but no more than that
      if (std::exchange(not_responding, true))
        break;
    } catch (const esim::error &) {
      // Still reloading
    }
  }
  if (!active_profile.empty())
    failure += ". Active profile: " + active_profile;
  throw esim::error(failure);
}

void esim_manager_app::show_profiles() {
  actions_t actions;
  actions.emplace_back(std::make_unique<ui::actions::button>(GLYPH_ARROW_BACK " Back",
                                                             [this] { controller_api->goto_main_menu(); }));
  if (profiles.empty())
    actions.emplace_back(std::make_unique<ui::actions::label>("No profiles"));
  for (const esim::profile &profile : profiles) {
    actions.emplace_back(std::make_unique<ui::actions::button>(
      profile.enabled ? GLYPH_RADIO_BUTTON_CHECKED " " + profile.name + " (on)"
                      : GLYPH_RADIO_BUTTON_UNCHECKED " " + profile.name,
      [this, profile] { show_profile(profile); }));
  }
  actions.emplace_back(std::make_unique<ui::actions::page_break>());
  actions.emplace_back(std::make_unique<ui::actions::button>("eSIM info", [this] {
    run(
      "Reading eSIM",
      [](const context_t &) { return read_card([] { return esim::card().get_info(); }); },
      [this](const esim::card_info &info) { show_info(info); });
  }));
  actions.emplace_back(std::make_unique<ui::actions::button>(GLYPH_REFRESH " Refresh", [this] { load_profiles(); }));
  show_menu(std::move(actions), "eSIM profiles");
}

void esim_manager_app::show_profile(const esim::profile &profile) {
  actions_t actions;
  actions.emplace_back(
    std::make_unique<ui::actions::button>(GLYPH_ARROW_BACK " Back", [this] { show_profiles(); }));
  if (profile.enabled) {
    actions.emplace_back(std::make_unique<ui::actions::label>(profile.name + " is enabled"));
  } else {
    actions.emplace_back(std::make_unique<ui::actions::label>("Switch to " + profile.name +
                                                              "? The network will drop"));
    actions.emplace_back(std::make_unique<ui::actions::button>("Enable profile", [this, profile] {
      load_profiles("Switching", [profile](const context_t &context) { return switch_profile(context, profile); });
    }));
  }
  if (!profile.provider.empty())
    actions.emplace_back(std::make_unique<ui::actions::label>("Provider: " + profile.provider));
  if (!profile.iccid.empty())
    actions.emplace_back(std::make_unique<ui::actions::label>("ICCID: " + profile.iccid));
  show_menu(std::move(actions), profile.enabled ? "Profile" : "Enable profile?");
}

void esim_manager_app::show_info(const esim::card_info &info) {
  actions_t actions;
  actions.emplace_back(
    std::make_unique<ui::actions::button>(GLYPH_ARROW_BACK " Back", [this] { show_profiles(); }));
  actions.emplace_back(std::make_unique<ui::actions::label>("EID: " + info.eid));
  if (!info.firmware.empty())
    actions.emplace_back(std::make_unique<ui::actions::label>("Firmware: " + info.firmware));
  if (info.free_memory >= 0)
    actions.emplace_back(
      std::make_unique<ui::actions::label>("Free memory: " + std::to_string(info.free_memory / 1024) + " KB"));
  show_menu(std::move(actions), "eSIM info");
}

void esim_manager_app::show_error(const std::string &message) {
  actions_t actions;
  actions.emplace_back(std::make_unique<ui::actions::button>(GLYPH_ARROW_BACK " Back",
                                                             [this] { controller_api->goto_main_menu(); }));
  actions.emplace_back(std::make_unique<ui::actions::label>(message));
  actions.emplace_back(
    std::make_unique<ui::actions::button>(GLYPH_REFRESH " Reload profiles", [this] { load_profiles(); }));
  show_menu(std::move(actions), "eSIM error");
}

DECLARE_CPP_APP("eSIM profiles", esim_manager_app);
