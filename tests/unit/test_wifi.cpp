#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <thread>
#include <unistd.h>

#include "unit.hpp"
#include "wifi_client.hpp"

using lines_t = std::vector<std::string>;

namespace {
/** Uses the actual wifi_control.sh, with fake_luarun.cpp */
struct wifi_app : fake_controller {
  explicit wifi_app(const bool small = false) : fake_controller(small) { load("wifi"); }

  ~wifi_app() { unlink("wifi_restore"); }

  void open() {
    enter();
    wait_selected("Back");
  }

  void turn_off(const std::string &entry) {
    select(entry);
    select("Yes");
    wait_text("within 2 minutes");
  }
};
} // namespace

static void check_contains(const std::string &text, const std::string &wanted) {
  check(text.find(wanted) != std::string::npos, to_text(wanted) + " is missing from " + to_text(text));
}

static bool is_restore_pending() {
  return access("wifi_restore", F_OK) == 0;
}

TEST(wifi, parse_status) {
  const auto status = wifi::parse_status("enabled1=0\nssid1=a=b "
                                         "enabled2=0\nwps1=0\nenabled2=1\nssid2=\nwps2=1\nrestore=1\n");
  check(status.restore_pending, "the restore is missing");
  check_equal(status.radios.size(), 2u, "number of radios");
  check(!status.radios[0].enabled && !status.radios[0].wps_active, "wrong state of the first radio");
  check_equal(status.radios[0].ssid, "a=b enabled2=0", "first SSID");
  check(status.radios[1].enabled && status.radios[1].wps_active, "wrong state of the second radio");
  check_equal(status.radios[1].ssid, "", "second SSID");
}

TEST(wifi, parse_status_with_missing_radios) {
  const auto status = wifi::parse_status("enabled1=\nssid1=\nwps1=\nenabled2=1\nssid2=x\nwps2=\n");
  check_equal(status.radios.size(), 1u, "number of radios");
  check_equal(status.radios[0].id, 2, "radio");
  check(!status.restore_pending, "there is no restore");
  try {
    wifi::parse_status("");
  } catch (const wifi::error &) {
    return;
  }
  check(false, "an empty output is accepted");
}

TEST(wifi, shows_the_networks) {
  write_file("dm.InternetGatewayDevice.X_Config.Wifi.Radio.2.Enable", "0");
  for (const bool small : { false, true }) {
    wifi_app app(small);
    app.open();
    check_equal(app.walk(),
                lines_t{ "Back", "2.4 GHz Home", "Start WPS 2.4 GHz", "5 GHz Home 5G", "Refresh" },
                "entries");
  }
  check_equal(read_file("dm_calls"), "", "changes");
}

TEST(wifi, turning_off_needs_a_confirmation) {
  wifi_app app;
  app.open();
  app.select("5 GHz Home 5G");
  check_equal(app.screen.selected, "No", "default choice");
  check_contains(app.screen.text, "may disconnect the UI. Turn off 5 GHz?");
  app.select("No");
  check_equal(app.screen.selected, "Back", "active entry after refusing");
  check_equal(read_file("dm_calls"), "", "changes without confirming");
  check(!is_restore_pending(), "the restore was armed without confirming");

  app.turn_off("5 GHz Home 5G");
  check_equal(read_file("dm_calls"), "2.Enable=0\n", "changes");
  check(is_restore_pending(), "the restore is not armed");
}

TEST(wifi, both_radios_are_restored_even_after_leaving) {
  setenv("WIFI_RESTORE_DELAY", "1", 1);
  wifi_app app;
  app.open();
  app.select("2.4 GHz Home");
  app.select("Yes");
  wait_until([] { return !read_file("dm_calls").empty(); }, "the radio to be disabled");
  app.leave();
  wait_until([] { return read_file("dm_calls") == "1.Enable=0\n1.Enable=1\n2.Enable=1\n" && !is_restore_pending(); },
             "the restore");
}

