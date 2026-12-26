"""The end-to-end tests: whole flows, with the real binaries. The details are covered by the unit tests."""

import random

from emulator import DEVICE_APPS, OTHER_APPS, TIMEOUT, Failure, check

tests = {}


def test(function):
    tests[f"e2e/{function.__name__}"] = function
    return function


@test
def issue13_apps_follow_the_device_file_order(start):
    # The bindings don't have a user interface
    with start(files={"5-notes.txt": "", "6-broken.so": "not a library"}) as emulator:
        emulator.run("hold-menu")
        entries = emulator.walk()
        check(
            entries == ["Back", "Hello World", "Matrix", "SMS", "SIM toolkit", "eSIM profiles", "Wi-Fi", "USB", "Power"],
            f"wrong order: {entries}",
        )


@test
def issue13_scripts_are_sorted_along_with_the_apps(start):
    files = {"0-first.lua": "", "15-middle.sh": "#!/bin/sh\n", "999-last.sh": "#!/bin/sh\n"}
    with start(files=files) as emulator:
        emulator.run("hold-menu")
        entries = emulator.walk()
        check(
            entries
            == ["Back", "First", "Hello World", "Matrix", "SMS", "SIM toolkit", "eSIM profiles", "Middle", "Wi-Fi", "USB"]
            + ["Power", "Last"],
            f"wrong order: {entries}",
        )


@test
def main_menu_opens_and_closes(start):
    with start() as emulator:
        original = emulator.screenshot()
        emulator.run("hold-menu")
        emulator.wait(lambda: emulator.screenshot() != original, "the custom menu to be drawn")
        emulator.select("Back")
        # The keys go to the original UI now
        text = emulator.text
        emulator.run("menu", "power")
        check(emulator.text == text, "the custom menu is still getting the keys")
        emulator.run("hold-menu")
        emulator.expect("Main menu")


@test
def issue11_apps_can_be_reopened(start):
    with start() as emulator:
        emulator.run("hold-menu")
        for _ in range(2):
            emulator.select("Hello World")
            emulator.expect("Menu screen demo")
            emulator.select("Back")
            emulator.expect("Main menu")


def check_entries(emulator, *expected):
    entries = emulator.walk()
    check(entries == list(expected), f"expected {list(expected)}, got {entries}")


@test
def folders_are_submenus(start):
    apps = {"power": "10-power.so", "hello_world": "20-my_demos/1-hello_world.so", "matrix": "20-my_demos/2-matrix.so"}
    with start(apps=apps) as emulator:
        emulator.run("hold-menu")
        check_entries(emulator, "Back", "Power", "My demos")
        emulator.select("My demos")
        check(emulator.text.startswith("My demos"), f"wrong title: {emulator.text!r}")
        check_entries(emulator, "Back", "Hello World", "Matrix")

        # The apps return to the folder, that remembers the last one
        emulator.select("Hello World")
        emulator.expect("Menu screen demo")
        emulator.select("Back")
        check(emulator.text.startswith("My demos"), f"it returned to {emulator.text!r}")
        check(emulator.selected == "Hello World", f"the active entry is {emulator.selected}")
        emulator.select("Matrix")
        emulator.run("menu")
        check(emulator.selected == "Matrix", f"the active entry is {emulator.selected}")

        # So does the main menu, but the folder starts over
        emulator.select("Back")
        emulator.expect("Main menu")
        check(emulator.selected == "My demos", f"the active entry is {emulator.selected}")
        emulator.select("My demos")
        check(emulator.selected == "Back", f"the active entry is {emulator.selected}")

        # The apps outside of any folder still return to the main menu, that is also where the menu opens
        emulator.select("Back")
        emulator.select("Power")
        emulator.select("Back")
        emulator.expect("Main menu")
        emulator.select("My demos")
        emulator.run("hold-menu", "hold-menu")
        emulator.expect("Main menu")


@test
def folders_are_sorted_merged_and_hidden(start):
    script = "#!/bin/sh\necho text:It works\n"
    apps = {
        "shell_binding": "30-bindings/0-shell_binding.so",  # nothing to show, but the scripts need it
        "matrix": "20-matrix.so",
    }
    files = {
        "10-tools/2-second.sh": script,
        f"{OTHER_APPS}/10-tools/1-first.sh": script,  # the same folder, in another directory
        "10-tools/nested/3-third.sh": script,  # too deep
        "15-between.sh": script,
        "40-junk/notes.txt": "",
        "50-late/1-late.sh": script,
    }
    with start(apps=apps, files=files) as emulator:
        emulator.run("hold-menu")
        check_entries(emulator, "Back", "Tools", "Between", "Matrix", "Late")
        emulator.select("Tools")
        check_entries(emulator, "Back", "First", "Second")
        emulator.select("First")
        emulator.expect("It works")
        emulator.select("Back")
        check(emulator.selected == "First", f"the active entry is {emulator.selected}")


