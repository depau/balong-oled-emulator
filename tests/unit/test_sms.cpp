#include "unit.hpp"

#include <cstdlib>
#include <sstream>

#include "symbols.h"

namespace {
/** Uses fake_sms_client.py, that has 35 messages unless there is another sms.json */
struct sms_app : fake_controller {
  explicit sms_app(const bool small = false) : fake_controller(small) { load("sms"); }

  void open() {
    enter();
    wait_selected("Back");
  }

  /** Get the requests that change something */
  static std::string changes() {
    std::string result;
    std::istringstream calls(read_file("sms_calls"));
    for (std::string line; std::getline(calls, line);) {
      if (!line.starts_with("sms-"))
        result += line + ";";
    }
    return result;
  }
};
} // namespace

static void check_contains(const std::string &text, const std::string &wanted) {
  check(text.find(wanted) != std::string::npos, to_text(wanted) + " is missing from " + to_text(text));
}

TEST(sms, pages_are_loaded_on_demand) {
  sms_app app;
  app.enter();
  check(app.screen.contains("Reading"), "the loading screen is missing");
  app.wait_text("Unread: 2");
  check_equal(read_file("sms_calls"), "sms-count\nsms-list 1 15\n", "requests");
  auto entries = app.walk();
  check_equal(entries.size(), 1u + 15 + 2, "number of entries");
  check_equal(entries[1], "Bank Your code is 1234", "first message");
  check_equal(entries[16], "Older messages", "next page");

  app.select("Older messages");
  app.wait_text("SMS, page 2");
  check_equal(app.walk()[1], "+390000000016 Message 16", "first message of the second page");
  app.select("Older messages");
  app.wait_text("SMS, page 3");
  entries = app.walk();
  check_equal(entries.size(), 1u + 5 + 1, "number of entries on the last page");
  check_equal(entries.back(), "Refresh", "last entry");

  app.select("Newer messages");
  app.wait_text("SMS, page 2");
  app.select("Newer messages");
  app.wait_text("Unread: 2");
  app.select("Back");
  check(!app.active, "the app did not close");
  check_equal(sms_app::changes(), "", "changes");
}

TEST(sms, no_empty_page_after_a_full_one) {
  std::string messages;
  for (int i = 0; i < 15; i++)
    messages += (i ? "," : "") + std::string(R"({"phone": "1", "content": "Text )") + std::to_string(i) + "\"}";
  write_file("sms.json", "[" + messages + "]");
  sms_app app;
  app.open();
  check_equal(app.walk().size(), 1u + 15 + 1, "number of entries");
}

TEST(sms, empty_inbox) {
  write_file("sms.json", "[]");
  sms_app app;
  app.open();
  check_equal(app.walk(), std::vector<std::string>{ "Back", "No messages", "Refresh" }, "entries");
}

TEST(sms, shows_the_whole_text) {
  for (const bool small : { false, true }) {
    sms_app app(small);
    app.open();
    for (int i = 0; i < 2; i++)
      app.press(BUTTON_MENU);
    app.press(BUTTON_POWER);
    app.wait_selected("Back");
    std::string text = app.read_all();
    check_contains(text, "2025-12-24 10:20:30");
    check_contains(text, "(Giga 150)");
    check_contains(text, "24/12");
    check_contains(text, "9.99€ &");
    check_contains(text, "it's active");
    check_contains(text, "Perché");
    check_contains(text, "<Reply");
    check_contains(text, "The end.");
  }
}

TEST(sms, control_characters_and_odd_entities) {
  // The fonts have icons in place of the control characters
  write_file("sms.json", R"([{"phone": "1", "content": "a\tb\u0007c\r\nd"}])");
  sms_app app;
  app.open();
  app.select("1 a b c d");
  app.press(BUTTON_MENU);
  app.press(BUTTON_MENU);
  check_equal(app.screen.selected, "a b c d", "text");
  check(app.screen.raw.find_first_of("\t\x07\r") == std::string::npos, "control characters on the screen");
}

TEST(sms, opening_marks_as_read) {
  sms_app app;
  app.open();
  check_contains(app.screen.raw, GLYPH_RADIO_BUTTON_CHECKED " Bank");
  app.select("Bank Your code is 1234");
  app.wait_text("2025-12-24");
  check_equal(sms_app::changes(), "set-read 40034;", "changes");
  app.select("Back");
  check_equal(app.screen.selected, "Bank Your code is 1234", "active entry");
  check(app.screen.raw.find(GLYPH_RADIO_BUTTON_CHECKED " Bank") == std::string::npos, "it's still marked");
  check_contains(app.read_all(), "Unread: 1");

  app.select("Bank Your code is 1234");
  app.wait_text("2025-12-24");
  check_equal(sms_app::changes(), "set-read 40034;", "changes after opening it again");
}

