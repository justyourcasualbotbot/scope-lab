#!/usr/bin/env bash
# Build the end-user package build/package/scope-lab-v<version>-linux-x86_64.tar.gz
# and its .sha256 file. Installing it needs no Docker, compiler, or Node.js.
# The browser UI in it is served by scoped itself.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

# shellcheck source=scripts/_in_workspace.sh
source "$SCRIPT_DIR/_in_workspace.sh"
ensure_in_workspace "$0" "$@"

cd "$PROJECT_ROOT"
"$SCRIPT_DIR/build.sh" release
"$SCRIPT_DIR/build_ui.sh"

BUILD=build/release
VERSION="$("$BUILD/scoped" --version | cut -d' ' -f2)"
NAME="scope-lab-v$VERSION-linux-x86_64"
OUT=build/package
STAGE="$OUT/$NAME"
rm -rf "$STAGE"
mkdir -p "$STAGE/bin" "$STAGE/share/scope-lab/skills"

install -m 755 "$BUILD/scoped" "$BUILD/scope-cli" "$STAGE/bin/"
ln -s scope-cli "$STAGE/bin/scope"
cp -R config "$STAGE/share/scope-lab/config"
rm "$STAGE/share/scope-lab/config/ci.config.json"
# Never ship local settings.
echo '{}' >"$STAGE/share/scope-lab/config/user.config.json"
cp -R .agents/skills/scope-ops "$STAGE/share/scope-lab/skills/scope-ops"
install -m 644 scripts/scoped.service "$STAGE/share/scope-lab/scoped.service"
install -m 755 scripts/install.sh "$STAGE/install.sh"
# scoped looks for ui/dist next to its config directory. Source maps are four
# times the size of the code, so they stay out.
mkdir -p "$STAGE/share/scope-lab/ui"
cp -R ui/dist "$STAGE/share/scope-lab/ui/dist"
find "$STAGE/share/scope-lab/ui/dist" -name '*.map' -delete
# License texts of the libraries and fonts bundled into the UI.
LICENSES="$STAGE/share/scope-lab/ui/dist/licenses"
mkdir -p "$LICENSES"
node -p 'Object.keys(require("./ui/package.json").dependencies).join("\n")' |
  while read -r dep; do
    license="ui/node_modules/$dep/LICENSE"
    # The ws-* libraries come without a license file.
    case "$dep" in ws-*) [ -f "$license" ] || continue ;; esac
    install -m 644 "$license" "$LICENSES/$(tr -d @ <<<"$dep" | tr / -).txt"
  done

# The oldest system the binaries run on.
GLIBC="$(objdump -T "$STAGE/bin/scoped" "$STAGE/bin/scope-cli" |
  grep -o 'GLIBC_[0-9.]*' | cut -d_ -f2 | sort -Vu | tail -1)"

tar -C "$OUT" --sort=name --owner=0 --group=0 --numeric-owner \
  --mtime="@${SOURCE_DATE_EPOCH:-0}" -czf "$OUT/$NAME.tar.gz" "$NAME"
(cd "$OUT" && sha256sum "$NAME.tar.gz" >"$NAME.tar.gz.sha256")

echo "[package] $OUT/$NAME.tar.gz ($(du -h "$OUT/$NAME.tar.gz" | cut -f1)), needs glibc >= $GLIBC and OpenSSL 3"
