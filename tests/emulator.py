"""Drives the real emulator in headless mode. See README.md."""

import os
import re
import shutil
import subprocess
import tempfile
import threading
from pathlib import Path

TIMEOUT = 20  # seconds, for a loaded machine: everything normally takes a fraction of that
SANITIZER_ERRORS = re.compile(
    r"ERROR: \w+Sanitizer|runtime error:|Assertion .* failed|clay error|terminate called|Exception in timer"
)
# File names used on the device
DEVICE_APPS = {
    "hello_world": "0-hello_world.so",
    "lua_binding": "0-lua_binding.so",
    "shell_binding": "0-shell_binding.so",
    "matrix": "1-matrix.so",
    "sms": "1-sms.so",
    "sim_toolkit": "10-sim_toolkit.so",
    "esim_manager": "11-esim_manager.so",
    "wifi": "20-wifi.so",
    "usb_gadget": "30-usb_gadget.so",
    "power": "990-power.so",
}

# The ./apps directory, that is always searched after CUSTOM_MENU_APP_PATH
OTHER_APPS = "../cwd/apps"


class Failure(AssertionError):
    pass


def check(condition, message):
    if not condition:
        raise Failure(message)


def clean_env(build, **extra):
    """The environment of the tests, without anything that changes the behavior of the apps."""
    env = {k: v for k, v in os.environ.items() if not k.startswith(("BALONG_", "POWER_", "TEST_", "AT_", "WIFI_", "USB_"))}
    # Leaks aren't checked: the processes end while the apps, and the threads that wait for the modem, are still running
    env["ASAN_OPTIONS"] = "detect_leaks=0:verify_asan_link_order=0:hard_rss_limit_mb=2048"
    env["UBSAN_OPTIONS"] = "print_stacktrace=1"
    env["SMS_WEBHOOK_CLIENT"] = str(Path(__file__).resolve().parent / "fake_sms_client.py")
    # These are relative to the working directory of the test
    env["USB_GADGET_DIR"] = "usb"
    env["WIFI_STATE_DIR"] = "."
    env["WIFI_RESTORE_DELAY"] = "30"  # longer than any test that doesn't wait for it
    env["WIFI_LUARUN"] = str(build / "fake_luarun")
    env["WIFI_CONTROL"] = str(Path(__file__).resolve().parents[1] / "custom-menu/apps/wifi/wifi_control.sh")
    return env | {k: str(v) for k, v in extra.items()}


def sanitizer_error(log_path):
    for line in log_path.read_text(errors="replace").splitlines():
        if SANITIZER_ERRORS.search(line):
            return f"{line.strip()} ({log_path})"
    return None