TEST(sms, can_be_read_even_if_marking_fails) {
  write_file("sms_mode", "error set-read");
  sms_app app;
  app.open();
  app.select("Bank Your code is 1234");
  app.wait_text("2025-12-24");
  app.select("Back");
  check_contains(app.read_all(), "Unread: 2");
}

TEST(sms, deleting_needs_a_confirmation) {
  sms_app app;
  app.open();
  app.select("+390000000004 Message 4");
  app.select("Delete");
  check_equal(app.screen.selected, "No", "default choice");
  app.press(BUTTON_POWER);
  check(app.screen.contains("2025-12-24"), "it did not return to the message");
  check_equal(sms_app::changes(), "", "changes without confirming");

  app.select("Delete");
  app.select("Yes");
  app.wait_selected("+390000000005 Message 5"); // the next one takes its place
  check_equal(sms_app::changes(), "delete-sms 40031;", "changes");
  for (const std::string &entry : app.walk())
    check(entry != "+390000000004 Message 4", "it's still there");
}

TEST(sms, deleting_the_last_one_of_a_page_returns_to_the_previous) {
  std::string messages;
  for (int i = 0; i < 16; i++)
    messages += (i ? "," : "") + std::string(R"({"phone": "1", "content": "Text )") + std::to_string(i) + "\"}";
  write_file("sms.json", "[" + messages + "]");
  sms_app app;
  app.open();
  app.select("Older messages");
  app.wait_text("SMS, page 2");
  app.select("1 Text 15");
  app.select("Delete");
  app.select("Yes");
  app.wait_selected("1 Text 0");
  check_equal(app.walk().size(), 1u + 15 + 1, "number of entries");
}

TEST(sms, truncated_pages_are_read_in_smaller_parts) {
  // The slashes are encoded as 6 bytes. The first message doesn't fit in a response, even alone.
  std::string messages = R"({"phone": "0", "content": "Start )" + std::string(1500, '/') + " end\"}";
  for (int i = 1; i < 20; i++)
    messages += R"(,{"phone": "1", "content": "Text )" + std::to_string(i) + " " + std::string(200, '/') + "\"}";
  write_file("sms.json", "[" + messages + "]");
  sms_app app;
  app.open();
  const auto entries = app.walk();
  check_equal(entries.size(), 1u + 15 + 2, "number of entries");
  check(entries[1].starts_with("0 Start /"), "wrong first message: " + entries[1]);
  for (size_t i = 1; i < 15; i++)
    check(entries[i + 1].starts_with("1 Text " + std::to_string(i) + " "), "wrong message: " + entries[i + 1]);
}

TEST(sms, errors_can_be_retried) {
  for (const auto &[mode, message] : { std::pair("error", "error 100005"),
                                       std::pair("garbage", "Invalid response"),
                                       std::pair("exit", "failed with code 1"),
                                       std::pair("hang", "not responding") }) {
    write_file("sms_mode", mode);
    sms_app app;
    app.enter();
    app.wait([&] { return !app.screen.contains("Reading"); }, "an error");
    check_contains(app.read_all(), message);
    write_file("sms_mode", "");
    app.select("Retry");
    app.wait_text("Unread: 2");
  }
}

TEST(sms, missing_client) {
  setenv("SMS_WEBHOOK_CLIENT", "/does/not/exist", 1);
  sms_app app;
  app.open();
  check_contains(app.read_all(), "not installed");
  app.select("Back");
  check(!app.active, "the app did not close");
}

TEST(sms, failed_deletion_can_be_retried) {
  sms_app app;
  app.open();
  app.select("+390000000004 Message 4");
  write_file("sms_mode", "error delete-sms");
  app.select("Delete");
  app.select("Yes");
  app.wait_text("error 100005");
  write_file("sms_mode", "");
  app.select("Retry");
  app.wait_selected("+390000000005 Message 5");
}

TEST(sms, loading_can_be_left_at_any_time) {
  write_file("sms_mode", "hang");
  sms_app app;
  app.enter();
  app.press(BUTTON_MENU);
  check(!app.active, "the app did not close");
  write_file("sms_mode", "");
  app.open();
  check_contains(app.screen.text, "Unread: 2");
}
