#include <algorithm>
#include <cstdio>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "apps/app_api.hpp"
#include "sms_client.hpp"
#include "symbols.h"
#include "ui/actions/button.hpp"
#include "ui/actions/label.hpp"
#include "ui/background_tasks.hpp"
#include "ui/screens/loading_screen.hpp"
#include "ui/screens/menu_screen.hpp"
#include "ui/ui_session_app.hpp"

/**
 * Shows the received messages, one page at a time. Messages are marked as read when opened, and can be deleted.
 */
class sms_app : public ui::ui_session_app<sms_app> {
  using actions_t = ui::screens::menu_screen::actions_vector_t;

  app_api_t controller_api = nullptr;
  ui::background_tasks tasks;
  bool running = false;
  sms::inbox_page page;

  /**
   * Run some work on a background thread, behind a loading screen. The work must not access the app's data.
   *
   * @param text The text of the loading screen
   * @param work Function to run. If it fails, the user can try again.
   * @param show Function that takes the result of the work, on the UI thread
   */
  template<typename Work, typename Show>
  void run(const std::string &text, Work work, Show show) {
    get_ui_session().replace_screen(
      std::make_unique<ui::screens::loading_screen>([this](int) { controller_api->goto_main_menu(); }, text));
    tasks.run([this, text, work, show](const ui::background_tasks::context &context) {
      try {
        context.post([show, result = work()] { show(result); });
      } catch (const sms::error &e) {
        context.post([this, text, work, show, message = std::string(e.what())] {
          show_error(message, [this, text, work, show] { run(text, work, show); });
        });
      }
    });
  }

  void show_menu(actions_t &&actions, const std::string &title, const size_t active_entry = 0) {
    auto screen = std::make_unique<ui::screens::menu_screen>(std::move(actions), title);
    screen->set_active_entry(active_entry);
    get_ui_session().replace_screen(std::move(screen));
  }

  void show_error(const std::string &message, std::function<void()> &&retry) {
    actions_t actions;
    actions.emplace_back(
      std::make_unique<ui::actions::button>(GLYPH_ARROW_BACK " Back", [this] { controller_api->goto_main_menu(); }));
    actions.emplace_back(std::make_unique<ui::actions::label>(message));
    actions.emplace_back(std::make_unique<ui::actions::button>(GLYPH_REFRESH " Retry", std::move(retry)));
    show_menu(std::move(actions), "SMS error");
  }

  /** Cut some text so that it fits on one line of the menu */
  std::string fit_line(std::string text) const {
    std::replace(text.begin(), text.end(), '\n', ' ');
    auto config = ui_text_config(*controller_api);
    const auto max_width = static_cast<float>(controller_api->get_screen_width()) -
                           2 * (ROOT_PADDING + MENUENTRY_PADDING);
    std::string line;
    for (size_t end = 1; end <= text.size(); end++) {
      if (end < text.size() && (text[end] & 0xC0) == 0x80)
        continue; // in the middle of a UTF-8 character
      std::string longer = text.substr(0, end) + (end < text.size() ? "..." : "");
      if (controller_api->clay_measure_text(longer, &config).width > max_width)
        break;
      line = std::move(longer);
    }
    return line;
  }

  /**
   * @param position The active message will be the one in this position. Without it, the first entry is active.
   */
  void load_page(const int number, const std::optional<size_t> position = std::nullopt) {
    run(
      "Reading SMS",
      [number] { return sms::read_inbox(number); },
      [this, position](const sms::inbox_page &result) {
        page = result;
        show_page(position);
      });
  }

  void show_page(const std::optional<size_t> position = std::nullopt) {
    actions_t actions;
    size_t active_entry = 0;
    if (page.number == 1) {
      actions.emplace_back(
        std::make_unique<ui::actions::button>(GLYPH_ARROW_BACK " Back", [this] { controller_api->goto_main_menu(); }));
    } else {
      actions.emplace_back(std::make_unique<ui::actions::button>(GLYPH_ARROW_BACK " Newer messages",
                                                                 [this] { load_page(page.number - 1); }));
    }
    if (page.unread > 0)
      actions.emplace_back(std::make_unique<ui::actions::label>("Unread: " + std::to_string(page.unread), false));
    if (page.messages.empty())
      actions.emplace_back(std::make_unique<ui::actions::label>("No messages"));

    for (size_t i = 0; i < page.messages.size(); i++) {
      const sms::message &message = page.messages[i];
      if (position && i <= *position)
        active_entry = actions.size();
      actions.emplace_back(
        std::make_unique<ui::actions::button>((message.unread ? GLYPH_RADIO_BUTTON_CHECKED " " : "") + message.phone +
                                                "\n" + fit_line(message.text),
                                              [this, i] { open_message(i); }));
    }

    if (page.has_more)
      actions.emplace_back(
        std::make_unique<ui::actions::button>("Older messages", [this] { load_page(page.number + 1); }));
    actions.emplace_back(std::make_unique<ui::actions::button>(GLYPH_REFRESH " Refresh", [this] { load_page(1); }));
    show_menu(std::move(actions), page.number == 1 ? "SMS" : "SMS, page " + std::to_string(page.number), active_entry);
  }

  void open_message(const size_t position) {
    if (!page.messages[position].unread)
      return show_message(position);
    run(
      "Opening",
      [index = page.messages[position].index] {
        try {
          sms::set_read(index);
          return true;
        } catch (const sms::error &e) {
          // It can be read anyway, and it will still be shown as unread
          fprintf(stderr, "sms: cannot mark the message as read: %s\n", e.what());
          return false;
        }
      },
      [this, position](const bool marked) {
        if (marked) {
          page.messages[position].unread = false;
          page.unread--;
        }
        show_message(position);
      });
  }

  void show_message(const size_t position) {
    const sms::message &message = page.messages[position];
    actions_t actions;
    actions.emplace_back(
      std::make_unique<ui::actions::button>(GLYPH_ARROW_BACK " Back", [this, position] { show_page(position); }));
    actions.emplace_back(std::make_unique<ui::actions::label>(message.phone + "\n" + message.date));
    actions.emplace_back(std::make_unique<ui::actions::label>(message.text.empty() ? "(empty)" : message.text));
    actions.emplace_back(
      std::make_unique<ui::actions::button>("Delete", [this, position] { confirm_delete(position); }));
    show_menu(std::move(actions), "Message");
  }

  void confirm_delete(const size_t position) {
    actions_t actions;
    // Small displays don't show the title
    actions.emplace_back(std::make_unique<ui::actions::label>("Delete this message?", false));
    actions.emplace_back(
      std::make_unique<ui::actions::button>(GLYPH_ARROW_BACK " No", [this, position] { show_message(position); }));
    actions.emplace_back(std::make_unique<ui::actions::button>("Yes", [this, position] {
      run(
        "Deleting",
        [index = page.messages[position].index] {
          sms::delete_message(index);
          return true;
        },
        [this, position](bool) { load_page(page.number, position); });
    }));
    show_menu(std::move(actions), "Delete", 1);
  }

public:
  explicit sms_app(const app_api_t controller_api) :
    ui_session_app(controller_api), controller_api(controller_api), tasks(controller_api) {}

  void on_enter(app_api_t) {
    // This is also called when the display wakes up
    if (!std::exchange(running, true))
      load_page(1);
    get_ui_session().on_enter();
  }

  void on_leave(app_api_t) {
    get_ui_session().on_leave();
    tasks.stop();
    running = false;
  }
};

DECLARE_CPP_APP("SMS", sms_app);
