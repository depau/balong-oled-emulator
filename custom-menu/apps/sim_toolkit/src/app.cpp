#include <list>
#include <memory>
#include <mutex>
#include <unistd.h>
#include <utility>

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
    enum class kind { MAIN_MENU, SELECT_ITEM, CONFIRM_TEXT, GO_BACK, END_SESSION } type;
    int value = 0;
  };

  /** What the SIM is currently asking, as classified from the ^STGI and ^STIN replies */
  struct command {
    enum class kind { MENU, TEXT, ERROR } type = kind::ERROR;
    stk::menu menu;
    std::string text;
  };

  /**
   * The state shared with the worker thread. Every time the app is entered it gets a new one, since the worker of the
   * previous session may still be waiting for the modem.
   */
  struct at_session {
    // Only used by the worker, while holding port_mutex
    ui::at_client port;
    /** The AT type number of the current STK command, used as ^STGR's first parameter */
    int current_type = 0;

    // Protects the fields below
    std::mutex mutex;
    std::list<request> requests;
    bool draining = false;
  };

  /** Held by the worker that is using the AT port, which can't serve two sessions at the same time */
  static inline std::mutex port_mutex;

  app_api_t controller_api = nullptr;
  std::shared_ptr<at_session> session;
  ui::background_tasks tasks;
  bool running = false;

  /**
   * Classify the current state by asking the SIM what it wants.
   */
  static std::optional<command> query(ui::at_client &port);

  /**
   * Classify raw lines from the card into a menu or a text to display.
   */
  static std::optional<command> classify(const std::vector<std::string> &lines);

  /**
   * Tell the SIM what the user answered, then ask the card what it wants next.
   *
   * This port does not deliver the card's proactive commands spontaneously, so after the
   * terminal response the next command must be polled, trying the given query types in
   * order until one answers.
   */
  static std::optional<command> respond(const ui::background_tasks::context &context,
                                        ui::at_client &port,
                                        const std::string &at_command,
                                        const std::vector<int> &probe_types);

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

  void show_text(const std::string &text);

  void show_error(const std::string &message) {
    ui::screens::menu_screen::actions_vector_t actions;
    actions.emplace_back(std::make_unique<ui::actions::button>(GLYPH_ARROW_BACK " Back",
                                                               [this] { controller_api->goto_main_menu(); }));
    actions.emplace_back(std::make_unique<ui::actions::label>(message));
    get_ui_session().replace_screen(std::make_unique<ui::screens::menu_screen>(std::move(actions), "SIM toolkit"));
  }

public:
  sim_toolkit_app() = default;

  explicit sim_toolkit_app(const app_api_t controller_api) :
    ui_session_app(controller_api), controller_api(controller_api), tasks(controller_api) {}

  void on_enter(app_api_t);
  void on_leave(app_api_t);

  wake_state_t get_minimum_wake_state(app_api_t) { return running ? WAKE_STATE_DIM : WAKE_STATE_SLEEP; }
};

std::optional<sim_toolkit_app::command> sim_toolkit_app::classify(const std::vector<std::string> &lines) {
  command result;
  if (const auto menu = stk::parse_menu(lines)) {
    result.type = command::kind::MENU;
    result.menu = std::move(*menu);
    return result;
  }

  for (const std::string &line : lines) {
    if (line.starts_with("^STGI:")) {
      const size_t quote = line.find('"');
      if (quote == std::string::npos)
        continue;
      result.type = command::kind::TEXT;
      result.text = stk::decode_text(line.substr(quote + 1));
      return result;
    }
  }
  return std::nullopt;
}

std::optional<sim_toolkit_app::command> sim_toolkit_app::query(ui::at_client &port) {
  const auto lines = port.command("AT^STGI=0,0");
  if (!lines.has_value()) {
    // Without a menu there is no session
    return std::nullopt;
  }
  return classify(*lines);
}

std::optional<sim_toolkit_app::command> sim_toolkit_app::respond(const ui::background_tasks::context &context,
                                                                 ui::at_client &port,
                                                                 const std::string &at_command,
                                                                 const std::vector<int> &probe_types) {
  const auto reply = port.command(at_command);
  if (!reply.has_value())
    return std::nullopt;

  // The modem needs a moment after the terminal response before the next command is
  // queryable; asking too soon fails with +CME ERROR: 100
  usleep(500000);

  for (const int probe : probe_types) {
    if (context.stopped())
      break;
    if (const auto lines = port.command("AT^STGI=" + std::to_string(probe) + ",0");
        lines.has_value() && classify(*lines).has_value())
      return classify(*lines);
  }
  return std::nullopt;
}

void sim_toolkit_app::drain(const ui::background_tasks::context &context, at_session &session) {
  const std::scoped_lock port_lock(port_mutex);
  ui::at_client &port = session.port;
  int &current_type = session.current_type;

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

    // Once the app is closed nobody is waiting for the results, but the SIM must still be told
    if (context.stopped() && req.type != request::kind::END_SESSION)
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
    switch (req.type) {
    case request::kind::MAIN_MENU:
      current_type = 0;
      result = query(port);
      break;
    case request::kind::SELECT_ITEM:
      // Selecting an item usually leads to a submenu (query type 6), sometimes a text (1)
      result = respond(context, port, "AT^STGR=" + std::to_string(current_type) + ",1,1," + std::to_string(req.value),
                       {6, 1, 0});
      break;
    case request::kind::CONFIRM_TEXT:
      // After a confirmed text the card goes back to its main menu
      result = respond(context, port, "AT^STGR=" + std::to_string(current_type) + ",1", {0, 6});
      break;
    case request::kind::GO_BACK:
      // Result 3 goes back to the parent menu, i.e. the main menu (answer type 0)
      result = respond(context, port, "AT^STGR=0,1,3,0", {0, 6});
      break;
    case request::kind::END_SESSION:
      // Result 0 ends the session
      result = respond(context, port, "AT^STGR=0,1,0", {});
      break;
    }

    // The reply tag maps to the answer type of the next ^STGR: 9 is a submenu (answers
    // as 6), 6 is the main menu (answers as 0), and texts are acknowledged as type 1
    if (result.has_value()) {
      if (result->type == command::kind::MENU)
        current_type = result->menu.type == 9 ? 6 : 0;
      else if (result->type == command::kind::TEXT)
        current_type = 1;
    }

    context.post([this, result = std::move(result)] {
      if (result.has_value()) {
        switch (result->type) {
        case command::kind::MENU:
          show_menu(result->menu);
          return;
        case command::kind::TEXT:
          show_text(result->text);
          return;
        case command::kind::ERROR:
          break;
        }
      }
      show_error("The SIM toolkit is not available");
    });
  }

  if (context.stopped())
    port.disconnect();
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
  // Closing the port talks to the modem, so it can't happen on this thread
  tasks.run([session = std::move(session)](const ui::background_tasks::context &) {
    const std::scoped_lock port_lock(port_mutex);
    session->port.disconnect();
  });
  tasks.stop();
}

void sim_toolkit_app::show_menu(const stk::menu &menu) {
  ui::screens::menu_screen::actions_vector_t actions;
  actions.emplace_back(std::make_unique<ui::actions::button>(GLYPH_ARROW_BACK " Back", [this] {
    post(request{ .type = request::kind::END_SESSION });
    controller_api->goto_main_menu();
  }));

  if (menu.items.empty()) {
    actions.emplace_back(std::make_unique<ui::actions::label>("The menu is empty"));
  } else {
    for (const stk::item &item : menu.items) {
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
