#!/usr/bin/env bash
# scripts/install.sh with a stand-in package: layout, upgrades that keep the
# user's settings and captures, and refusals. Never touches the real home.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
fail() { echo "FAILED: $*" >&2; exit 1; }

PKG="$WORK/package"
mkdir -p "$PKG/bin" "$PKG/share/scope-lab/skills/scope-ops"
for name in scoped scope-cli; do
  printf '#!/bin/sh\necho "%s 9.9.9"\n' "$name" >"$PKG/bin/$name"
  chmod +x "$PKG/bin/$name"
done
cp -R "$ROOT/config" "$PKG/share/scope-lab/config"
echo skill >"$PKG/share/scope-lab/skills/scope-ops/SKILL.md"
cp "$ROOT/scripts/scoped.service" "$PKG/share/scope-lab/"
cp "$ROOT/scripts/install.sh" "$PKG/"

export HOME="$WORK/home"
SHARE="$HOME/.local/share/scope-lab"
mkdir -p "$HOME"

# Only the client.
"$PKG/install.sh" --cli-only --user | grep -q "scope-cli 9.9.9" || fail "cli-only output"
[ "$("$HOME/.local/bin/scope")" = "scope-cli 9.9.9" ] || fail "scope link"
[ ! -e "$HOME/.local/bin/scoped" ] && [ ! -e "$SHARE/config" ] || fail "cli-only installed the daemon"
[ -f "$SHARE/skills/scope-ops/SKILL.md" ] || fail "skill"

# Everything.
(cd / && "$PKG/install.sh") >/dev/null
[ -x "$HOME/.local/bin/scoped" ] || fail "scoped"
[ -f "$SHARE/config/app.config.json" ] || fail "config"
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
chmod 600 "$SHARE/config/user.config.json"
(umask 077 && "$PKG/install.sh" --user >/dev/null)
[ "$(stat -c %a "$SHARE/config" "$SHARE/config/app.config.json" "$SHARE/config/user.config.json" "$UNIT" | tr '\n' ' ')" = "755 644 600 644 " ] || fail "permissions"
grep -q '"http_port":1' "$SHARE/config/user.config.json" || fail "user settings lost"
cmp -s "$ROOT/config/systems/hardware.json" "$SHARE/config/systems/hardware.json" || fail "defaults not updated"
grep -q edited "$SHARE/config.previous/systems/hardware.json" || fail "no backup"
[ "$(cat "$SHARE/var/captures/cap-1.bin")" = capture ] || fail "captures lost"
[ ! -e "$SHARE/skills/scope-ops/old.md" ] || fail "stale skill file"
[ ! -e "$SHARE/config.new" ] || fail "leftovers"

# Refusals.
"$PKG/install.sh" --nope >/dev/null 2>&1 && fail "unknown option accepted"
id() { echo 0; }; export -f id
SUDO_USER=me "$PKG/install.sh" >/dev/null 2>&1 && fail "sudo without --system accepted"
unset -f id
"$ROOT/scripts/install.sh" >/dev/null 2>&1 && fail "installed without a package"
echo "install.sh checks passed"
