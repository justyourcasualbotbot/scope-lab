#!/usr/bin/env bash
# Build the Browser UI static bundle into ui/dist/ inside cpp23-web:
#   1. Regenerate wire types (scripts/generate_ui.sh)
#   2. Run strict typecheck (tsc --noEmit)
#   3. Run Vite production build (content-hashed assets + public source maps)
#   4. Enforce <= 250 KB initial gzipped JS bundle ceiling
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

# shellcheck source=scripts/_in_workspace.sh
source "$SCRIPT_DIR/_in_workspace.sh"
ensure_in_workspace "$0" "$@"

export pnpm_config_store_dir="${pnpm_config_store_dir:-/tmp/.pnpm-store}"

cd "$PROJECT_ROOT"

if [ ! -d "ui/node_modules" ]; then
  echo "[build_ui] Installing UI dependencies (--frozen-lockfile)..."
  pnpm --dir ui install --frozen-lockfile
fi

"$SCRIPT_DIR/generate_ui.sh"

echo "[build_ui] Running TypeScript typecheck (tsc --noEmit)..."
pnpm --dir ui exec tsc --noEmit

echo "[build_ui] Running Vite production build..."
pnpm --dir ui exec vite build

echo "[build_ui] Checking initial gzipped JS bundle budget (<= 250 KB)..."
node --input-type=module - <<'JS'
import fs from "node:fs";
import path from "node:path";
import zlib from "node:zlib";

const MAX_GZIP_BYTES = 250 * 1024;
const distDir = path.join(process.cwd(), "ui", "dist");
const indexHtmlPath = path.join(distDir, "index.html");

if (!fs.existsSync(indexHtmlPath)) {
  console.error("error: ui/dist/index.html was not generated");
  process.exit(1);
}

const indexHtml = fs.readFileSync(indexHtmlPath, "utf8");
const initialJsPaths = new Set();

for (const match of indexHtml.matchAll(/<script\b[^>]*\bsrc="([^"]+\.js)"[^>]*>/g)) {
  if (match[1]) initialJsPaths.add(match[1]);
}
for (const match of indexHtml.matchAll(/<link\b[^>]*\brel="modulepreload"[^>]*\bhref="([^"]+\.js)"[^>]*>/g)) {
  if (match[1]) initialJsPaths.add(match[1]);
}

if (initialJsPaths.size === 0) {
  console.error("error: no initial JS script entries found in ui/dist/index.html");
  process.exit(1);
}

let totalRawBytes = 0;
let totalGzipBytes = 0;

for (const webPath of initialJsPaths) {
  const relPath = webPath.replace(/^\/+/, "");
  const absPath = path.join(distDir, relPath);
  if (!fs.existsSync(absPath)) {
    console.error(`error: referenced initial JS asset missing: ui/dist/${relPath}`);
    process.exit(1);
  }
  const mapPath = `${absPath}.map`;
  if (!fs.existsSync(mapPath)) {
    console.error(`error: public source map missing for ui/dist/${relPath}`);
    process.exit(1);
  }
  if (!/-[A-Za-z0-9_-]{6,}\.js$/.test(path.basename(relPath))) {
    console.error(`error: expected content-hashed filename for ui/dist/${relPath}`);
    process.exit(1);
  }

  const buf = fs.readFileSync(absPath);
  const gz = zlib.gzipSync(buf, { level: 9 });
  totalRawBytes += buf.length;
  totalGzipBytes += gz.length;
  console.log(
    `[build_ui]   ${relPath}: ${buf.length} B raw, ${gz.length} B gzipped (${(gz.length / 1024).toFixed(2)} KB)`,
  );
}

const kb = (totalGzipBytes / 1024).toFixed(2);
const limitKb = (MAX_GZIP_BYTES / 1024).toFixed(0);
console.log(
  `[build_ui] Initial JS bundle total: ${totalRawBytes} B raw, ${totalGzipBytes} B gzipped (${kb} KB / ${limitKb} KB budget)`,
);

if (totalGzipBytes > MAX_GZIP_BYTES) {
  console.error(
    `error: initial gzipped JS bundle (${kb} KB) exceeds ${limitKb} KB budget!`,
  );
  process.exit(1);
}
JS

echo "[build_ui] UI build succeeded within bundle budget."
