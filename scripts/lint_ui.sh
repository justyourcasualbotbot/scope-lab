#!/usr/bin/env bash
# Run Browser UI static checks inside cpp23-web:
#   1. Verify ui/ path hygiene & exact dependency pins (no ^ or ~)
#   2. Biome check (formatting, linting, 4-layer import boundary rules)
#   3. TypeScript strict typecheck (tsc --noEmit)
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

# shellcheck source=scripts/_in_workspace.sh
source "$SCRIPT_DIR/_in_workspace.sh"
ensure_in_workspace "$0" "$@"

export pnpm_config_store_dir="${pnpm_config_store_dir:-/tmp/.pnpm-store}"

cd "$PROJECT_ROOT"

if [ ! -d "ui/node_modules" ]; then
  echo "[lint_ui] Installing UI dependencies (--frozen-lockfile)..."
  pnpm --dir ui install --frozen-lockfile
fi

echo "[lint_ui] Checking UI dependency pin discipline and path hygiene..."
node --input-type=module - <<'JS'
import fs from "node:fs";
import path from "node:path";

const root = process.cwd();
const pkg = JSON.parse(fs.readFileSync(path.join(root, "ui", "package.json"), "utf8"));

for (const section of ["dependencies", "devDependencies"]) {
  const deps = pkg[section] ?? {};
  for (const [name, spec] of Object.entries(deps)) {
    if (typeof spec !== "string" || spec.startsWith("^") || spec.startsWith("~") || spec === "*" || spec === "latest") {
      console.error(`error: ui/package.json ${section}.${name} must use an exact version pin (got '${spec}')`);
      process.exit(1);
    }
  }
}

const forbidden = ["/" + "srv/", "/" + "home/"];
const skipDirs = new Set(["node_modules", "dist", "playwright-report", "test-results", "coverage"]);

function walk(dir, out) {
  for (const entry of fs.readdirSync(dir, { withFileTypes: true })) {
    if (entry.isDirectory()) {
      if (!skipDirs.has(entry.name)) {
        walk(path.join(dir, entry.name), out);
      }
    } else if (entry.isFile()) {
      out.push(path.join(dir, entry.name));
    }
  }
}

const filesToScan = [];
walk(path.join(root, "ui"), filesToScan);
for (const scriptName of ["generate_ui.sh", "lint_ui.sh", "test_ui.sh", "build_ui.sh", "dev_ui.sh"]) {
  const p = path.join(root, "scripts", scriptName);
  if (fs.existsSync(p)) {
    filesToScan.push(p);
  }
}

for (const filePath of filesToScan) {
  const text = fs.readFileSync(filePath, "utf8");
  for (const bad of forbidden) {
    if (text.includes(bad)) {
      console.error(`error: forbidden host path prefix '${bad}' found in ${path.relative(root, filePath)}`);
      process.exit(1);
    }
  }
}
JS

echo "[lint_ui] Running Biome check (format, lint, layer import rules)..."
pnpm --dir ui exec biome check .

echo "[lint_ui] Running TypeScript typecheck (tsc --noEmit)..."
pnpm --dir ui exec tsc --noEmit

echo "[lint_ui] All UI lint and type checks passed."
