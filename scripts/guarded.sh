#!/usr/bin/env bash
# Run a heavy command (build, test suite, linter) with a memory limit when the
# machine has the memory-guard tool, so that it cannot bring the machine down.
# Without the tool the command runs as it is.
# Usage: scripts/guarded.sh <memory, e.g. 6G> <build jobs> <command> [args...]
set -euo pipefail

if [ "$#" -lt 3 ]; then
  echo "usage: scripts/guarded.sh <memory, e.g. 6G> <build jobs> <command> [args...]" >&2
  exit 2
fi
NEED="$1"
JOBS="$2"
shift 2

MEMGUARD="${MEMGUARD:-$HOME/skills/memory-guard/scripts/memguard}"
if [ -x "$MEMGUARD" ]; then
  exec "$MEMGUARD" run --need "$NEED" --jobs "$JOBS" -- "$@"
fi
echo "guarded: memory-guard is not installed, running without a memory limit." >&2
CMAKE_BUILD_PARALLEL_LEVEL="$JOBS" exec "$@"
