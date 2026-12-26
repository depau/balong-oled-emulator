// The shell and Lua bindings
#include "unit.hpp"

#include <cstdlib>
#include <filesystem>
#include <unistd.h>

static const std::string SHELL_MENU = R"(#!/bin/sh
echo "title:Shell title"
echo "text:Got ${1:-nothing}"
echo "item:First:one"
echo "item:Second:two"
echo "pagebreak:"
echo "item:Fail:fail"
[ "$1" != fail ] || exit 3
)";

// The background process inherits the ignored signal, too: only SIGKILL stops them
static const std::string STUBBORN = "trap '' TERM; sleep 1000 & echo $$ $! > pids.tmp; mv pids.tmp pids; wait\n";

static bool has_started() {
  return access("pids", F_OK) == 0;
}

namespace {
struct shell_app : fake_controller {
  explicit shell_app(const std::string &script, const std::string &name = "10-my_script.sh") {
    check(load_script("shell_binding", name, script), "the script was refused");
    enter();
  }
};

struct lua_script : fake_controller {
  explicit lua_script(const std::string &script, const bool small = false) : fake_controller(small) {
    check(load_script("lua_binding", "10-my_script.lua", script), "the script was refused");
    enter();
  }
};
} // namespace

// ------------------------------------------------------------
// Shell
// ------------------------------------------------------------

TEST(shell, menu_navigation) {
  shell_app app(SHELL_MENU);
  check_equal(std::string(app.descriptor.name), "My script", "name");
  app.wait_text("Got nothing");
  check(app.screen.contains("Shell title"), "the title is missing");
  check_equal(app.walk(), std::vector<std::string>{ "Back", "Got nothing", "First", "Second", "Fail" }, "entries");
  app.select("Second");
  app.wait_text("Got two");
  check_equal(app.screen.selected, "Second", "active entry");
  app.select("Back");
  check(!app.active, "the app did not close");
}

TEST(shell, radio_group) {
  shell_app app(R"(#!/bin/sh
    echo "text:now ${1:-a}"
    case "${1:-a}" in
    a) echo "item:<Alpha>:a"; echo "item:Beta:b" ;;
    b) echo "item:Alpha:a"; echo "item:<Beta>:b" ;;
    esac
  )");
  app.wait_text("now a");
  check_equal(app.walk(), std::vector<std::string>{ "Back", "now a", "Alpha", "Beta" }, "entries");
  app.select("Beta");
  app.wait_text("now b");
}

TEST(shell, failures_are_reported) {
  shell_app app(SHELL_MENU);
  app.wait_text("Got nothing");
  app.select("Fail");
  app.wait_closed();
  check_equal(app.fatal_message, "Script failed with code 3", "error");
  app.enter();
  app.wait_text("Got nothing");
}

TEST(shell, malformed_output) {
  shell_app app("#!/bin/sh\nprintf 'garbage\\nitem:no separator\\nitem::\\ntext:tab\\there\\ntitle:\\377\\300\\ntext:end'");
  app.wait_text("end");
}

TEST(shell, scripts_must_be_executable) {
  fake_controller controller;
  check(!controller.load_script("shell_binding", "20-data.sh", "#!/bin/sh\n", false), "it was loaded");
}

TEST(shell, issue9_leaving_kills_the_script) {
  fakes::unprivileged = true;
  shell_app app("#!/bin/sh\n" + STUBBORN);
  app.wait(has_started, "the script to start");
  app.leave();
  check_killed("pids", 2, [&] { app.advance(10); });
}

TEST(shell, issue10_endless_output_times_out) {
  fakes::unprivileged = true;
  shell_app app("#!/bin/sh\necho $$ > pids\nexec yes item:Again:again\n");
  app.wait_closed();
  check_equal(app.fatal_message, "Script timed out", "error");
  check_killed("pids", 1, [&] { app.advance(10); });
}

TEST(shell, issue10_silent_script_times_out) {
  shell_app app("#!/bin/sh\nexec sleep 1000\n");
  app.wait_closed();
  check_equal(app.fatal_message, "Script timed out", "error");
}

// ------------------------------------------------------------
// Lua
// ------------------------------------------------------------

