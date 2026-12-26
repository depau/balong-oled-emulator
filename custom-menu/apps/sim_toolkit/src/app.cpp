#include <algorithm>
#include <cstdlib>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unistd.h>
#include <utility>
#include <vector>

#include "apps/app_api.hpp"
#include "stk_client.hpp"
#include "ui/actions/button.hpp"
#include "ui/actions/label.hpp"
#include "ui/at_client.hpp"
#include "ui/background_tasks.hpp"
#include "ui/screens/loading_screen.hpp"
#include "ui/screens/menu_screen.hpp"
#include "ui/ui_session_app.hpp"

/**
 * The SIM toolkit, driven through the modem's AT port.
 *
 * The AT port is blocking, so all the traffic happens on a background thread. Its results are posted back to this
 * object, which owns the screens.
 */
class sim_toolkit_app : public ui::ui_session_app<sim_toolkit_app> {
  struct request {
    enum class kind { MAIN_MENU, SELECT_ITEM, CONFIRM_TEXT, BACK } type;
    int value = 0;
  };

  /** What the SIM is currently asking, as classified from the ^STGI and ^STIN replies */
  struct command {
    enum class kind { MENU, TEXT, ERROR } type = kind::ERROR;
    stk::menu menu;
    std::string text;
    /** A text that was pending when the SIM was asked for something else */
    std::string notice;
    /**
     * The qualifier of the last text, from the tail of its ^STGI line (",<qualifier>,0"). ^STGR must repeat it:
     * with a different qualifier the card refuses or misinterprets the answer, e.g. a consent text with
     * qualifier 4 acknowledged as qualifier 1 ends the session instead of showing the next screen.
     */
    int qualifier = 1;
  };

  /**
   * The state shared with the worker thread. Every time the app is entered it gets a new one, since the worker of the
   * previous session may still be waiting for the modem.
   */
  struct at_session {
    // Only used by the worker, while holding port_mutex
    ui::at_client port;
    /**
     * The ^STGI query that returned the current screen: 0 for the main menu, 6 for anything below it, 1 for a text.
     * ^STGR takes the same number. The type in the reply lines is unrelated: the main menu may have any.
     */
    int level = 0;
    /** The qualifier of the text currently on screen, if it is one */
    int qualifier = 1;
    /** The raw lines of the current screen */
    std::vector<std::string> screen;

    // Protects the fields below
    std::mutex mutex;
    std::list<request> requests;
    bool draining = false;
  };

  /** Held by the worker that is using the AT port, which can't serve two sessions at the same time */
  static inline std::mutex port_mutex;

  /** Answer a text screen: ^STGR=<type 1>,<the text's qualifier>,<yes 1>,<no text> */
  static std::string acknowledge_command(const int qualifier) {
    return "AT^STGR=1," + std::to_string(qualifier) + ",1,0";
  }
  /** Result 0 ends the session. It fails with +CME ERROR: 13 if the SIM isn't waiting for a choice from a submenu. */
  static constexpr auto CLOSE_SUBMENU = "AT^STGR=6,1,0,0";
  /** The modem needs a moment after an answer: asking for the next screen too soon fails with +CME ERROR: 100 */
  static constexpr useconds_t SETTLE_TIME_US = 500000;
  /** How many times to look for what a selection leads to, before going back to the main menu */
  static constexpr int SELECTION_CHECKS = 4;

  app_api_t controller_api = nullptr;
  std::shared_ptr<at_session> session;
  ui::background_tasks tasks;
  bool running = false;
  /** The level of the menu on screen, 0 being the main menu of the card (only read by the UI thread) */
  int menu_level = 0;

  static constexpr int MAX_FAILURES = 3;
  /** Consecutive failures, also counting the previous times the app was opened */
  int failures = 0;

  /**
   * Classify the reply to ^STGI=<level>,0 into a menu or a text to display.
   */
  static std::optional<command> classify(int level, const std::vector<std::string> &lines);

  /**
   * Ask the SIM for its current screen, trying the given levels in order until one answers.
   *
   * This port does not deliver the card's proactive commands spontaneously, so they must be polled.
   */
  static std::optional<command> read_screen(const ui::background_tasks::context &context,
                                            at_session &session,
                                            const std::vector<int> &levels);

  /** Whether the last command failed because the SIM is waiting for something else */
  static bool is_busy(const ui::at_client &port) {
    return port.last_error() == "+CME ERROR: 100" || port.last_error() == "+CME ERROR: 14";
  }

  /**
   * If the SIM is waiting for a text to be acknowledged, do it. Until then it may refuse any other answer.
   *
   * @param text Set to the text, if there was one
   * @return true if a text was acknowledged
   */
  static bool acknowledge_text(ui::at_client &port, std::string &text);

