#pragma once

#include <stdexcept>
#include <string>
#include <vector>

/**
 * Access to the Wi-Fi radios, through wifi_control.sh. All the functions that use it block, and throw wifi::error when
 * they fail.
 */
namespace wifi {

struct error : std::runtime_error {
  using runtime_error::runtime_error;
};

struct radio {
  int id = 0;
  bool enabled = false;
  bool wps_active = false;
  std::string ssid;

  [[nodiscard]] const char *name() const { return id == 1 ? "2.4 GHz" : "5 GHz"; }
};

struct status {
  std::vector<radio> radios;
  /** Whether the radios are about to be enabled again, see disable() */
  bool restore_pending = false;
};

/** Parse the output of `wifi_control.sh status`, skipping the radios that the router doesn't have */
status parse_status(const std::string &output);

status read_status();

/** Enable a radio. This also cancels the restore of the other one. */
void enable(int radio);

/**
 * Disable a radio. Both are enabled again after 2 minutes, even if the menu is no longer running, unless keep_off() or
 * enable() are called. Nothing is disabled if that can't be arranged.
 */
void disable(int radio);

/** Leave the radios as they are, instead of enabling them again */
void keep_off();

void set_wps(int radio, bool active);

} // namespace wifi
