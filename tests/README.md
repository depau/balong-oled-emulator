# Tests

```sh
tests/run.sh                    # build everything with ASan and UBSan, and run all the tests
tests/run.sh sim_toolkit/       # only the tests with this in their name: a group...
tests/run.sh issue8_ power/no   # ...a regression, or a single test
tests/run.sh --list
tests/run.sh --no-build -j 4 fuzz/
```

It prints `PASS` or `FAIL` for each test, and fails if any of them does. The logs are in `tests/build/logs`.

The build needs the same tools as the emulator (CMake, SDL2, SDL2_ttf, fontconfig, uv) and the first one downloads Lua
and the Python packages. Set `BUILD_DIR` to build somewhere else, and `CMAKE_ARGS` to pass more options to CMake. No
display is needed.

`tests/` is also a CMake project on its own, so CTest works, with one test per group. It builds the whole repository with
the right options:

```sh
cmake -S tests -B tests/build && cmake --build tests/build -j && ctest --test-dir tests/build
```

## Structure

- `unit/`: most of the tests, in C++. They either use the classes directly, or load an app into `fake_controller`, that
  replaces the display controller. Its timers follow a virtual clock.
- `e2e.py`: whole flows with the real emulator and libraries, plus 2000 random keys for each app, on both displays. The
  keys only depend on fixed seeds.
- `modems.hpp`: the fake modem, an ESTKme card and an eUICC. `fakes.cpp` puts it behind `/dev/appvcom1`, by replacing
  `open()`. It also speeds up the sleeps, and can pretend that the process isn't root.
- `fake_sms_client.py`: stands for the program that accesses the messages stored by the router. The tests always use it,
  through `SMS_WEBHOOK_CLIENT`. The messages are in `sms.json`, in the working directory of the test.
- `fake_luarun.cpp`: stands for the program that gives `wifi_control.sh` access to the router's settings. The tests run the
  actual script. The settings are in the working directory of the test, and so is `usb/`, that replaces the USB driver.
- `frame.hpp`: reads the text on the screen from the drawing commands.
- `shim.cpp`: preloaded into the emulator to provide the fake modem, and to print the text on the screen.
- `emulator.py`: drives the emulator, through its `--headless` option.
- `run.py`: the runner. Every test runs in its own process and directory.

To add a unit test, write `TEST(group, name)` in one of the files in `unit/`. New groups must also be added to
`CMakeLists.txt`. Regression tests start with `issue<N>_`, see below.

## Trying a flow

`flow` runs some steps in the emulator, printing the screen and the AT commands after each one:

```sh
tests/run.sh flow --modem stk-type7 --out /somewhere L '=SIM toolkit' '?Profiles' =Profiles '?Bootstrap' @submenu
```

| Step | Meaning |
|---|---|
| `L`, `M`, `P`, `H` | Hold Menu (opens and closes the custom menu), Menu, Power, hold Power |
| `w500` | Wait 500 ms |
| `=TEXT` | Move to the menu entry with this text, and select it |
| `?TEXT` | Wait until this text is on the screen |
| `@NAME` | Save a screenshot to `NAME.ppm` |

Options: `--modem NAME`, `--short` for the 128x64 display, `--app NAME` to only load some of the apps, `--script FILE` to
load a script, `--env NAME=VALUE`, `--out DIRECTORY` (`tests/build/flow` by default). An invalid modem name prints the available ones to `flow.log`.

## Regressions

| Issue | Description |
|---|---|
| 1 | The SIM toolkit's main menu may have type 7, but it must be answered as the main menu |
| 2 | Texts pushed by the SIM toolkit must be acknowledged, or the session remains busy |
| 3 | The SIM toolkit gets stuck, without a way out |
| 4 | The eUICC answers 6B00, since the requests had the wrong P1. The app must also recover from that error |
| 5 | The information lines of the SIM toolkit were dropped |
| 6 | Labels can be active unless told otherwise, and the information lines must not |
| 7 | Every full page before a page break shifted the next ones by 4 pixels |
| 8 | The late reply to an AT command was taken as the reply to the next one |
| 9 | Leaving an app did not kill its script, that runs as root |
| 10 | A script that never stops printing froze the UI |
| 11 | An app could not be opened again after closing its last screen |
| 12 | Red and blue were swapped when converting to black and white |
| 13 | The apps are sorted by file name |
| 14 | The length in `AT+CGLA` counts the hex digits, not the bytes |

## Limitations

- The fake modem follows what was observed on one device with one card.
- The loading of the apps and folders is only covered by the end-to-end tests, since it needs the real display
  controller.
- On the device, the AT port is a TTY shared with other programs. Here every connection is separate, so a late reply can't
  reach the next program that opens the port.
- Leaks aren't checked, and neither are data races.
- The power app only runs its AT methods, and the restart of the menu. Its watchdog and power key methods, and its real
  effects, can only be tested on a device.