  /**
   * Make the SIM go back to its main menu, rather than leaving it waiting for an answer that will never come.
   *
   * @param text Set to the text that was pending, if there was one
   */
  static void end_session(ui::at_client &port, std::string &text) {
    acknowledge_text(port, text);
    if (port.command(CLOSE_SUBMENU).has_value())
      usleep(SETTLE_TIME_US);
  }

  /** Release the SIM and the port. Must be called with the port locked. */
  static void close(ui::at_client &port) {
    if (!port.is_connected())
      return;
    std::string text;
    end_session(port, text);
    port.disconnect();
  }

  /** Whether the last command failed because the card refused a selection from its main menu */
  static bool is_refused(const ui::at_client &port) {
    return port.last_error() == "+CME ERROR: 16" || port.last_error() == "+CME ERROR: 163";
  }

  /**
   * Tell the SIM what the user answered to the current screen.
   *
   * @param notice Set to the text that was in the way, if there was one
   * @return true if there may be a new screen to read
   */
  static bool answer(at_session &session, const std::string &at_command, std::string &notice);

  /**
   * Drain the request queue on a background thread, posting every result back to the UI thread.
   */
  void drain(const ui::background_tasks::context &context, at_session &session);

  void post(request &&req) {
    if (!running)
      return;

    bool spawn_drain = false;
    {
      std::scoped_lock lock(session->mutex);
      session->requests.push_back(std::move(req));
      // Only one worker at a time: the AT port can't serve two commands concurrently
      spawn_drain = !std::exchange(session->draining, true);
    }
    if (spawn_drain)
      tasks.run([this, session = session](const ui::background_tasks::context &context) { drain(context, *session); });
  }

  std::unique_ptr<ui::screens::loading_screen> make_loading_screen() {
    // The modem may take a long time to answer, or never do it
    return std::make_unique<ui::screens::loading_screen>([this](int) { controller_api->goto_main_menu(); }, "Loading");
  }

  /** Post a request that leads to another screen, preventing further input until then */
  void post_and_wait(request &&req) {
    post(std::move(req));
    get_ui_session().replace_screen(make_loading_screen());
  }

  void show_menu(const stk::menu &menu);

  /**
   * Show a text that was already acknowledged, then the menu. They can't share a screen: scrolling skips the info lines
   * of the menu if there is something else above them.
   */
  void show_notice(const std::string &notice, const stk::menu &menu);

  void show_text(const std::string &text);

  /** @param refused Whether the card refused the selection. Reading the menu again wouldn't help. */
  void show_error(const bool refused) {
    ui::screens::menu_screen::actions_vector_t actions;
    actions.emplace_back(std::make_unique<ui::actions::button>(GLYPH_ARROW_BACK " Back",
                                                               [this] { controller_api->goto_main_menu(); }));
    if (refused) {
      actions.emplace_back(std::make_unique<ui::actions::label>(
        "The SIM card refused the selection. Turn the router off and on again"));
    } else if (++failures < MAX_FAILURES) {
      actions.emplace_back(std::make_unique<ui::actions::label>("The SIM toolkit is not available"));
      actions.emplace_back(std::make_unique<ui::actions::button>(GLYPH_REFRESH " Try again", [this] {
        post_and_wait(request{ .type = request::kind::MAIN_MENU });
      }));
    } else {
      actions.emplace_back(std::make_unique<ui::actions::label>(
        "The SIM card is not responding. Turn the router off and on again"));
    }
    get_ui_session().replace_screen(std::make_unique<ui::screens::menu_screen>(std::move(actions), "SIM toolkit"));
  }

public:
  explicit sim_toolkit_app(const app_api_t controller_api) :
    ui_session_app(controller_api), controller_api(controller_api), tasks(controller_api) {}

  void on_enter(app_api_t);
  void on_leave(app_api_t);

  wake_state_t get_minimum_wake_state(app_api_t) { return running ? WAKE_STATE_DIM : WAKE_STATE_SLEEP; }
};

std::optional<sim_toolkit_app::command> sim_toolkit_app::classify(const int level,
                                                                  const std::vector<std::string> &lines) {
  command result;
  if (level != 1) {
    if (auto menu = stk::parse_menu(lines)) {
      result.type = command::kind::MENU;
      result.menu = std::move(*menu);
      return result;
    }
  }

  for (const std::string &line : lines) {
    if (line.starts_with("^STGI:")) {
      const size_t quote = line.find('"');
      if (quote == std::string::npos)
        continue;
      const size_t quote_end = line.find('"', quote + 1);
      if (quote_end != std::string::npos && line.size() > quote_end + 1)
        result.qualifier = atoi(line.c_str() + quote_end + 2); // the character right after the quote is a comma
      result.type = command::kind::TEXT;
      result.text = stk::decode_text(line.substr(quote + 1));
      return result;
    }
  }
  return std::nullopt;
}