class Emulator:
    def __init__(self, build, log_path, apps=DEVICE_APPS, files=None, short=False, modem=None, env=None):
        """
        :param apps: the apps to load, with their file names. They may be in a folder, i.e. "10-folder/app.so"
        :param files: other files to create, relative to the apps directory. OTHER_APPS is also searched for apps
        :param modem: see make_modem() in shim.cpp
        """
        self.product = build / "product"
        self.log_path = log_path
        self.text = self.selected = ""
        self.done = 0  # completed commands
        self.sent = 0
        self.modem_commands = []  # with the last line of each answer
        self.changed = threading.Condition()

        (build / "tmp").mkdir(exist_ok=True)
        self.work = Path(tempfile.mkdtemp(dir=build / "tmp"))
        apps_dir = self.work / "apps"
        apps_dir.mkdir()
        cwd = self.work / "cwd"
        cwd.mkdir()

        def new_file(name):
            path = apps_dir / name
            path.parent.mkdir(parents=True, exist_ok=True)
            return path

        for app, file_name in apps.items():
            (library,) = (self.product / "custom-menu/apps").glob(f"*-{app}.so")
            new_file(file_name).symlink_to(library)
        for file_name, content in (files or {}).items():
            path = new_file(file_name)
            path.write_text(content)
            path.chmod(0o755)

        sanitizers = [
            subprocess.check_output(["gcc", f"-print-file-name={name}"], text=True).strip()
            for name in ("libasan.so", "libubsan.so")
        ]
        hijack = self.product / "custom-menu/libbalong_custom_menu.so"
        env = clean_env(
            build,
            LD_PRELOAD=" ".join(map(str, [*sanitizers, build / "libtest_shim.so", hijack])),
            CUSTOM_MENU_APP_PATH=apps_dir,
            **({"TEST_MODEM": modem} if modem else {}),
            **(env or {}),
        )
        self.process = subprocess.Popen(
            [self.product / "emulator/balong_oled_emulator", "--headless", *(["--short"] if short else [])],
            cwd=cwd,
            env=env,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
        )
        self.reader = threading.Thread(target=self.read_output)
        self.reader.start()

    def read_output(self):
        with self.log_path.open("wb") as log:
            for line in self.process.stdout:
                log.write(line)
                line = line.decode(errors="replace").rstrip("\n")
                # Another thread may have printed something at the beginning of the line
                with self.changed:
                    if match := re.search(r"\[screen\] ([^\t]*)\t(.*)$", line):
                        self.selected, self.text = match.groups()
                    elif line.endswith("[headless] ok"):
                        self.done += 1
                    elif match := re.search(r"\[modem\] ([^\t]*)\t(.*)$", line):
                        self.modem_commands.append(match.groups())
                    self.changed.notify_all()
        with self.changed:
            self.changed.notify_all()

    def __enter__(self):
        return self

    def __exit__(self, exc_type, exc, _):
        try:
            if exc_type is None:
                self.quit()
        finally:
            self.process.kill()
            self.process.wait()
            self.reader.join()
            self.process.stdout.close()
            shutil.rmtree(self.work, ignore_errors=True)
        # This is the most interesting reason of a failure
        if error := sanitizer_error(self.log_path):
            raise Failure(error) from exc

    def quit(self):
        self.send("quit")
        try:
            code = self.process.wait(TIMEOUT)
        except subprocess.TimeoutExpired:
            raise Failure("the emulator did not quit") from None
        check(code == 0, f"the emulator ended with code {code}")

    def send(self, *commands):
        """Send some commands, without waiting for them."""
        try:
            self.process.stdin.write("".join(f"{command}\n" for command in commands).encode())
            self.process.stdin.flush()
        except BrokenPipeError:
            raise Failure(f"the emulator ended with code {self.process.wait()}") from None
        self.sent += len(commands)

    def wait(self, predicate, what, timeout=TIMEOUT):
        with self.changed:
            if not self.changed.wait_for(lambda: predicate() or self.process.poll() is not None, timeout):
                raise Failure(f"expected {what}, but the screen shows {self.text!r}")
            check(predicate(), f"expected {what}, but the emulator ended with code {self.process.poll()}")

    def run(self, *commands, timeout=TIMEOUT):
        """Run some commands. When it returns, the screen is up to date with the pressed keys."""
        self.send(*commands)
        self.wait(lambda: self.done >= self.sent, f"{commands[-1]} to complete", timeout)

    def expect(self, text):
        self.wait(lambda: text in self.text, repr(text))

    def select(self, entry):
        """Move to a menu entry and press Power."""
        for _ in range(100):
            if self.selected == entry:
                return self.run("power")
            self.run("menu")
        raise Failure(f"no entry {entry!r}, the screen shows {self.text!r}")

    def walk(self):
        """Go through the whole menu, returning all the entries."""
        entries = [self.selected]
        for _ in range(100):
            self.run("menu")
            if self.selected == entries[0]:
                return entries
            if self.selected != entries[-1]:
                entries.append(self.selected)
        raise Failure(f"the menu never starts over: {entries}")

    def read_all(self):
        """Go through the whole menu, returning all the text that was visible at some point."""
        text, first = self.text, self.selected
        for _ in range(100):
            self.run("menu")
            text += " " + self.text
            if self.selected == first:
                break
        return text

    def open_app(self, title):
        self.run("hold-menu")
        self.select(title)

    def screenshot(self, path=None):
        """Take a screenshot, returning its rows of RGB pixels. It's also saved to the path, as a PPM image."""
        path = Path(path).resolve() if path else self.work / "screenshot.ppm"
        self.run(f"screenshot {path}")
        header, pixels = path.read_bytes().split(b"\n", 1)
        width = int(header.split()[1])
        return [
            [tuple(pixels[i : i + 3]) for i in range(row, row + width * 3, 3)]
            for row in range(0, len(pixels), width * 3)
        ]
