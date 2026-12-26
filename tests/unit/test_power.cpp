#include "unit.hpp"

using lines_t = std::vector<std::string>;

namespace {
struct power_app : fake_controller {
  std::shared_ptr<ok_modem> modem = use_modem<ok_modem>();

  power_app() {
    load("power");
    enter();
  }
};
} // namespace

static const std::vector<std::pair<std::string, std::string>> ACTIONS{
  { "Restart menu", "Would run: exit" },
  { "Reboot device", "Would run: at AT^RESET" },
  { "Power off", "Would run: at AT+CFUN=8" },
};

TEST(power, no_is_the_default) {
  power_app app;
  check_equal(app.walk(), lines_t{ "Back", "Restart menu", "Reboot device", "Power off" }, "entries");
  // This would really send the commands, if there was any
  setenv("BALONG_DEVICE", "1", 1);
  setenv("POWER_REBOOT_CMD", "at", 1);
  setenv("POWER_OFF_CMD", "at", 1);
  for (const auto &[action, outcome] : ACTIONS) {
    if (action == "Restart menu")
      setenv("BALONG_DEVICE", "0", 1); // it would end the test
    app.select(action);
    check_equal(app.screen.selected, "No", "default for " + action);
    check_equal(app.walk(), lines_t{ "No", "Yes" }, "choices for " + action);
    app.press(BUTTON_POWER);
    check_equal(app.screen.selected, "Back", "active entry after refusing");
    setenv("BALONG_DEVICE", "1", 1);
  }
  app.advance(1000);
  check_equal(app.modem->opened_ports(), 0u, "times that the AT port was opened");
}

TEST(power, nothing_is_run_outside_the_device) {
  unsetenv("BALONG_DEVICE");
  power_app app;
  for (const auto &[action, outcome] : ACTIONS) {
    app.select(action);
    app.select("Yes");
    app.wait_text("Dry run");
    const std::string text = app.read_all();
    check(text.find(outcome) != std::string::npos, "\"" + outcome + "\" is missing from " + text);
    app.select("Back");
  }
  check_equal(app.modem->opened_ports(), 0u, "times that the AT port was opened");
}

TEST(power, at_commands_on_the_device) {
  fakes::sleep_speedup = 1000;
  setenv("BALONG_DEVICE", "1", 1);
  // Only the AT methods: the others would act on this computer, if they could
  setenv("POWER_REBOOT_CMD", "at", 1);
  setenv("POWER_OFF_CMD", "at", 1);
  power_app app;
  lines_t expected;
  for (const auto &[action, command] : { std::pair("Reboot device", "AT^RESET"), std::pair("Power off", "AT+CFUN=8") }) {
    app.select(action);
    app.select("Yes");
    expected.emplace_back(command);
    app.wait([&] { return app.modem->commands() == expected; }, command);
    app.wait_text("no effect");
    app.select("Back");
  }
}

TEST(power, leaving_cancels_the_remaining_methods) {
  setenv("BALONG_DEVICE", "1", 1);
  setenv("POWER_REBOOT_CMD", "at", 1);
  power_app app;
  app.select("Reboot device");
  app.select("Yes");
  app.wait([&] { return app.modem->commands().size() == 1; }, "the command");
  app.press(BUTTON_MENU);
  check(!app.active, "the app did not close");
  app.enter();
  check_equal(app.screen.selected, "Back", "active entry");
}

TEST(power, custom_methods) {
  setenv("POWER_REBOOT_CMD", "AT+CUSTOM", 1);
  setenv("POWER_OFF_CMD", "bogus", 1);
  power_app app;
  app.select("Reboot device");
  app.select("Yes");
  app.wait_text("Would run: at AT+CUSTOM");
  app.select("Back");
  app.select("Power off");
  app.select("Yes");
  app.wait_text("Error");
  check(app.read_all().find("POWER_OFF_CMD") != std::string::npos, "the error doesn't tell the variable");
}
