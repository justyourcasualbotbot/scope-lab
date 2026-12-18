#!/usr/bin/env bash
# Start the Vite dev server for scope-lab UI on 127.0.0.1:20710
# (proxying /api and /ws to 127.0.0.1:20700).
# Claims/releases portmap entry 'scope-lab-dev-ui' per docs/services.md.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

DEV_UI_APP="scope-lab-dev-ui"
DEV_UI_PORT="${SCOPE_DEV_UI_PORT:-20710}"
PORTMAP_CLAIMED=0
CONTAINER_NAME="scope-lab-dev-ui-$$"
CHILD_PID=""

cleanup() {
  if [ -n "$CHILD_PID" ] && kill -0 "$CHILD_PID" 2>/dev/null; then
    docker stop -t 2 "$CONTAINER_NAME" >/dev/null 2>&1 || true
    kill -TERM "$CHILD_PID" 2>/dev/null || true
    wait "$CHILD_PID" 2>/dev/null || true
  fi
  if [ "$PORTMAP_CLAIMED" -eq 1 ]; then
    "$SCRIPT_DIR/portmap.sh" release --app "$DEV_UI_APP" >/dev/null 2>&1 || true
    PORTMAP_CLAIMED=0
  fi
}

on_signal() {
  cleanup
  exit 0
}

if [ "${WS_WORKSPACE:-}" = "cpp23-web" ]; then
  # shellcheck source=scripts/_in_workspace.sh
  source "$SCRIPT_DIR/_in_workspace.sh"
  export pnpm_config_store_dir="$(resolve_pnpm_store_dir)"
  cd "$PROJECT_ROOT"

  if [ ! -d "ui/node_modules" ]; then
    echo "[dev_ui] Installing UI dependencies (--frozen-lockfile)..."
    pnpm --dir ui install --frozen-lockfile
  fi

  exec pnpm --dir ui exec vite \
    --host "${VITE_DEV_HOST:-127.0.0.1}" \
    --port "$DEV_UI_PORT" \
    --strictPort \
    "$@"
fi

# Host side: claim port via scripts/portmap.sh before launching container.
set +e
"$SCRIPT_DIR/portmap.sh" claim --app "$DEV_UI_APP" --port "$DEV_UI_PORT" --pid "$$" --no-prompt
PM_STATUS=$?
set -e

case "$PM_STATUS" in
  0)
    PORTMAP_CLAIMED=1
    ;;
  1|2)
    echo "error: portmap refused claim for $DEV_UI_APP on port $DEV_UI_PORT (collision, exit $PM_STATUS)" >&2
    exit "$PM_STATUS"
    ;;
  3)
    echo "warning: portmap is not installed — starting $DEV_UI_APP on 127.0.0.1:$DEV_UI_PORT unregistered" >&2
    ;;
  *)
    echo "error: portmap claim failed unexpectedly with exit code $PM_STATUS" >&2
    exit "$PM_STATUS"
    ;;
esac

trap cleanup EXIT
trap on_signal INT TERM

WS_ROOT_DIR="${WS_ROOT:-$HOME/ws}"
RUNNER="$WS_ROOT_DIR/ws-workspaces/cpp23-web/run.sh"
if [ ! -x "$RUNNER" ]; then
  echo "error: cpp23-web workspace runner not found or not executable: $RUNNER" >&2
  echo "hint: set WS_ROOT to the directory containing ws-workspaces/cpp23-web/run.sh" >&2
  exit 1
fi

CMD=""
printf -v CMD 'VITE_DEV_HOST=0.0.0.0 SCOPE_DEV_UI_PORT=%q SCOPED_PROXY_TARGET=%q ./scripts/dev_ui.sh' \
  "$DEV_UI_PORT" "${SCOPED_PROXY_TARGET:-http://127.0.0.1:20700}"
for arg in "$@"; do
  printf -v CMD '%s %q' "$CMD" "$arg"
done

cd "$PROJECT_ROOT"
WS_DOCKER_ARGS="--name ${CONTAINER_NAME} -p 127.0.0.1:${DEV_UI_PORT}:${DEV_UI_PORT} ${WS_DOCKER_ARGS:-}" \
  "$RUNNER" "$CMD" &
CHILD_PID=$!
wait "$CHILD_PID"
