"""Runs the tests, or a scripted flow. Use tests/run.sh, which also builds everything. See README.md."""

import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
from collections import defaultdict
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import e2e
from emulator import DEVICE_APPS, Emulator, Failure, clean_env, sanitizer_error


def run_unit_test(build, name, log_path):
    (build / "tmp").mkdir(exist_ok=True)
    work = tempfile.mkdtemp(dir=build / "tmp")
    try:
        with log_path.open("w") as log:
            result = subprocess.run(
                [build / "unit_tests", name],
                cwd=work,
                env=clean_env(build),
                stdin=subprocess.DEVNULL,
                stdout=subprocess.PIPE,
                stderr=log,
                text=True,
                errors="replace",
                timeout=120,
            )
    except subprocess.TimeoutExpired:
        return f"it never ends ({log_path})"
    finally:
        shutil.rmtree(work, ignore_errors=True)
    if error := sanitizer_error(log_path):
        return error
    if result.returncode:
        return result.stdout.strip() or f"ended with code {result.returncode} ({log_path})"
    return None


def run_e2e_test(build, name, log_path):
    try:
        e2e.tests[name](lambda **kwargs: Emulator(build, log_path, **kwargs))
    except Failure as e:
        return str(e)
    except Exception as e:  # a broken test must not stop the others
        return f"{type(e).__name__}: {e}"
    return None


def run_tests(build, args):
    unit = subprocess.check_output([build / "unit_tests", "--list"], env=clean_env(build), text=True).split()
    selected = [name for name in (*unit, *e2e.tests) if not args.filters or any(f in name for f in args.filters)]
    if args.list:
        print("\n".join(selected))
        return 0
    if not selected:
        print("No matching tests")
        return 2
    logs = build / "logs"
    logs.mkdir(exist_ok=True)

    def run(name):
        function = run_e2e_test if name in e2e.tests else run_unit_test
        return function(build, name, logs / f"{name.replace('/', '.')}.log")

    failed = 0
    issues = defaultdict(list)
    with ThreadPoolExecutor(args.jobs) as pool:
        for name, error in zip(selected, pool.map(run, selected)):
            print(f"{'FAIL' if error else 'PASS'}  {name}", flush=True)
            if error:
                failed += 1
                print("      " + error.replace("\n", "\n      "))
            if match := re.search(r"/issue(\d+)_", name):
                issues[int(match[1])].append(not error)

    if issues:
        print("\nRegressions: " + ", ".join(f"{i} {'ok' if all(r) else 'FAIL'}" for i, r in sorted(issues.items())))
    print(f"{len(selected) - failed} passed, {failed} failed")
    return int(failed > 0)


def run_flow(build, args):
    out = (args.out or build / "flow").resolve()
    out.mkdir(parents=True, exist_ok=True)
    apps = {app: DEVICE_APPS[app] for app in args.app} if args.app else DEVICE_APPS
    files = {path.name: path.read_text() for path in args.script}
    env = dict(assignment.split("=", 1) for assignment in args.env)
    keys = {"L": "hold-menu", "M": "menu", "P": "power", "H": "hold-power"}
    seen_commands = 0
    try:
        with Emulator(build, out / "flow.log", apps, files, args.short, args.modem, env) as emulator:
            for step in args.steps:
                if step in keys:
                    emulator.run(keys[step])
                elif re.fullmatch(r"w\d+", step):
                    emulator.run(f"sleep {step[1:]}", timeout=int(step[1:]) / 1000 + 20)
                elif step.startswith("="):
                    emulator.select(step[1:])
                elif step.startswith("?"):
                    emulator.expect(step[1:])
                elif step.startswith("@"):
                    emulator.screenshot(out / f"{step[1:]}.ppm")
                else:
                    raise Failure(f"unknown step {step!r}")
                for command, answer in emulator.modem_commands[seen_commands:]:
                    print(f"{'':12}  {command} -> {answer or 'no answer'}")
                seen_commands = len(emulator.modem_commands)
                print(f"{step:12}  [{emulator.selected}] {emulator.text}", flush=True)
    except Failure as e:
        print(f"FAIL: {e}")
        return 1
    print(f"Everything is in {out}")
    return 0


def main():
    parser = argparse.ArgumentParser(prog="tests/run.sh")
    parser.add_argument("--build", required=True, type=Path, help=argparse.SUPPRESS)
    if "flow" in sys.argv[1:4]:
        parser.add_argument("flow")
        parser.add_argument("--modem", help="the fake modem to use, see make_modem() in shim.cpp")
        parser.add_argument("--short", action="store_true", help="use the 128x64 display")
        parser.add_argument("--app", action="append", choices=DEVICE_APPS, help="only load this app (repeatable)")
        parser.add_argument("--script", action="append", default=[], type=Path, help="load a script, too (repeatable)")
        parser.add_argument("--env", action="append", default=[], metavar="NAME=VALUE")
        parser.add_argument("--out", type=Path, help="directory for the screenshots and the log (default: BUILD_DIR/flow)")
        parser.add_argument(
            "steps",
            nargs="+",
            help="L: hold Menu, M: Menu, P: Power, H: hold Power, w500: wait 500 ms, =TEXT: select an entry, "
            "?TEXT: wait for some text, @NAME: save a screenshot",
        )
        args = parser.parse_args()
        return run_flow(args.build.resolve(), args)

    parser.add_argument("filters", nargs="*", help="only run the tests that contain any of these, i.e. power/")
    parser.add_argument("--list", action="store_true", help="only list the tests")
    parser.add_argument("-j", "--jobs", type=int, default=max(1, (os.cpu_count() or 1) // 2))
    args = parser.parse_args()
    return run_tests(args.build.resolve(), args)


if __name__ == "__main__":
    sys.exit(main())
