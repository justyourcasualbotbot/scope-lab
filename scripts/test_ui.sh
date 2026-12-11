#!/usr/bin/env bash
# Run Browser UI tests inside cpp23-web:
#   scripts/test_ui.sh [vitest-args...]       # Vitest L1-L2 unit/contract/view tests
#   scripts/test_ui.sh e2e [playwright-args]  # Playwright L3 E2E tests (Chromium + Firefox)
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

# shellcheck source=scripts/_in_workspace.sh
source "$SCRIPT_DIR/_in_workspace.sh"
ensure_in_workspace "$0" "$@"

export pnpm_config_store_dir="${pnpm_config_store_dir:-/tmp/.pnpm-store}"

cd "$PROJECT_ROOT"

if [ ! -d "ui/node_modules" ]; then
  echo "[test_ui] Installing UI dependencies (--frozen-lockfile)..."
  pnpm --dir ui install --frozen-lockfile
fi

if [ "${1:-}" = "e2e" ]; then
  shift
  export PLAYWRIGHT_BROWSERS_PATH="${PLAYWRIGHT_BROWSERS_PATH:-/opt/pw-browsers}"
  echo "[test_ui] Running Playwright E2E suite (browsers: $PLAYWRIGHT_BROWSERS_PATH)..."
  pnpm --dir ui exec playwright test "$@"
else
  echo "[test_ui] Running Vitest suite..."
  pnpm --dir ui exec vitest run "$@"
fi
