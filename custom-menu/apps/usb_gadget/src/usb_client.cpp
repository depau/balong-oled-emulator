#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <unistd.h>

#include "usb_client.hpp"

namespace fs = std::filesystem;

namespace {

constexpr int APPLY_TIMEOUT_MS = 5000;

fs::path attribute(const char *name) {
  const char *directory = getenv("USB_GADGET_DIR"); // for the tests
  return fs::path(directory != nullptr ? directory : "/sys/class/android_usb/android0") / name;
}

void write_attribute(const char *name, const std::string &value) {
  std::ofstream file(attribute(name));
  file << value << std::endl;
  if (!file)
    throw usb::error(std::string("Cannot write the USB setting: ") + name);
}

} // namespace

size_t usb::default_position(const std::string &name) {
  const auto it = std::find_if(DEFAULT_FUNCTIONS.begin(), DEFAULT_FUNCTIONS.end(), [&](const function_info &info) {
    return info.name == name;
  });
  return static_cast<size_t>(it - DEFAULT_FUNCTIONS.begin());
}

usb::functions_t usb::parse(const std::string &text) {
  functions_t functions;
  std::istringstream stream(text.substr(0, text.find('\n')));
  for (std::string name; std::getline(stream, name, ',');) {
    if (!name.empty())
      functions.push_back(name);
  }
  return functions;
}

std::string usb::build(const functions_t &functions) {
  std::string text;
  for (const std::string &name : functions)
    text += (text.empty() ? "" : ",") + name;
  return text;
}

usb::functions_t usb::with_function(functions_t functions, const std::string &name, const bool enabled) {
  std::erase(functions, name);
  if (enabled) {
    const auto next = std::find_if(functions.begin(), functions.end(), [&](const std::string &other) {
      return default_position(other) > default_position(name);
    });
    functions.insert(next, name);
  }
  return functions;
}

usb::functions_t usb::read_functions() {
  const fs::path file = attribute("functions");
  if (!fs::exists(file))
    throw error("Cannot read the USB functions");
  // While the USB port re-enumerates the attribute may answer nothing at all, or a partial composition, so
  // give it the time to settle instead of failing or reporting a wrong state
  for (int waited = 0;; waited += 100) {
    std::ifstream file(attribute("functions"));
    std::string text;
    if (std::getline(file, text) && !text.empty()) {
      const functions_t functions = parse(text);
      if (!functions.empty() || waited >= APPLY_TIMEOUT_MS)
        return functions;
    }
    if (waited >= APPLY_TIMEOUT_MS)
      throw error("Cannot read the USB functions");
    usleep(100000);
  }
}

void usb::write_functions(const functions_t &functions) {
  if (functions.empty())
    throw error("At least one USB function is needed");

  // The driver of this router ignores the changes without this
  if (fs::exists(attribute("functions_store_enable")))
    write_attribute("functions_store_enable", "1");
  write_attribute("enable", "0");
  try {
    write_attribute("functions", build(functions));
  } catch (const error &) {
    write_attribute("enable", "1"); // don't leave the USB port off
    throw;
  }
  write_attribute("enable", "1");

  // The driver may apply the change later. If it never does, the router or its firmware configuration rejected
  // one of the functions: it keeps the previous composition without any diagnostic.
  for (int waited = 0; read_functions() != functions; waited += 100) {
    if (waited >= APPLY_TIMEOUT_MS)
      throw error("The router did not apply the change. "
                  "Some functions are not allowed in the current configuration");
    usleep(100000);
  }
}