TEST(lua, menu_navigation) {
  lua_script app(R"(
    ui.menu("Lua title", {
      "Some text",
      { "Submenu", function() ui.menu("Inner", { "Inside" }) end },
      { "Check", function(on) ui.menu(on and "is on" or "is off", {}) end, checked = false },
      { "Disabled", function() error("selected") end, enabled = false },
      { "Leave", function() ui.exit() end },
    })
  )");
  check(app.screen.contains("Lua title"), "the title is missing");
  check_equal(app.walk(),
              std::vector<std::string>{ "Back", "Some text", "Submenu", "Check", "Disabled", "Leave" },
              "entries");
  app.select("Submenu");
  check(app.screen.contains("Inside"), "the submenu did not open");
  app.select("Back");
  check_equal(app.screen.selected, "Submenu", "active entry after going back");
  app.select("Check");
  check(app.screen.contains("is on"), "wrong state of the check box");
  app.select("Back");
  app.select("Disabled");
  app.select("Leave");
  check(!app.active, "the app did not close");
  check_equal(app.fatal_message, "", "error");
}

TEST(lua, canvas) {
  lua_script app(R"(
    local last, ticks = "none", 0
    ui.canvas {
      fps = 10,
      tick = function() ticks = ticks + 1 return true end,
      draw = function()
        gfx.clear(0xFF0000)
        gfx.text(2, 2, last .. " " .. ticks)
        gfx.image(120, 120, 16, 16, ("\255\0\0\128"):rep(256))
      end,
      key = function(key) if last == "power" then ui.exit() end last = key end,
    }
  )");
  check(app.screen.contains("none 0"), "the text is missing");
  check_equal(__builtin_bswap16(app.framebuffer[64 * 128 + 64]), 0xF800, "color of the background");
  app.press(BUTTON_MENU);
  app.wait_text("menu ");
  app.press(BUTTON_POWER);
  app.wait_text("power ");
  app.press(BUTTON_POWER);
  check(!app.active, "the app did not close");
  check_equal(app.active_timers(), 0u, "timers after closing");
}

TEST(lua, timers_and_commands) {
  lua_script app(R"(
    ui.loading("Waiting")
    ui.exec("echo one; echo two; printf three; exit 4", function(line) table.insert(lines, line) end, function(code)
      ui.timer(100, function() ui.menu("Result", { table.concat(lines, "+") .. "=" .. code }) end)
    end)
    lines = {}
  )");
  check(app.screen.contains("Waiting"), "the loading screen is missing");
  app.wait_text("one+two+three=4");
}

TEST(lua, errors_are_reported) {
  const std::vector<std::pair<std::string, std::string>> cases{
    { "syntax error here", "10-my_script.lua:1:" },
    { "while true do end", "the script is taking too long" },
    { "", "The script didn't open any screen" },
    { "ui.menu('x', { 1 })", "table expected" },
    { "gfx.clear()", "only be used while drawing" },
  };
  for (const auto &[script, message] : cases) {
    lua_script app(script);
    check(!app.active, "the app is still open after " + script);
    check(app.fatal_message.find(message) != std::string::npos,
          "wrong error for " + script + ": " + app.fatal_message);
  }
}

TEST(lua, shipped_speedtest) {
  // Stands for the tool box of the device, that runs the actual client
  std::filesystem::create_directory("bin");
  write_file("bin/busyboxx",
             "#!/bin/sh\n"
             R"(echo '{"type":"testStart","server":{"id":1,"name":"Here"}}')"
             "\n"
             R"(echo '{"type":"download","download":{"bandwidth":1000000,"progress":0.5}}')"
             "\n"
             R"(echo '{"type":"result","download":{"bandwidth":1250000},"upload":{"bandwidth":250000}}')"
             "\n");
  setenv("PATH", (std::filesystem::current_path() / "bin:").string().append(getenv("PATH")).c_str(), 1);
  lua_script app(read_file(std::string(SCRIPTS_DIR) + "/20-speedtest.lua"));
  app.select("Start and accept");
  app.wait_text("Done");
  check(app.screen.contains("10.0") && app.screen.contains("2.0"), "wrong results: " + app.screen.text);
  app.press(BUTTON_MENU);
  check(!app.active, "the app did not close");
}

TEST(lua, issue9_leaving_kills_the_command) {
  fakes::unprivileged = true;
  lua_script app("ui.menu('Runner', {})\nui.exec([[" + STUBBORN + "]])");
  app.wait(has_started, "the command to start");
  app.select("Back");
  check(!app.active, "the app did not close");
  check_killed("pids", 2, [&] { app.advance(10); });
}
