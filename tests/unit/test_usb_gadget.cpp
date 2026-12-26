#include <filesystem>
#include <sys/stat.h>

#include "unit.hpp"
#include "usb_client.hpp"

using lines_t = std::vector<std::string>;

static constexpr const char *DEFAULT = "pcui,4g_diag,ncm,a_shell,mass";

namespace {
/** The attributes of the driver are regular files, in the directory set by emulator.py */
struct usb_app : fake_controller {
  explicit usb_app(const std::string &functions = DEFAULT, const bool small = false) : fake_controller(small) {
    std::filesystem::create_directory("usb");
    write_file("usb/functions", functions + "\n");
    write_file("usb/enable", "1\n");
    load("usb_gadget");
  }

  void open() {
    enter();
    wait_selected("Back");
  }
};
} // namespace

TEST(usb_gadget, parse_and_build) {
  check_equal(usb::parse("pcui,ncm,mass\n"), lines_t{ "pcui", "ncm", "mass" }, "functions");
  check_equal(usb::parse("\n"), lines_t{}, "no functions");
  check_equal(usb::build(usb::parse(DEFAULT)), DEFAULT, "text");
}

TEST(usb_gadget, functions_keep_their_order) {
  const auto functions = usb::parse(DEFAULT);
  for (const std::string &name : functions) {
    const auto without = usb::with_function(functions, name, false);
    check_equal(without.size(), functions.size() - 1, "functions without " + name);
    check_equal(usb::with_function(without, name, true), functions, "functions after restoring " + name);
  }
  check_equal(usb::with_function({ "pcui", "gps" }, "mass", true),
              lines_t{ "pcui", "mass", "gps" },
              "with another one");
  check_equal(usb::with_function(functions, "ncm", true), functions, "functions after enabling twice");
}

TEST(usb_gadget, changes_need_a_confirmation) {
  usb_app app;
  app.open();
  check_equal(app.walk(), lines_t{ "Back", "AT port", "Diagnostics", "Network", "Shell port", "CD-ROM" }, "entries");
  for (const auto &[entry, warning] : { std::pair("Network", "networking will stop"),
                                        std::pair("AT port", "AT port will disappear"),
                                        std::pair("CD-ROM", "will disconnect") }) {
    app.select(entry);
    check_equal(app.screen.selected, "No", "default choice");
    const std::string text = app.screen.text;
    check(text.find(warning) != std::string::npos, "wrong warning: " + text);
    app.select("No");
    check_equal(app.screen.selected, "Back", "active entry after refusing");
  }
  check_equal(read_file("usb/functions"), std::string(DEFAULT) + "\n", "functions without confirming");

  app.select("CD-ROM");
  app.select("Yes");
  app.wait_selected("Back");
  check_equal(read_file("usb/functions"), "pcui,4g_diag,ncm,a_shell\n", "functions");
  check_equal(read_file("usb/enable"), "1\n", "state of the port");
  app.select("CD-ROM");
  app.select("Yes");
  app.wait_selected("Back");
  check_equal(read_file("usb/functions"), std::string(DEFAULT) + "\n", "functions after enabling it again");
}

TEST(usb_gadget, unlocks_the_driver) {
  usb_app app;
  write_file("usb/functions_store_enable", "0\n");
  usb::write_functions({ "ncm" });
  check_equal(read_file("usb/functions_store_enable"), "1\n", "attribute");
}

TEST(usb_gadget, the_last_function_stays) {
  usb_app app("gps", true);
  app.open();
  app.select("gps");
  check_equal(app.screen.selected, "gps", "active entry");
  try {
    usb::write_functions({});
  } catch (const usb::error &) {
    check_equal(read_file("usb/functions"), "gps\n", "functions");
    return;
  }
  check(false, "an empty list is accepted");
}

TEST(usb_gadget, a_refused_change_does_not_leave_the_port_off) {
  usb_app app;
  app.open();
  // Can be read, but not written
  std::filesystem::remove("usb/functions");
  std::filesystem::create_symlink("/proc/version", "usb/functions");
  app.select("CD-ROM");
  app.select("Yes");
  app.wait_text("Cannot write");
  check_equal(read_file("usb/enable"), "1\n", "state of the port");
}

TEST(usb_gadget, missing_driver) {
  usb_app app;
  std::filesystem::remove_all("usb");
  app.open();
  app.wait_text("Cannot read");
  app.select("Back");
  check(!app.active, "the app did not close");
}