@test
def folders_show_the_errors_of_their_apps(start):
    apps = {"shell_binding": "0-shell_binding.so"}
    with start(apps=apps, files={"10-tools/1-broken.sh": "#!/bin/sh\nexit 3\n"}) as emulator:
        emulator.open_app("Tools")
        emulator.select("Broken")
        emulator.expect("Script failed with code 3")
        emulator.select("Back")
        check(emulator.text.startswith("Tools"), f"it returned to {emulator.text!r}")


@test
def issue12_colors_on_the_small_display(start):
    script = """
        ui.canvas { draw = function()
          gfx.clear(0)
          gfx.rect(0, 0, 32, 64, 0xFFFFFF)
          gfx.rect(32, 0, 32, 64, 0xFF2800)
          gfx.rect(64, 0, 32, 64, 0x0028FF)
          gfx.text(0, 0, "drawn")
        end }
    """
    with start(files={"1-colors.lua": script}, short=True) as emulator:
        emulator.open_app("Colors")
        emulator.expect("drawn")
        row = emulator.screenshot()[80]  # the display is in the middle of the window

        def lit(left):
            return sum(pixel == (255, 255, 255) for pixel in row[left : left + 32])

        found = [lit(left) for left in range(0, 128, 32)]
        check(found == [32, 16, 0, 0], f"white, red, blue and black have {found} lit pixels out of 32")


@test
def matrix_leaves_the_menu_alone(start):
    with start(modem="ok") as emulator:
        emulator.open_app("Matrix")
        emulator.run("sleep 300", "menu")
        emulator.expect("Main menu")
        emulator.run("sleep 300")
        check(emulator.text.startswith("Main menu"), "it's still drawing")
        check(not emulator.modem_commands, "it used the AT port")


@test
def scripts_run(start):
    files = {
        "1-shell.sh": '#!/bin/sh\necho "text:Hello ${1:-shell}"\necho "item:Again:again"\n',
        "2-lua.lua": 'ui.menu("Lua", { { "Fail", function() error("on purpose") end } })',
    }
    with start(files=files) as emulator:
        emulator.open_app("Shell")
        emulator.expect("Hello shell")
        emulator.select("Again")
        emulator.expect("Hello again")
        emulator.select("Back")
        emulator.select("Lua")
        emulator.select("Fail")
        emulator.expect("Error")
        check("on purpose" in emulator.read_all(), "the message is missing")
        emulator.select("Back")
        emulator.expect("Main menu")


@test
def issue10_endless_script_does_not_freeze(start):
    with start(files={"1-flood.sh": "#!/bin/sh\nexec yes item:Again:again\n"}) as emulator:
        emulator.open_app("Flood")
        emulator.expect("Script timed out")
        emulator.select("Back")
        emulator.expect("Main menu")


def navigate_sim_toolkit(emulator):
    emulator.open_app("SIM toolkit")
    emulator.expect("Profiles")
    emulator.select("Profiles")
    emulator.expect("Bootstrap")
    emulator.select("<#> Bootstrap")
    emulator.expect("ICCID")
    # The card's back entries climb out of its submenus; Back leaves the app only at the main menu
    emulator.select("Back")
    emulator.expect("Profiles")
    emulator.select("Back")
    emulator.expect("ESTKme")
    emulator.select("Back")
    emulator.expect("Main menu")


@test
def sim_toolkit(start):
    with start(modem="stk") as emulator:
        navigate_sim_toolkit(emulator)


@test
def issue1_sim_toolkit_with_type7_main_menu(start):
    with start(modem="stk-type7") as emulator:
        navigate_sim_toolkit(emulator)


@test
def esim_manager(start):
    with start(modem="esim") as emulator:
        emulator.open_app("eSIM profiles")
        emulator.expect("Iliad (on)")
        emulator.select("eSIM info")
        emulator.expect("EID")
        emulator.select("Back")
        emulator.select("Bootstrap")
        emulator.expect("The network will drop")
        emulator.select("Enable profile")
        emulator.expect("Bootstrap (on)")


@test
def issue4_esim_manager_reopens_the_channel(start):
    with start(modem="esim-6b00-once") as emulator:
        emulator.open_app("eSIM profiles")
        emulator.expect("Iliad (on)")


@test
def sms(start):
    with start() as emulator:
        emulator.open_app("SMS")
        emulator.expect("Unread: 2")
        emulator.select("Bank Your code is 1234")
        emulator.expect("2025-12-24")
        emulator.select("Back")
        emulator.wait(lambda: emulator.selected == "Bank Your code is 1234", "the message to be active")
        check("Unread: 1" in emulator.read_all(), "the message was not marked as read")

        emulator.select("Bank Your code is 1234")
        emulator.select("Delete")
        check(emulator.selected == "No", f"the default choice is {emulator.selected}")
        emulator.run("power")
        emulator.select("Delete")
        emulator.select("Yes")
        emulator.expect("Unread: 1 Operator")
        text = emulator.read_all()
        check("Your code" not in text, "the message was not deleted")

        emulator.select("Older messages")
        emulator.expect("SMS, page 2")
        calls = (emulator.work / "cwd/sms_calls").read_text().splitlines()
        changes = [call for call in calls if not call.startswith(("sms-count", "sms-list"))]
        check(changes == ["set-read 40034", "delete-sms 40034"], f"wrong requests: {changes}")


