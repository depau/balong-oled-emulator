#include "unit.hpp"

#include <algorithm>

#include "esim_client.hpp"

// ------------------------------------------------------------
// ES10c client
// ------------------------------------------------------------

template<typename Function>
static std::string error_of(Function &&function) {
  try {
    function();
  } catch (const esim::error &e) {
    return e.what();
  }
  return "";
}

static void wait_released(const esim_modem &modem) {
  wait_until([&] { return modem.open_ports() == 0; }, "the AT port to be closed");
  check_equal(modem.open_channels(), 0u, "logical channels left open");
}

TEST(esim_manager, client_reads_the_profiles) {
  const auto modem = use_modem<esim_modem>();
  const auto profiles = esim::card().get_profiles();
  check_equal(profiles.size(), 3u, "number of profiles");
  check_equal(profiles[0].name, "Iliad", "name");
  check_equal(profiles[0].provider, "Provider Iliad", "provider");
  check_equal(profiles[1].iccid, "89390100000000000010", "ICCID, that has its digits swapped");
  check(profiles[0].enabled && !profiles[1].enabled && !profiles[2].enabled, "wrong enabled profile");
  wait_released(*modem);
}

TEST(esim_manager, client_reads_long_responses_in_chunks) {
  const auto modem = use_modem<esim_modem>();
  modem->chunk = 7;
  modem->profiles.assign(20, "Same name");
  check_equal(esim::card().get_profiles().size(), 20u, "number of profiles");
}

TEST(esim_manager, client_reads_the_card_info) {
  use_modem<esim_modem>();
  const auto info = esim::card().get_info();
  check_equal(info.eid, esim_modem::EID, "EID");
  check_equal(info.firmware, "4.2.1", "firmware");
  check_equal(info.free_memory, 300 * 1024, "free memory");
}

TEST(esim_manager, client_enables_a_profile) {
  const auto modem = use_modem<esim_modem>();
  const auto profiles = esim::card().get_profiles();
  esim::card().enable_profile(profiles[2]);
  (void) esim::card().get_profiles();
  check(esim::card().get_profiles()[2].enabled, "the profile is not enabled");
  wait_released(*modem);
}

TEST(esim_manager, client_explains_modem_errors) {
  const auto modem = use_modem<esim_modem>();
  for (const auto &[code, text] : { std::pair("10", "No SIM card"), std::pair("14", "busy"), std::pair("717", "estart") }) {
    modem->locked([&] { modem->error = std::string("+CME ERROR: ") + code; });
    const std::string error = error_of([] { (void) esim::card().get_profiles(); });
    check(error.find(text) != std::string::npos, std::string("wrong error for ") + code + ": " + error);
  }
}

TEST(esim_manager, issue14_cgla_length_counts_the_hex_digits) {
  const auto modem = use_modem<esim_modem>();
  (void) esim::card().get_profiles();
  (void) esim::card().get_info();
  check_equal(modem->wrong_lengths, 0, "commands with a wrong length");
  const auto commands = modem->commands();
  check(std::any_of(commands.begin(), commands.end(), [](const std::string &c) {
          return c == "AT+CGLA=1,34,\"80E291000CBF2D095C075A4F9F70909192\"";
        }), "the request of the profiles, that is 17 bytes, must have length 34");
}

TEST(esim_manager, issue4_requests_ask_for_a_response) {
  // The card returns 6B00 without the lowest bit of P1, that was the actual cause of this issue
  const auto modem = use_modem<esim_modem>();
  const auto profiles = esim::card().get_profiles();
  (void) esim::card().get_info();
  esim::card().enable_profile(profiles[1]);
  for (const std::string &command : modem->commands()) {
    if (command.starts_with("AT+CGLA="))
      check(command.find("\"80E291") != std::string::npos, "wrong P1 in " + command);
  }
}

TEST(esim_manager, client_detects_truncated_responses) {
  const auto modem = use_modem<esim_modem>();
  modem->chunk = 20;
  modem->truncated_responses = 5;
  check(!error_of([] { (void) esim::card().get_profiles(); }).empty(), "a truncated list was accepted");
}

// ------------------------------------------------------------
// App
// ------------------------------------------------------------

namespace {
struct esim_app : fake_controller {
  std::shared_ptr<esim_modem> modem = use_modem<esim_modem>();

  esim_app() { load("esim_manager"); }

  void open() {
    enter();
    wait_text("Iliad (on)");
  }

  template<typename Field>
  auto get(Field esim_modem::*field) {
    return modem->locked([&] { return (*modem).*field; });
  }

  /** Wait for an error, and return all its text */
  std::string wait_error() {
    wait([&] { return active && screen.selected == "Back" && !screen.contains("(on)"); }, "an error");
    return read_all();
  }
};
} // namespace

TEST(esim_manager, lists_the_profiles) {
  esim_app app;
  app.enter();
  check(app.screen.contains("Reading"), "the loading screen is missing");
  app.wait_text("Iliad (on)");
  check_equal(app.walk(),
              std::vector<std::string>{ "Back", "Iliad (on)", "Bootstrap", "Travel", "eSIM info", "Refresh" },
              "entries");
  app.select("Iliad (on)");
  check(app.read_all().find("Provider: Provider Iliad") != std::string::npos, "the provider is missing");
  app.select("Back");
  app.select("Back");
  check(!app.active, "the app did not close");
  wait_released(*app.modem);
}