std::optional<sim_toolkit_app::command> sim_toolkit_app::read_screen(const ui::background_tasks::context &context,
                                                                     at_session &session,
                                                                     const std::vector<int> &levels) {
  for (const int level : levels) {
    if (context.stopped())
      break;
    auto lines = session.port.command("AT^STGI=" + std::to_string(level) + ",0");
    if (!lines.has_value()) {
      if (session.port.last_error().empty())
        break; // The modem isn't answering at all
      continue;
    }
    if (auto result = classify(level, *lines)) {
      session.level = level;
      session.screen = std::move(*lines);
      if (result->type == command::kind::TEXT)
        session.qualifier = result->qualifier;
      return result;
    }
  }
  return std::nullopt;
}

bool sim_toolkit_app::acknowledge_text(ui::at_client &port, std::string &text) {
  // The reply is the type of the pending command, i.e. "^STGI: 1, 0"
  const auto pending = port.command("AT^STGI?");
  if (!pending.has_value() || std::none_of(pending->begin(), pending->end(), [](const std::string &line) {
        return line.starts_with("^STGI:") && atoi(line.c_str() + 6) == 1;
      }))
    return false;

  int qualifier = 1;
  if (const auto lines = port.command("AT^STGI=1,0")) {
    if (const auto result = classify(1, *lines)) {
      text = result->text;
      qualifier = result->qualifier;
    }
  }
  if (!port.command(acknowledge_command(qualifier)).has_value())
    return false;
  usleep(SETTLE_TIME_US);
  return true;
}

bool sim_toolkit_app::answer(at_session &session, const std::string &at_command, std::string &notice) {
  if (!session.port.command(at_command).has_value()) {
    if (!is_busy(session.port) || !acknowledge_text(session.port, notice))
      return false;
    // Only try again if the user's choice still refers to what the SIM is showing: the same item number may mean
    // something else in another menu
    if (session.port.command("AT^STGI=" + std::to_string(session.level) + ",0") != session.screen)
      return true;
    if (!session.port.command(at_command).has_value())
      return false;
  }
  usleep(SETTLE_TIME_US);
  return true;
}

void sim_toolkit_app::drain(const ui::background_tasks::context &context, at_session &session) {
  const std::scoped_lock port_lock(port_mutex);
  ui::at_client &port = session.port;

  while (true) {
    request req;
    {
      std::scoped_lock lock(session.mutex);
      if (session.requests.empty()) {
        session.draining = false;
        break;
      }
      req = std::move(session.requests.front());
      session.requests.pop_front();
    }

    // Once the app is closed nobody is waiting for the results
    if (context.stopped())
      continue;

    if (!port.connect()) {
      {
        std::scoped_lock lock(session.mutex);
        session.draining = false;
      }
      context.post([this] { controller_api->fatal_error("Cannot open the AT port"); });
      return;
    }

    std::optional<command> result;
    std::string notice;
    bool refused = false;
    switch (req.type) {
    case request::kind::MAIN_MENU:
      end_session(port, notice);
      result = read_screen(context, session, { 0 });
      if (!result.has_value() && is_busy(port) && acknowledge_text(port, notice))
        result = read_screen(context, session, { 0 });
      break;
    case request::kind::SELECT_ITEM:
      if (!answer(session, "AT^STGR=" + std::to_string(session.level) + ",1,1," + std::to_string(req.value), notice)) {
        refused = is_refused(port);
        break;
      }
      // Selecting an item usually leads to a submenu, sometimes to a text. The main menu can always be read, so only
      // do it once the card had enough time to send something else.
      for (int i = 0; i < SELECTION_CHECKS && !result.has_value() && !context.stopped(); i++) {
        if (i > 0)
          usleep(SETTLE_TIME_US);
        result = read_screen(context, session, { 6, 1 });
        if (!result.has_value() && port.last_error().empty())
          break; // The modem isn't answering at all
      }
      if (!result.has_value() && !port.last_error().empty())
        result = read_screen(context, session, { 0 });
      break;
    case request::kind::CONFIRM_TEXT:
      // After a confirmed text the card usually goes back to a menu, sometimes to another text
      if (answer(session, acknowledge_command(session.qualifier), notice))
        result = read_screen(context, session, { 0, 6, 1 });
      break;
    case request::kind::BACK:
      // ^STGR=6,1,0,0 closes the whole submenu, landing on the main menu of the card
      if (session.level == 0 || port.command(CLOSE_SUBMENU).has_value()) {
        usleep(SETTLE_TIME_US);
        result = read_screen(context, session, { 0, 6 });
      }
      break;
    }
    if (result.has_value())
      result->notice = std::move(notice);

    context.post([this, level = session.level, refused, result = std::move(result)] {
      if (result.has_value()) {
        failures = 0;
        switch (result->type) {
        case command::kind::MENU: {
          menu_level = level;
          if (result->notice.empty())
            show_menu(result->menu);
          else
            show_notice(result->notice, result->menu);
          return;
        }
        case command::kind::TEXT:
          show_text(result->notice.empty() ? result->text : result->notice + "\n" + result->text);
          return;
        case command::kind::ERROR:
          break;
        }
      }
      show_error(refused);
    });
  }

  if (context.stopped())
    close(port);
}

