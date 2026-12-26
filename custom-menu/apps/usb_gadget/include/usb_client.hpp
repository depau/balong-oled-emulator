#pragma once

#include <array>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

/**
 * Access to the functions of the USB port, through the android_usb driver. The changes are lost on reboot.
 */
namespace usb {

struct error : std::runtime_error {
  using runtime_error::runtime_error;
};

struct function_info {
  std::string_view name;
  const char *description;
};

/** The functions that are enabled by default, in the same order */
constexpr std::array<function_info, 5> DEFAULT_FUNCTIONS{ {
  { "pcui", "AT port" },
  { "4g_diag", "Diagnostics" },
  { "ncm", "Network" },
  { "a_shell", "Shell port" },
  { "mass", "CD-ROM" },
} };

/** The position in the default functions, or their number for the other functions */
size_t default_position(const std::string &name);

using functions_t = std::vector<std::string>;

/** Parse a comma-separated list of functions */
functions_t parse(const std::string &text);
std::string build(const functions_t &functions);

/** Add or remove a function. The default ones go back to their usual position, that determines the port numbers. */
functions_t with_function(functions_t functions, const std::string &name, bool enabled);

/** Get the enabled functions. Throws usb::error on failure. */
functions_t read_functions();

/**
 * Change the enabled functions, dropping all the USB connections. This blocks until it's done, and throws usb::error on
 * failure.
 */
void write_functions(const functions_t &functions);

} // namespace usb