@test
def power_dry_run(start):
    with start(modem="ok") as emulator:
        emulator.open_app("Power")
        for action, outcome in (("Reboot device", "AT^RESET"), ("Power off", "AT+CFUN=8")):
            emulator.select(action)
            check(emulator.selected == "No", f"the default choice is {emulator.selected}")
            emulator.select("Yes")
            emulator.expect(f"Would run: at {outcome}")
            emulator.select("Back")
        check(not emulator.modem_commands, "it used the AT port")


@test
def power_restarts_the_menu(start):
    # The other actions must never be tried here with BALONG_DEVICE set
    emulator = start(env={"BALONG_DEVICE": 1})
    try:
        emulator.open_app("Power")
        emulator.select("Restart menu")
        check(emulator.selected == "No", f"the default choice is {emulator.selected}")
        emulator.run("menu")
        emulator.send("power")
        check(emulator.process.wait(TIMEOUT) == 0, "init only expects a clean exit")
    finally:
        emulator.process.kill()
        emulator.__exit__(Failure, None, None)


# ------------------------------------------------------------
# Random keys
# ------------------------------------------------------------

FUZZ_KEYS = 2000

FUZZ_SHELL = """#!/bin/sh
echo "title:Fuzz"
echo "text:Got ${1:-nothing}"
echo "item:<First>:one"
echo "item:Second:two"
echo "pagebreak:"
[ "$1" != two ] || exit 3
"""

FUZZ_LUA = """
    local function open(depth)
      ui.menu("Level " .. depth, {
        "Label", "-", ("Long text "):rep(30),
        { "Deeper", function() open(depth + 1) end },
        { "Check", function() end, checked = true },
        { "Disabled", function() end, enabled = false },
        { "Loading", function() ui.loading("Wait") ui.timer(50, function() ui.back() end) end },
        { "Command", function() ui.exec("echo a; echo b", function() ui.refresh() end, function() ui.back() end) end },
        { "Endless", function() ui.exec("exec yes", function() end) end },
        { "Error", function() error("on purpose") end },
        { "Canvas", function()
          local n = 0
          ui.canvas { fps = 30, awake = true, draw = function()
            n = n + 1
            gfx.clear(0) gfx.text(-5, n, "n=" .. n) gfx.rect(-5, -5, 300, 300, 0xFF00, 2)
            gfx.image(120, 120, 16, 16, ("\\255\\0\\0\\128"):rep(256))
          end }
        end },
        { "Exit", function() ui.exit() end },
      })
    end
    open(1)
"""


USB_FILES = {"../cwd/usb/functions": "pcui,4g_diag,ncm,a_shell,mass\n", "../cwd/usb/enable": "1\n"}


def fuzz(start, app, title, seed, short, files, modem):
    # Pause every now and then, to let the timers run
    commands = random.Random(seed).choices(
        ["menu", "power", "hold-menu", "hold-power", "sleep 2", "sleep 60"], [58, 34, 1, 1, 5, 1], k=FUZZ_KEYS
    )
    with start(apps={app: DEVICE_APPS[app]}, files=files, short=short, modem=modem) as emulator:
        emulator.open_app(title)
        emulator.run(*commands, timeout=120)
        # Whatever the state is, the menu can be opened again. The first attempt may close it instead.
        for _ in range(2):
            emulator.run("hold-menu")
            emulator.text = ""
            emulator.run("sleep 200")
            if emulator.text:  # it's drawn again shortly after opening
                break
        # The small display doesn't show the title
        check(emulator.text.startswith("Back" if short else ("Main menu", "Error")), f"it shows {emulator.text!r}")


def add_fuzz_tests():
    for app, title, files, modem in (
        ("hello_world", "Hello World", {}, None),
        ("matrix", "Matrix", {}, None),
        ("shell_binding", "Fuzz", {"1-fuzz.sh": FUZZ_SHELL}, None),
        ("lua_binding", "Fuzz", {"1-fuzz.lua": FUZZ_LUA}, None),
        ("sim_toolkit", "SIM toolkit", {}, "stk-pushed-text"),
        ("esim_manager", "eSIM profiles", {}, "esim"),
        ("power", "Power", {}, "ok"),
        ("sms", "SMS", {}, None),
        ("wifi", "Wi-Fi", {}, None),
        ("usb_gadget", "USB", USB_FILES, None),
    ):
        for seed, short in ((1, False), (2, True)):

            def run(start, args=(app, title, seed, short, files, modem)):
                fuzz(start, *args)

            tests[f"fuzz/{app}{'_small_display' if short else ''}"] = run


add_fuzz_tests()
