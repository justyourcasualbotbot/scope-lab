#!/usr/bin/env bash
# Build and run benchmarks (default preset: bench-release).
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

PRESET="${1:-bench-release}"
if [ "$#" -gt 0 ]; then
  shift
fi

case "$PRESET" in
  bench-release|debug|minimal|dev-asan|dev-tsan|clang-tidy)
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
    echo "usage: scripts/bench.sh [bench-release|pico-release|...] [bench-args...]" >&2
    exit 2
    ;;
esac

cd "$PROJECT_ROOT"
cmake --preset "$PRESET"
cmake --build --preset "$PRESET"

BENCH_DIR="build/$PRESET/bench"
if [ ! -d "$BENCH_DIR" ]; then
  echo "[bench] No benchmark binaries registered yet under $BENCH_DIR (build succeeded)."
  exit 0
fi

mapfile -t BENCH_BINS < <(find "$BENCH_DIR" -maxdepth 1 -type f -executable | sort)
if [ "${#BENCH_BINS[@]}" -eq 0 ]; then
  echo "[bench] No benchmark executables found in $BENCH_DIR."
  exit 0
fi

for bin in "${BENCH_BINS[@]}"; do
  echo "[bench] Running $bin..."
  "$bin" "$@"
done
