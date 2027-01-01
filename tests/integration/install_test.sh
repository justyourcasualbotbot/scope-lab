#!/usr/bin/env bash
# scripts/install.sh: layout, upgrades that keep the user's settings and
# captures, and refusals, with a stand-in package. Then the installed daemon
# serves the browser UI. Never touches the real home.
#
# Usage: tests/integration/install_test.sh [SCOPED | PACKAGE_DIR]
# SCOPED is a built daemon (default: build/debug/scoped, CTest passes its own),
# which gets a stand-in page. PACKAGE_DIR is an extracted release package.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
DAEMON_UNDER_TEST="$(realpath "${1:-$ROOT/build/debug/scoped}")"
WORK="$(mktemp -d)"
DAEMON=
trap '[ -z "$DAEMON" ] || kill "$DAEMON" 2>/dev/null || true; rm -rf "$WORK"' EXIT
fail() { echo "FAILED: $*" >&2; exit 1; }

PKG="$WORK/package"
mkdir -p "$PKG/bin" "$PKG/share/scope-lab/skills/scope-ops"
for name in scoped scope-cli; do
  printf '#!/bin/sh\necho "%s 9.9.9"\n' "$name" >"$PKG/bin/$name"
  chmod +x "$PKG/bin/$name"
done
cp -R "$ROOT/config" "$PKG/share/scope-lab/config"
echo skill >"$PKG/share/scope-lab/skills/scope-ops/SKILL.md"
mkdir -p "$PKG/share/scope-lab/ui/dist/assets"
echo '<!doctype html><script type="module" src="/assets/index-new.js"></script>' \
  >"$PKG/share/scope-lab/ui/dist/index.html"
echo old >"$PKG/share/scope-lab/ui/dist/assets/index-old.js"
cp "$ROOT/scripts/scoped.service" "$PKG/share/scope-lab/"
cp "$ROOT/scripts/install.sh" "$PKG/"

export HOME="$WORK/home"
SHARE="$HOME/.local/share/scope-lab"
mkdir -p "$HOME"

# Only the client.
"$PKG/install.sh" --cli-only --user | grep -q "scope-cli 9.9.9" || fail "cli-only output"
[ "$("$HOME/.local/bin/scope")" = "scope-cli 9.9.9" ] || fail "scope link"
[ ! -e "$HOME/.local/bin/scoped" ] && [ ! -e "$SHARE/config" ] || fail "cli-only installed the daemon"
[ ! -e "$SHARE/ui" ] || fail "cli-only installed the browser UI"
[ -f "$SHARE/skills/scope-ops/SKILL.md" ] || fail "skill"

# Everything.
(cd / && "$PKG/install.sh") >/dev/null
[ -x "$HOME/.local/bin/scoped" ] || fail "scoped"
[ -f "$SHARE/config/app.config.json" ] || fail "config"
[ -f "$SHARE/ui/dist/assets/index-old.js" ] || fail "browser UI"
UNIT="$SHARE/scoped.service"
grep -qx 'ExecStart=%h/.local/bin/scoped --config %h/.local/share/scope-lab/config' "$UNIT" || fail "user unit command"
grep -qx 'WantedBy=default.target' "$UNIT" || fail "user unit target"
# Whatever is left must work without privileges.
[ "$(sed -n '/^\[Service\]/,/^\[Install\]/s/=.*//p' "$UNIT" | grep -v '^#' | sort | tr '\n' ' ')" = \
  "EnvironmentFile ExecStart NoNewPrivileges Restart RestartPreventExitStatus RestartSec RuntimeDirectory RuntimeDirectoryMode " ] ||
  fail "unexpected settings in the user unit"
! grep -q /etc/ "$UNIT" || fail "system path in the user unit"

