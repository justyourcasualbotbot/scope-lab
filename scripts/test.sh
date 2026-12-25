#!/usr/bin/env bash
# Bring a CMake preset up to date with an incremental build, then run CTest.
# Offline presets run inside cpp23-web; pico-release runs host-native.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

PRESET="${1:-debug}"
if [ "$#" -gt 0 ]; then
  shift
fi

case "$PRESET" in
  debug|minimal|dev-asan|dev-tsan|clang-tidy|bench-release)
    # shellcheck source=scripts/_in_workspace.sh
    source "$SCRIPT_DIR/_in_workspace.sh"
    ensure_in_workspace "$0" "$PRESET" "$@"
    ;;
  pico-release)
    if [ "${WS_WORKSPACE:-}" = "cpp23-web" ]; then
      echo "error: preset 'pico-release' is host-native and cannot run inside cpp23-web" >&2
      exit 1
    fi
    ;;
  *)
    echo "error: unknown preset '$PRESET'" >&2
    echo "usage: scripts/test.sh [debug|minimal|dev-asan|dev-tsan|clang-tidy|bench-release|pico-release] [ctest-args...]" >&2
    exit 2
    ;;
esac

cd "$PROJECT_ROOT"

# Always build, so tests never run against stale binaries.
"$SCRIPT_DIR/build.sh" "$PRESET"

case "$PRESET" in
  dev-asan)
    export ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=1:halt_on_error=1:abort_on_error=1}"
    export UBSAN_OPTIONS="${UBSAN_OPTIONS:-print_stacktrace=1:halt_on_error=1}"
    ;;
  dev-tsan)
    export TSAN_OPTIONS="${TSAN_OPTIONS:-halt_on_error=1:second_deadlock_stack=1}"
    ;;
esac

ctest --preset "$PRESET" --output-on-failure "$@"
