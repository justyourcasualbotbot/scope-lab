#!/usr/bin/env bash
# Installs scope-lab from an extracted release package. Needs no compiler,
# Docker or Node.js. Run it again from a newer package to upgrade.
set -euo pipefail

usage() {
  cat <<'EOF'
Usage: ./install.sh [--user | --system] [--cli-only]

  --user      install into ~/.local (default)
  --system    install into /usr/local (run with sudo)
  --cli-only  only scope-cli and the agent skill, for machines without the
              oscilloscope
EOF
}

MODE=user
CLI_ONLY=0
for arg in "$@"; do
  case "$arg" in
    --user) MODE=user ;;
    --system) MODE=system ;;
    --cli-only) CLI_ONLY=1 ;;
    -h | --help) usage; exit 0 ;;
    *) echo "install.sh: unknown option '$arg'" >&2; usage >&2; exit 2 ;;
  esac
done

if [ "$MODE" = user ] && [ "$(id -u)" = 0 ] && [ -n "${SUDO_USER:-}" ]; then
  echo "install.sh: run it without sudo, or add --system" >&2
  exit 2
fi
# Everything installed must stay readable, also after "umask 077".
umask 022

PACKAGE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
if [ ! -x "$PACKAGE/bin/scope-cli" ]; then
  echo "install.sh: run this from an extracted release package" >&2
  exit 1
fi
if [ "$MODE" = user ]; then
  PREFIX="${HOME:?HOME is not set}/.local"
else
  PREFIX=/usr/local
fi
BIN="$PREFIX/bin"
SHARE="$PREFIX/share/scope-lab"
if ! mkdir -p "$BIN" "$SHARE" 2>/dev/null || [ ! -w "$BIN" ] || [ ! -w "$SHARE" ]; then
  echo "install.sh: cannot write to $PREFIX$([ "$MODE" = system ] && echo ' (use sudo)')" >&2
  exit 1
fi

# Replaces a directory that belongs entirely to the package.
replace_dir() {
  rm -rf "$2.new"
  cp -R "$1" "$2.new"
  chmod -R u+rwX,go+rX "$2.new"
  rm -rf "$2"
  mv "$2.new" "$2"
}

install -m 755 "$PACKAGE/bin/scope-cli" "$BIN/scope-cli"
ln -sfn scope-cli "$BIN/scope"
mkdir -p "$SHARE/skills"
replace_dir "$PACKAGE/share/scope-lab/skills/scope-ops" "$SHARE/skills/scope-ops"

if [ "$CLI_ONLY" = 0 ]; then
  install -m 755 "$PACKAGE/bin/scoped" "$BIN/scoped"
  # The browser UI is replaced as a whole: its file names change every build.
  mkdir -p "$SHARE/ui"
  replace_dir "$PACKAGE/share/scope-lab/ui/dist" "$SHARE/ui/dist"

  # Your settings live in config/user.config.json, which is kept. The other
  # files are replaced; the previous set stays in config.previous/.
  rm -rf "$SHARE/config.new"
  cp -R "$PACKAGE/share/scope-lab/config" "$SHARE/config.new"
  chmod -R u+rwX,go+rX "$SHARE/config.new"
  if [ -d "$SHARE/config" ]; then
    if [ -f "$SHARE/config/user.config.json" ]; then
      cp -p "$SHARE/config/user.config.json" "$SHARE/config.new/user.config.json"
    fi
    rm -rf "$SHARE/config.previous"
    mv "$SHARE/config" "$SHARE/config.previous"
  fi
  mv "$SHARE/config.new" "$SHARE/config"

  UNIT="$SHARE/scoped.service"
  if [ "$MODE" = user ]; then
    # A user service runs as you, keeps captures below ~/.local/share, and
    # cannot use the sandbox settings of the system service.
    DROP='User|Group|StateDirectory|StateDirectoryMode|Environment|After|Wants'
    DROP="$DROP|Protect[A-Za-z]*|PrivateTmp|CapabilityBoundingSet|RestrictSUIDSGID|LockPersonality"
    sed -E -e "/^($DROP)=/d; /^# (Members of the group|System service only)/d" \
        -e 's|^ExecStart=.*|ExecStart=%h/.local/bin/scoped --config %h/.local/share/scope-lab/config|' \
        -e 's|/etc/scoped/scoped.env|%h/.config/scoped/scoped.env|' \
        -e 's|^WantedBy=.*|WantedBy=default.target|' \
        "$PACKAGE/share/scope-lab/scoped.service" >"$UNIT.new"
    chmod 644 "$UNIT.new"
    mv -f "$UNIT.new" "$UNIT"
  else
    install -m 644 "$PACKAGE/share/scope-lab/scoped.service" "$UNIT"
  fi
fi

VERSION="$("$BIN/scope-cli" --version | cut -d' ' -f2)"
if [ "$CLI_ONLY" = 1 ]; then
  echo "Installed scope-cli $VERSION in $PREFIX"
else
  echo "Installed scoped and scope-cli $VERSION in $PREFIX"
fi
case ":${PATH:-}:" in
  *":$BIN:"*) ;;
  *) echo "Add $BIN to your PATH to run scope-cli by name." ;;
esac
if [ "$CLI_ONLY" = 0 ]; then
  echo "Try it with simulated hardware:  scoped --driver mock"
  echo "Run it as a service:             see $SHARE/scoped.service"
fi
