#include "unit.hpp"

#include <atomic>
#include <chrono>
#include <thread>

#include "ui/at_client.hpp"

using std::chrono::steady_clock;

/** Too long for the test: reaching it is a failure */
static constexpr int FOREVER_MS = 60000;

static std::string only_line(const std::optional<std::vector<std::string>> &reply) {
  check(reply.has_value(), "the command failed");
  check_equal(reply->size(), 1u, "lines in the reply");
  return reply->front();
}

TEST(at_client, port_is_closed_on_destruction) {
  const auto modem = use_modem<echo_modem>();
  {
    ui::at_client port;
    check(port.connect() && port.connect(), "cannot connect");
    check_equal(modem->opened_ports(), 1u, "times that the port was opened");
    check_equal(only_line(port.command("AT+ECHO=hi")), "+ECHO: hi", "reply");
  }
  wait_until([&] { return modem->open_ports() == 0; }, "the port to be closed");
}

TEST(at_client, missing_port_fails) {
  ui::at_client port;
  check(!port.connect(), "it connected to nothing");
  check(!port.command("AT").has_value(), "a command succeeded without a port");
}

TEST(at_client, unsolicited_lines_are_reported) {
  const auto modem = use_modem<echo_modem>();
  ui::at_client port;
  std::vector<std::string> unsolicited;
  port.set_unsolicited_handler([&](const std::string &line) { unsolicited.push_back(line); });
  port.connect();
  modem->send({ "^STIN: 0, 0, 0", "noise" });
  (void) port.command("AT+ECHO=x");
  check_equal(unsolicited, std::vector<std::string>{ "^STIN: 0, 0, 0", "+ECHO: x" }, "lines");
}

TEST(at_client, issue8_late_reply_is_not_the_next_answer) {
  const auto modem = use_modem<echo_modem>();
  ui::at_client port;
  port.connect();
  for (const auto &late : { std::vector<std::string>{ "+ECHO: late", "OK" }, { "+CME ERROR: 100" }, { "OK" } }) {
    check(!port.command("AT+SLOW", 20).has_value(), "the command should time out");
    check_equal(port.last_error(), "", "error of a command that timed out");
    modem->send(late);
    check_equal(only_line(port.command("AT+ECHO=mine", FOREVER_MS)), "+ECHO: mine", "reply");
  }
}

TEST(at_client, issue8_timeout_covers_the_whole_command) {
  const auto modem = use_modem<echo_modem>();
  ui::at_client port;
  port.connect();
  // The other lines must not extend the timeout
  std::atomic<bool> done = false;
  std::thread chatter([&] {
    // Give up at some point, to fail rather than hang
    for (const auto end = steady_clock::now() + std::chrono::seconds(5); !done && steady_clock::now() < end;) {
      modem->send({ "^RSSI: 20" });
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
  });
  const auto start = steady_clock::now();
  const bool succeeded = port.command("AT+SLOW", 200).has_value();
  const auto elapsed = steady_clock::now() - start;
  done = true;
  chatter.join();
  check(!succeeded, "the command should time out");
  check(elapsed < std::chrono::seconds(4), "the timeout started over at every line");
}

TEST(at_client, issue8_cme_error_ends_the_command) {
  use_modem<echo_modem>();
  ui::at_client port;
  port.connect();
  const auto start = steady_clock::now();
  check(!port.command("AT+FAIL", FOREVER_MS).has_value(), "the command should fail");
  check(steady_clock::now() - start < std::chrono::seconds(10), "it waited for the timeout");
  check_equal(port.last_error(), "+CME ERROR: 100", "error");
  check_equal(only_line(port.command("AT+ECHO=next", FOREVER_MS)), "+ECHO: next", "reply after an error");
  check_equal(port.last_error(), "", "error after a success");
}
