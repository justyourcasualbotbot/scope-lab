#!/usr/bin/env bash
# Generate TypeScript wire types into ui/src/types/generated/ from
# schemas/{common,api,ws_events}.schema.json using pinned json-schema-to-typescript.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

# shellcheck source=scripts/_in_workspace.sh
source "$SCRIPT_DIR/_in_workspace.sh"
ensure_in_workspace "$0" "$@"

export pnpm_config_store_dir="${pnpm_config_store_dir:-/tmp/.pnpm-store}"

cd "$PROJECT_ROOT"

if [ ! -d "ui/node_modules" ]; then
  echo "[generate_ui] Installing UI dependencies (--frozen-lockfile)..."
  pnpm --dir ui install --frozen-lockfile
fi

echo "[generate_ui] Generating TypeScript wire types into ui/src/types/generated/..."
node --input-type=module - <<'JS'
import fs from "node:fs";
import path from "node:path";
import { createRequire } from "node:module";

const projectRoot = process.cwd();
const uiDir = path.join(projectRoot, "ui");
const schemasDir = path.join(projectRoot, "schemas");
const outDir = path.join(uiDir, "src", "types", "generated");

const require = createRequire(path.join(uiDir, "package.json"));
const { compileFromFile } = require("json-schema-to-typescript");

const wireSchemas = [
  { stem: "api", namespaceName: "ApiWire" },
  { stem: "common", namespaceName: "CommonWire" },
  { stem: "ws_events", namespaceName: "WsEventsWire" },
];

fs.rmSync(outDir, { recursive: true, force: true });
fs.mkdirSync(outDir, { recursive: true });

const generatedEntries = [];

for (const entry of wireSchemas) {
  const relSchemaPath = `schemas/${entry.stem}.schema.json`;
  const absSchemaPath = path.join(schemasDir, `${entry.stem}.schema.json`);
  if (!fs.existsSync(absSchemaPath)) {
    continue;
  }

  const tsOutput = await compileFromFile(absSchemaPath, {
    bannerComment: `// GENERATED — do not edit; source: ${relSchemaPath}`,
    cwd: schemasDir,
    unreachableDefinitions: true,
    enableConstEnums: false,
    inferStringEnumKeysFromValues: false,
    strictIndexSignatures: true,
    unknownAny: true,
    format: false,
  });

  const outFile = path.join(outDir, `${entry.stem}.ts`);
  fs.writeFileSync(outFile, `${tsOutput.trimEnd()}\n`, "utf8");
  generatedEntries.push(entry);
  console.log(`[generate_ui]   ${relSchemaPath} -> ui/src/types/generated/${entry.stem}.ts`);
}

const barrelLines = [
  "// GENERATED — do not edit; source: scripts/generate_ui.sh",
];

if (generatedEntries.length === 0) {
  barrelLines.push(
    "// No wire schemas (schemas/{common,api,ws_events}.schema.json) present yet.",
    "export {};",
  );
  console.log("[generate_ui]   no wire schemas present yet; wrote empty stub barrel.");
} else {
  barrelLines.push("");
  for (const entry of generatedEntries) {
    barrelLines.push(`export type * as ${entry.namespaceName} from "./${entry.stem}";`);
  }
}

fs.writeFileSync(path.join(outDir, "index.ts"), `${barrelLines.join("\n")}\n`, "utf8");
JS

pnpm --dir ui exec biome check --write src/types/generated >/dev/null
echo "[generate_ui] Done."