TEST(esim_manager, shows_the_card_info) {
  esim_app app;
  app.open();
  app.select("eSIM info");
  app.wait_text("EID:");
  std::string text = app.read_all();
  check(text.find("Firmware: 4.2.1") != std::string::npos, "the firmware is missing from " + text);
  check(text.find("Free memory: 300 KB") != std::string::npos, "the free memory is missing from " + text);
  std::erase(text, ' '); // the number doesn't fit on one line
  check(text.find(esim_modem::EID) != std::string::npos, "the EID is missing from " + text);
}

TEST(esim_manager, switching_needs_a_confirmation) {
  esim_app app;
  app.open();
  app.select("Bootstrap");
  app.wait_text("Bootstrap?");
  check_equal(app.screen.selected, "Back", "default choice");
  app.press(BUTTON_POWER);
  app.wait_text("Iliad (on)");
  check_equal(app.get(&esim_modem::enable_requests), 0, "requests without confirming");

  app.select("Bootstrap");
  app.select("Enable profile");
  app.wait_text("Bootstrap (on)");
  check_equal(app.get(&esim_modem::enabled), 1, "enabled profile");
  check_equal(app.get(&esim_modem::enable_requests), 1, "requests");
}

TEST(esim_manager, errors_can_be_retried) {
  esim_app app;
  app.modem->error = "+CME ERROR: 10";
  app.enter();
  app.wait_text("No SIM card inserted");
  app.modem->locked([&] { app.modem->error.clear(); });
  app.select("Reload profiles");
  app.wait_text("Iliad (on)");
}

TEST(esim_manager, loading_can_be_left_at_any_time) {
  fakes::modem_speedup = 100;
  esim_app app;
  app.modem->muted = true;
  app.enter();
  app.press(BUTTON_MENU);
  check(!app.active, "the app did not close");
  app.modem->locked([&] { app.modem->muted = false; });
  app.open();
}

TEST(esim_manager, truncated_response_is_read_again) {
  esim_app app;
  app.modem->chunk = 20;
  app.modem->truncated_responses = 1;
  app.open();
}

TEST(esim_manager, issue4_reopens_an_out_of_sync_channel) {
  esim_app app;
  app.modem->out_of_sync_channels = 1;
  app.open();
  check_equal(app.get(&esim_modem::opened_channels), 2, "opened channels");
  wait_released(*app.modem);
}

TEST(esim_manager, issue4_persistent_failure_suggests_a_restart) {
  esim_app app;
  app.modem->out_of_sync_channels = 1000;
  app.enter();
  const std::string text = app.wait_error();
  check(text.find("6B00") != std::string::npos, "the status word is missing from " + text);
  check(text.find("estart") != std::string::npos || text.find("eboot") != std::string::npos,
        "no suggestion to restart the router in " + text);
  const int opened = app.get(&esim_modem::opened_channels);
  check(opened >= 2 && opened <= 3, "opened " + std::to_string(opened) + " channels instead of trying once more");
  wait_released(*app.modem);
}

TEST(esim_manager, issue4_failed_switch_is_not_a_success) {
  esim_app app;
  app.open();
  app.modem->locked([&] { app.modem->breaks_on_enable = true; });
  app.select("Bootstrap");
  app.select("Enable profile");
  app.wait([&] { return !app.screen.contains("Switching"); }, "the outcome");
  const std::string text = app.wait_error();
  check(text.find("Bootstrap (on)") == std::string::npos, "it claims that the profile was switched: " + text);
  check(app.get(&esim_modem::enable_requests) <= 2, "it keeps asking to enable the profile");
  check_equal(app.get(&esim_modem::enabled), 0, "enabled profile");
}

TEST(esim_manager, binary_nicknames_are_ignored) {
  const auto modem = use_modem<esim_modem>();
  modem->nickname = { 'E', 'S', 'T', 'K', 1 };
  check_equal(esim::card().get_profiles()[0].name, "Iliad", "name");
  modem->nickname = { 'W', 'o', 'r', 'k' };
  check(esim::card().get_profiles()[0].name.starts_with("Work"), "the real nicknames must be used");
}

TEST(esim_manager, profiles_with_the_same_name_can_be_told_apart) {
  const auto modem = use_modem<esim_modem>();
  modem->profiles = { "Iliad", "Roaming", "Roaming" };
  const auto profiles = esim::card().get_profiles();
  check_equal(profiles[0].name, "Iliad", "unique name");
  check_equal(profiles[1].name, "Roaming 0010", "first duplicate");
  check_equal(profiles[2].name, "Roaming 0020", "second duplicate");
}

TEST(esim_manager, dropped_responses_are_read_again) {
  const auto modem = use_modem<esim_modem>();
  modem->chunk = 60;
  modem->truncated_responses = 4;
  check_equal(esim::card().get_profiles().size(), 3u, "number of profiles");
  check_equal(modem->opened_channels, 1, "opened channels");
}

TEST(esim_manager, switching_closes_the_toolkit_screens) {
  for (const int screen : { 1, 6 }) {
    esim_app app;
    app.open();
    app.modem->locked([&] { app.modem->toolkit_screen = screen; });
    app.select("Bootstrap");
    app.select("Enable profile");
    app.wait_text("Bootstrap (on)");
    check_equal(app.get(&esim_modem::toolkit_screen), 0, "screen still waiting");
    check_equal(app.get(&esim_modem::loaded), 1, "profile used by the modem");
  }
}