# An upgrade keeps settings and captures and replaces the rest.
echo '{"transport":{"http_port":1}}' >"$SHARE/config/user.config.json"
echo edited >"$SHARE/config/systems/hardware.json"
echo stale >"$SHARE/skills/scope-ops/old.md"
mkdir -p "$SHARE/var/captures"
echo capture >"$SHARE/var/captures/cap-1.bin"
echo profiles >"$SHARE/var/settings_profiles.json"
chmod 600 "$SHARE/config/user.config.json"
mv "$PKG/share/scope-lab/ui/dist/assets/index-old.js" "$PKG/share/scope-lab/ui/dist/assets/index-new.js"
(umask 077 && "$PKG/install.sh" --user >/dev/null)
[ "$(stat -c %a "$SHARE/config" "$SHARE/config/app.config.json" "$SHARE/config/user.config.json" "$UNIT" | tr '\n' ' ')" = "755 644 600 644 " ] || fail "permissions"
grep -q '"http_port":1' "$SHARE/config/user.config.json" || fail "user settings lost"
cmp -s "$ROOT/config/systems/hardware.json" "$SHARE/config/systems/hardware.json" || fail "defaults not updated"
grep -q edited "$SHARE/config.previous/systems/hardware.json" || fail "no backup"
[ "$(cat "$SHARE/var/captures/cap-1.bin")" = capture ] || fail "captures lost"
[ "$(cat "$SHARE/var/settings_profiles.json")" = profiles ] || fail "settings profiles lost"
[ ! -e "$SHARE/skills/scope-ops/old.md" ] || fail "stale skill file"
[ ! -e "$SHARE/config.new" ] && [ ! -e "$SHARE/ui/dist.new" ] || fail "leftovers"
[ "$(ls "$SHARE/ui/dist/assets")" = index-new.js ] || fail "stale asset after an upgrade"
[ "$(stat -c %a "$SHARE/ui" "$SHARE/ui/dist" "$SHARE/ui/dist/index.html" | tr '\n' ' ')" = "755 755 644 " ] ||
  fail "browser UI permissions"

# Refusals.
"$PKG/install.sh" --nope >/dev/null 2>&1 && fail "unknown option accepted"
id() { echo 0; }; export -f id
SUDO_USER=me "$PKG/install.sh" >/dev/null 2>&1 && fail "sudo without --system accepted"
unset -f id
"$ROOT/scripts/install.sh" >/dev/null 2>&1 && fail "installed without a package"

# The installed daemon serves the page.
if [ -d "$DAEMON_UNDER_TEST" ]; then
  REAL="$DAEMON_UNDER_TEST"
else
  [ -x "$DAEMON_UNDER_TEST" ] || fail "no daemon at $DAEMON_UNDER_TEST: build first"
  REAL="$WORK/real-package"
  cp -R "$PKG" "$REAL"
  ln -sf "$DAEMON_UNDER_TEST" "$REAL/bin/scoped"
fi
export HOME="$WORK/real-home"
SHARE="$HOME/.local/share/scope-lab"
mkdir -p "$HOME" "$WORK/run"
chmod 700 "$WORK/run"
"$REAL/install.sh" --user >/dev/null
[ -z "$(find "$SHARE/ui" -name '*.map')" ] || fail "source maps in the package"

# A free port and private sockets, so that no running scoped is in the way.
unset "${!SCOPED_@}"
export XDG_RUNTIME_DIR="$WORK/run" PORTMAP_HOME="$WORK/portmap"
printf '{"transport":{"http_port":0,"uds_path":"%s"}}\n' "$WORK/run/scoped.sock" >"$SHARE/config/user.config.json"
exec 3< <(cd "$WORK" && exec "$HOME/.local/bin/scoped" --config "$SHARE/config" --driver mock)
DAEMON=$!
read -r -t 30 -u 3 READY || fail "the installed daemon did not start"
URL="$(grep -o 'http://[^ ]*' <<<"$READY")" || fail "no address in: $READY"

fetch() { curl -fsS --noproxy '*' --max-time 10 -D "$WORK/headers" -o "$WORK/body" "$URL$1"; }
fetch / || fail "GET /"
grep -qi '^content-type: text/html' "$WORK/headers" || fail "GET / is not HTML"
ASSET="$(grep -o '/assets/[^"]*\.js' "$WORK/body" | head -1)" || fail "the page references no script"
fetch "$ASSET" || fail "GET $ASSET"
grep -qi '^cache-control:.*immutable' "$WORK/headers" || fail "$ASSET is not cached as immutable"

kill "$DAEMON"
wait "$DAEMON" || true
DAEMON=
exec 3<&-

# An upgrade of this installation removes files the package does not have.
echo stale >"$SHARE/ui/dist/assets/index-stale.js"
"$REAL/install.sh" --user >/dev/null
diff -r "$REAL/share/scope-lab/ui/dist" "$SHARE/ui/dist" >/dev/null || fail "browser UI differs from the package"
echo "install.sh checks passed"
