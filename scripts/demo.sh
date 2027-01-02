#!/usr/bin/env bash
# The demo: `scoped` with a simulated oscilloscope whose signals move, and the
# built page, on http://127.0.0.1:20710. It runs as the systemd user unit
# `scope-lab-demo`, so it goes on when the terminal closes, and it is
# independent of a `scoped` on port 20700.
#
# Usage: scripts/demo.sh start|stop|restart|status|logs|run
#   run   stay in the foreground (what the unit does); Ctrl+C stops it.
#
# Needs scripts/build.sh debug and scripts/build_ui.sh first. Settings profiles
# are kept in build/demo/; captures are deleted when the demo stops.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

UNIT="scope-lab-demo"
PORTMAP_APP="scope-lab-dev-ui"
PORT=20710
URL="http://127.0.0.1:$PORT"
SCOPED="$PROJECT_ROOT/build/debug/scoped"
UI_DIST="$PROJECT_ROOT/ui/dist"
STATE_DIR="$PROJECT_ROOT/build/demo"

RUN_DIR=""
CHILD_PID=""
CLAIMED=0

is_active() { systemctl --user is-active --quiet "$UNIT"; }

answers() { curl --silent --fail --max-time 2 --output /dev/null "$URL/api/v1/status"; }

need_free_port() {
  if (exec 3<>"/dev/tcp/127.0.0.1/$PORT") 2>/dev/null; then
    echo "error: another program uses port $PORT (is scripts/dev_ui.sh running?)" >&2
    exit 1
  fi
}

need_build() {
  if [ ! -x "$SCOPED" ] || [ ! -f "$UI_DIST/index.html" ]; then
    echo "error: the demo is not built yet; run scripts/build.sh debug and scripts/build_ui.sh" >&2
    exit 1
  fi
}

cleanup() {
  if [ -n "$CHILD_PID" ]; then
    kill "$CHILD_PID" 2>/dev/null || true
    wait "$CHILD_PID" 2>/dev/null || true
  fi
  if [ "$CLAIMED" -eq 1 ]; then
    "$SCRIPT_DIR/portmap.sh" release --app "$PORTMAP_APP" >/dev/null 2>&1 || true
  fi
  if [ -n "$RUN_DIR" ]; then
    rm -rf "$RUN_DIR"
  fi
}

write_config() {
  cp -r "$PROJECT_ROOT/config" "$RUN_DIR/config"
  mkdir -p "$RUN_DIR/portmap" "$RUN_DIR/captures" "$STATE_DIR"
  python3 - "$RUN_DIR" "$UI_DIST" "$STATE_DIR" "$PORT" <<'PY'
import json
import sys

run, ui_dist, state, port = sys.argv[1:]


def edit(system, **values):
    path = f"{run}/config/systems/{system}.json"
    with open(path, encoding="utf-8") as file:
        data = json.load(file)
    data["values"].update(values)
    with open(path, "w", encoding="utf-8") as file:
        json.dump(data, file)


edit("config", settings_profiles_path=f"{state}/settings_profiles.json")
edit("hardware", mock_motion=True, profiles_dir=f"{run}/config/profiles")
edit("acquisition", data_dir=f"{run}/captures", preview_target_fps=60)
edit("transport", http_port=int(port), uds_path=f"{run}/s", ui_dist_dir=ui_dist)
PY
}

add_example_profiles() {
  python3 - "$URL/api/v1/" <<'PY'
import json
import sys
import urllib.request

base = sys.argv[1]
with urllib.request.urlopen(base + "config") as reply:
    config = json.load(reply)["config"]


def save(name):
    body = json.dumps({"name": name, "config": config, "create": True}).encode()
    request = urllib.request.Request(
        base + "settings-profiles/save", body, {"content-type": "application/json"}
    )
    urllib.request.urlopen(request).close()


config["channels"][1]["enabled"] = True
for channel in config["channels"]:
    channel["range_mv"] = 5000
save("Two channels, 5 V")
for channel, range_mv in zip(config["channels"], (2000, 2000, 5000, 500)):
    channel.update(enabled=True, range_mv=range_mv)
for port in config["digital_ports"]:
    port["enabled"] = True
save("All channels")
PY
}

run_demo() {
  need_build
  need_free_port
  trap cleanup EXIT
  trap 'exit 0' INT TERM

  local status=0
  "$SCRIPT_DIR/portmap.sh" claim --app "$PORTMAP_APP" --port "$PORT" --pid "$$" --no-prompt || status=$?
  case "$status" in
    0) CLAIMED=1 ;;
    3) ;; # portmap is not installed; portmap.sh has said so.
    *)
      echo "error: portmap refused port $PORT" >&2
      exit 1
      ;;
  esac

  # A short path: the name of a Unix socket may have at most 107 characters.
  RUN_DIR="$(mktemp -d "${XDG_RUNTIME_DIR:-/tmp}/scope-demo.XXXX")"
  write_config
  local first_start=0
  [ -f "$STATE_DIR/settings_profiles.json" ] || first_start=1

  # The port is claimed above, so `scoped` gets a registry of its own.
  (cd "$RUN_DIR" && PORTMAP_HOME="$RUN_DIR/portmap" exec "$SCOPED" --config "$RUN_DIR/config" --driver mock) &
  CHILD_PID=$!

  for _ in $(seq 100); do
    if answers; then break; fi
    kill -0 "$CHILD_PID" 2>/dev/null || break
    sleep 0.1
  done
  if [ "$first_start" -eq 1 ] && kill -0 "$CHILD_PID" 2>/dev/null; then
    add_example_profiles || echo "warning: could not add the example profiles" >&2
  fi
  status=0
  wait "$CHILD_PID" || status=$?
  CHILD_PID=""
  exit "$status"
}

start_demo() {
  if is_active; then
    echo "The demo is already running: $URL"
    return 0
  fi
  need_build
  need_free_port
  local started
  started="$(date +%s)"
  systemctl --user reset-failed "$UNIT" 2>/dev/null || true
  systemd-run --user --quiet --collect --unit="$UNIT" \
    --description="scope-lab demo with a simulated oscilloscope" \
    --working-directory="$PROJECT_ROOT" --setenv=PATH="$PATH" \
    "$SCRIPT_DIR/demo.sh" run
  for _ in $(seq 100); do
    is_active || break
    if answers; then
      echo "The demo is running: $URL"
      return 0
    fi
    sleep 0.1
  done
  echo "error: the demo did not start; its last messages:" >&2
  sleep 0.5 # The journal needs a moment to take in the last lines.
  journalctl --user --unit="$UNIT" --since="@$started" --lines=20 --no-pager --output=cat >&2 || true
  return 1
}

stop_demo() {
  if is_active; then
    systemctl --user stop "$UNIT"
    echo "The demo is stopped."
  else
    echo "The demo is not running."
  fi
}

case "${1:-}" in
  start) start_demo ;;
  stop) stop_demo ;;
  restart)
    stop_demo
    start_demo
    ;;
  status)
    if is_active && answers; then
      echo "The demo is running: $URL"
    else
      echo "The demo is not running."
      exit 3
    fi
    ;;
  logs) exec journalctl --user --unit="$UNIT" --lines=100 --follow --output=cat ;;
  run) run_demo ;;
  *)
    echo "usage: scripts/demo.sh start|stop|restart|status|logs|run" >&2
    exit 2
    ;;
esac
