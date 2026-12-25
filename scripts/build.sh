#!/usr/bin/env bash
# Configure and build a CMake preset into build/<preset>/.
# Offline presets run inside cpp23-web; pico-release runs host-native.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

PRESET="${1:-debug}"
if [ "$#" -gt 0 ]; then
  shift
fi

case "$PRESET" in
  debug|minimal|dev-asan|dev-tsan|clang-tidy|bench-release|release)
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
    echo "usage: scripts/build.sh [debug|minimal|dev-asan|dev-tsan|clang-tidy|bench-release|release|pico-release]" >&2
    exit 2
    ;;
esac

cd "$PROJECT_ROOT"
cmake --preset "$PRESET"
cmake --build --preset "$PRESET" "$@"
