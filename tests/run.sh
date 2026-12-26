#!/bin/bash
# Build everything with sanitizers and run the tests: tests/run.sh [--no-build] [--list] [-j N] [filter...]
# Or run a scripted flow in the emulator: tests/run.sh [--no-build] flow [options] step...
# Set BUILD_DIR to build elsewhere, and CMAKE_ARGS to pass more options to CMake.
set -euo pipefail
tests=$(cd "$(dirname "$0")" && pwd)
build=${BUILD_DIR:-$tests/build}

if [ "${1:-}" = --no-build ]; then
  shift
else
  mkdir -p "$build"
  # The build scripts run Python through uv: don't create its environment in the repository
  export UV_PROJECT=${tests%/*} UV_PROJECT_ENVIRONMENT=${UV_PROJECT_ENVIRONMENT:-$build/venv}
  # shellcheck disable=SC2086
  if ! { cmake -S "$tests" -B "$build" ${CMAKE_ARGS:-} && cmake --build "$build" -j "$(nproc)"; } > "$build/build.log" 2>&1; then
    grep -E -A5 'error|Error' "$build/build.log" || tail -n 30 "$build/build.log"
    echo "BUILD FAILED, see $build/build.log"
    exit 2
  fi
fi
export PYTHONDONTWRITEBYTECODE=1
exec python3 "$tests/run.py" --build "$build" "$@"