TEST(wifi, failed_restore_is_not_given_up) {
  setenv("WIFI_RESTORE_DELAY", "1", 1);
  wifi::disable(1);
  write_file("dm_error", "100005");
  wait_until([] { return read_file("dm_calls").ends_with("1.Enable=1\n2.Enable=1\n"); }, "the first attempt");
  check(is_restore_pending(), "it gave up");
}

TEST(wifi, only_the_last_restore_counts) {
  // Longer than the delayed writes of wifi_control.sh, so the first restore only wakes after the second one is armed
  setenv("WIFI_RESTORE_DELAY", "6", 1);
  wifi::disable(1);
  setenv("WIFI_RESTORE_DELAY", "30", 1);
  wifi::disable(2);
  std::this_thread::sleep_for(std::chrono::seconds(8));
  check_equal(read_file("dm_calls"), "1.Enable=0\n2.Enable=0\n", "changes");
  check(is_restore_pending(), "the last restore is not armed");
}

TEST(wifi, canceled_restore_does_nothing) {
  // Longer than the delayed writes of wifi_control.sh, so the restore only wakes after it is canceled
  setenv("WIFI_RESTORE_DELAY", "6", 1);
  wifi::disable(1);
  wifi::keep_off();
  std::this_thread::sleep_for(std::chrono::seconds(8));
  check_equal(read_file("dm_calls"), "1.Enable=0\n", "changes");
}

TEST(wifi, keeping_it_off_needs_a_confirmation) {
  wifi_app app;
  app.open();
  app.turn_off("2.4 GHz Home");
  app.select("Keep it off");
  check_equal(app.screen.selected, "No", "default choice");
  check(is_restore_pending(), "the restore was canceled without confirming");
  app.select("Yes");
  app.wait_selected("Back");
  check(!is_restore_pending(), "the restore is still armed");
}

TEST(wifi, turning_on_cancels_the_restore) {
  wifi_app app;
  app.open();
  app.turn_off("2.4 GHz Home");
  app.select("2.4 GHz Home");
  app.wait_text("Start WPS 2.4 GHz");
  check_equal(read_file("dm_calls"), "1.Enable=0\n1.Enable=1\n", "changes");
  check(!is_restore_pending(), "the restore is still armed");
}

TEST(wifi, failing_to_turn_on_keeps_the_restore) {
  wifi_app app;
  app.open();
  app.turn_off("2.4 GHz Home");
  write_file("dm_error", "100005");
  app.select("2.4 GHz Home");
  app.wait_text("error 100005");
  check(is_restore_pending(), "the restore was canceled");
  unlink("dm_error");
  app.select("Retry");
  app.wait_text("Start WPS 2.4 GHz");
}

TEST(wifi, nothing_is_turned_off_without_the_restore) {
  wifi_app app;
  app.open();
  setenv("WIFI_STATE_DIR", "/does/not/exist", 1);
  app.select("2.4 GHz Home");
  app.select("Yes");
  app.wait_text("failed with code 1");
  check_equal(read_file("dm_calls"), "", "changes");
}

TEST(wifi, waits_while_the_router_is_busy) {
  write_file("dm_error", "100004");
  wifi::enable(2);
  check_equal(read_file("dm_calls"), "2.Enable=1\n2.Enable=1\n", "changes");
}

TEST(wifi, wps) {
  wifi_app app;
  app.open();
  app.select("Start WPS 5 GHz");
  app.wait_selected("Back");
  app.select("Stop WPS 5 GHz");
  app.wait_selected("Back");
  const auto entries = app.walk();
  check(std::ranges::find(entries, "Start WPS 5 GHz") != entries.end(), "it can't be started again");
  check_equal(read_file("dm_calls"), "2.Ssid.1.WPS.WpsMode=pbc\n2.Ssid.1.WPS.WpsMode=stop\n", "changes");
}

TEST(wifi, missing_programs) {
  setenv("WIFI_LUARUN", "/does/not/exist", 1);
  wifi_app app;
  app.open();
  check_contains(app.read_all(), "failed with code 1");
  setenv("WIFI_CONTROL", "/does/not/exist", 1);
  app.select("Retry");
  app.wait_text("not installed");
  app.select("Back");
  check(!app.active, "the app did not close");
}
