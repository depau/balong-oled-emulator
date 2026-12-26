// Hello World and Matrix
#include "unit.hpp"

namespace {
struct hello_world : fake_controller {
  hello_world() {
    load("hello_world");
    enter();
  }
};
} // namespace

TEST(hello_world, main_menu) {
  hello_world app;
  check(app.screen.contains("Hello World"), "the title is missing");
  check_equal(app.walk(),
              std::vector<std::string>{ "Back", "Menu screen demo", "Loading screen demo", "Symbols demo" },
              "entries");
}

TEST(hello_world, menu_demo) {
  hello_world app;
  app.select("Menu screen demo");
  check_equal(app.walk(),
              std::vector<std::string>{ "Back", "Button", "Label", "Long label that spans multiple lines", "Checkbox",
                                        "Switch", "Radio 1", "Radio 2", "Disabled Button", "Disabled Toggle",
                                        "Disabled Radio" },
              "entries");
  for (const std::string entry : { "Checkbox", "Switch", "Radio 2" }) {
    while (app.screen.selected != entry)
      app.press(BUTTON_MENU);
    const std::string before = app.screen.raw;
    app.press(BUTTON_POWER);
    check_equal(app.screen.selected, entry, "active entry");
    check(app.screen.raw != before, "the icon of " + entry + " did not change");
  }
  for (const std::string entry : { "Disabled Button", "Disabled Toggle", "Disabled Radio" }) {
    while (app.screen.selected != entry)
      app.press(BUTTON_MENU);
    const std::string before = app.screen.raw;
    app.press(BUTTON_POWER);
    check(app.screen.raw == before, entry + " did something");
  }
  app.select("Back");
  check_equal(app.screen.selected, "Menu screen demo", "active entry of the main menu");
}

TEST(hello_world, loading_and_symbols_close_with_any_key) {
  hello_world app;
  for (const std::string entry : { "Loading screen demo", "Symbols demo" }) {
    for (const int button : { BUTTON_MENU, BUTTON_POWER }) {
      app.select(entry);
      check(!app.screen.contains("Hello World"), entry + " did not open");
      app.advance(500);
      app.press(button);
      check_equal(app.screen.selected, entry, "active entry");
    }
  }
}

TEST(hello_world, issue11_reopens_after_closing_the_last_screen) {
  hello_world app;
  for (int i = 0; i < 2; i++) {
    app.select("Back");
    check(!app.active, "the app did not close");
    app.screen = {};
    app.enter();
    check(app.active && app.screen.contains("Menu screen demo"), "the app did not open again");
  }
}

TEST(matrix, animates_until_a_key_is_pressed) {
  const auto modem = use_modem<ok_modem>();
  fake_controller app;
  app.load("matrix");
  for (const int button : { BUTTON_MENU, BUTTON_POWER }) {
    app.enter();
    app.enter(); // also called when waking up: it must not start twice
    size_t frames = app.frames;
    app.advance(1000);
    check(app.frames > frames + 20, "it's not animated");
    check_equal(app.active_timers(), 1u, "timers");

    app.press(button);
    check(!app.active, "the app did not close");
    frames = app.frames;
    app.advance(1000);
    check_equal(app.frames, frames, "frames drawn after closing");
    check_equal(app.active_timers(), 0u, "timers after closing");
  }
  check_equal(modem->opened_ports(), 0u, "times that the AT port was opened");
}

TEST(matrix, small_display) {
  fake_controller app(true);
  app.load("matrix");
  app.enter();
  app.advance(5000);
  app.leave();
}