void sim_toolkit_app::on_enter(app_api_t) {
  if (!running) {
    running = true;
    session = std::make_shared<at_session>();
    get_ui_session().replace_screen_norender(make_loading_screen());
    post(request{ .type = request::kind::MAIN_MENU });
  }
  get_ui_session().on_enter();
}

void sim_toolkit_app::on_leave(app_api_t) {
  get_ui_session().on_leave();
  running = false;
  // Closing the session talks to the modem, so it can't happen on this thread
  tasks.run([session = std::move(session)](const ui::background_tasks::context &) {
    const std::scoped_lock port_lock(port_mutex);
    close(session->port);
  });
  tasks.stop();
}

void sim_toolkit_app::show_notice(const std::string &notice, const stk::menu &menu) {
  ui::screens::menu_screen::actions_vector_t actions;
  actions.emplace_back(
    std::make_unique<ui::actions::button>(GLYPH_ARROW_BACK " OK", [this, menu] { show_menu(menu); }));
  actions.emplace_back(std::make_unique<ui::actions::label>(notice));
  get_ui_session().replace_screen(std::make_unique<ui::screens::menu_screen>(std::move(actions), "SIM toolkit"));
}

void sim_toolkit_app::show_menu(const stk::menu &menu) {
  ui::screens::menu_screen::actions_vector_t actions;
  // If the card offers its own back entry, leave the navigation to it: on eSTKme the applet whose menu is showing
  // gets unmounted when the custom menu exits from its submenu, and nothing but a re-open brings it back.
  const bool has_sim_back = std::any_of(menu.items.begin(), menu.items.end(), [](const stk::item &item) {
    return item.index == stk::ITEM_SIM_BACK;
  });
  if (has_sim_back)
    // Leave the navigation to the card's own back entry: on eSTKme the applet whose menu is showing gets unmounted
    // when the custom menu exits from its submenu, and nothing but a re-open brings it back.
    actions.emplace_back(std::make_unique<ui::actions::button>(
      GLYPH_ARROW_BACK " Back",
      [this, menu] { post_and_wait(request{ request::kind::SELECT_ITEM, stk::ITEM_SIM_BACK }); }));
  else if (menu_level > 0)
    // The card doesn't offer its own back entry from this submenu: close it, landing on its main menu
    actions.emplace_back(std::make_unique<ui::actions::button>(GLYPH_ARROW_BACK " Back",
                                                               [this] { post_and_wait(request{ request::kind::BACK }); }));
  else
    // Already at the main menu of the card, without a back entry of its own: this one leaves the app
    actions.emplace_back(std::make_unique<ui::actions::button>(GLYPH_ARROW_BACK " Back",
                                                               [this] { controller_api->goto_main_menu(); }));

  if (menu.items.empty()) {
    actions.emplace_back(std::make_unique<ui::actions::label>("The menu is empty"));
  } else {
    for (const stk::item &item : menu.items) {
      if (item.is_label) {
        actions.emplace_back(std::make_unique<ui::actions::label>(item.text, false));
        continue;
      }
      // The card's own back entry shows up in the list too: its position carries meaning - it may not be last
      actions.emplace_back(std::make_unique<ui::actions::button>(
        item.text,
        [this, index = item.index] { post_and_wait(request{ request::kind::SELECT_ITEM, index }); },
        true));
    }
    actions.emplace_back(std::make_unique<ui::actions::page_break>());
    actions.emplace_back(std::make_unique<ui::actions::button>(GLYPH_REFRESH " Refresh", [this] {
      post_and_wait(request{ .type = request::kind::MAIN_MENU });
    }));
  }

  get_ui_session().replace_screen(std::make_unique<ui::screens::menu_screen>(std::move(actions), menu.title));
}

void sim_toolkit_app::show_text(const std::string &text) {
  ui::screens::menu_screen::actions_vector_t actions;
  actions.emplace_back(std::make_unique<ui::actions::button>(GLYPH_ARROW_BACK " OK", [this] {
    post_and_wait(request{ .type = request::kind::CONFIRM_TEXT });
  }));
  actions.emplace_back(std::make_unique<ui::actions::label>(text));
  get_ui_session().replace_screen(std::make_unique<ui::screens::menu_screen>(std::move(actions), "SIM toolkit"));
}

DECLARE_CPP_APP("SIM toolkit", sim_toolkit_app);
