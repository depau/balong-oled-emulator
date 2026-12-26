#include <chrono>
#include <cstdlib>
#include <string>
#include <unistd.h>
#include <utility>
#include <vector>

#include "ui/subprocess.hpp"
#include "wifi_client.hpp"

namespace {

constexpr const char *DEFAULT_SCRIPT = "/app/hijack/bin/wifi_control.sh";
/** The script itself waits up to 10 seconds while the router is busy */
constexpr std::chrono::seconds TIMEOUT{ 30 };

/** Get the value from a "name=value" line. Empty if there isn't any. */
std::string get_value(const std::string &output, const std::string &name) {
  const std::string lines = "\n" + output;
  const std::string prefix = "\n" + name + "=";
  const size_t start = lines.find(prefix);
  if (start == std::string::npos)
    return "";
  const size_t value = start + prefix.size();
  return lines.substr(value, lines.find('\n', value) - value);
}

std::string call(std::vector<std::string> &&arguments) {
  const char *custom_script = getenv("WIFI_CONTROL"); // for the tests
  const char *script = custom_script != nullptr ? custom_script : DEFAULT_SCRIPT;
  if (access(script, R_OK) != 0)
    throw wifi::error("wifi_control.sh is not installed");

  arguments.insert(arguments.begin(), { "sh", script });
  subprocess::process process;
  if (process.run(arguments))
    throw wifi::error("Cannot run wifi_control.sh");
  const auto deadline = std::chrono::steady_clock::now() + TIMEOUT;
  while (process.is_alive()) {
    if (std::chrono::steady_clock::now() > deadline)
      throw wifi::error("The router is not responding");
    usleep(10000);
  }

  const int exit_code = process.get_exit_code().value_or(-1);
  std::string output = process.take_stdout();
  if (exit_code != 0) {
    const std::string code = get_value(output, "error");
    throw wifi::error(code.empty() ? "wifi_control.sh failed with code " + std::to_string(exit_code)
                                   : "The router returned error " + code);
  }
  return output;
}

} // namespace

wifi::status wifi::parse_status(const std::string &output) {
  status status{ .restore_pending = get_value(output, "restore") == "1" };
  for (int id = 1; id <= 2; id++) {
    const std::string suffix = std::to_string(id);
    const std::string enabled = get_value(output, "enabled" + suffix);
    if (enabled.empty())
      continue;
    status.radios.push_back({ .id = id,
                              .enabled = enabled == "1",
                              .wps_active = get_value(output, "wps" + suffix) == "1",
                              .ssid = get_value(output, "ssid" + suffix) });
  }
  if (status.radios.empty())
    throw error("Cannot read the state of the Wi-Fi");
  return status;
}

wifi::status wifi::read_status() {
  return parse_status(call({ "status" }));
}

void wifi::enable(const int radio) {
  call({ "set", std::to_string(radio), "1" });
  keep_off(); // only now, in case it failed
}

void wifi::disable(const int radio) {
  call({ "arm" });
  call({ "set", std::to_string(radio), "0" });
}

void wifi::keep_off() {
  call({ "cancel" });
}

void wifi::set_wps(const int radio, const bool active) {
  call({ "wps", std::to_string(radio), active ? "pbc" : "stop" });
}
