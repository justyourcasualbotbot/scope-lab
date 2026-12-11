#!/usr/bin/env bash
# Remove build artifacts for a specific preset or all presets.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

cd "$PROJECT_ROOT"

TARGET="${1:---all}"
case "$TARGET" in
  --all|all)
    rm -rf build
    echo "[clean] Removed build/"
    ;;
  debug|minimal|dev-asan|dev-tsan|clang-tidy|bench-release|pico-release)
    rm -rf "build/$TARGET"
    echo "[clean] Removed build/$TARGET/"
    ;;
  *)
    echo "error: unknown target '$TARGET'" >&2
    echo "usage: scripts/clean.sh [--all|debug|minimal|dev-asan|dev-tsan|clang-tidy|bench-release|pico-release]" >&2
    exit 2
    ;;
esac
