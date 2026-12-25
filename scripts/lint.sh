#!/usr/bin/env bash
# Run C++ static checks inside cpp23-web:
#   1. Validate deps.json & schemas/deps.schema.json structure and path hygiene
#   2. Verify clang-format compliance on all project C++ files
#   3. Build the Clang 21 + clang-tidy preset with warnings as errors
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

# shellcheck source=scripts/_in_workspace.sh
source "$SCRIPT_DIR/_in_workspace.sh"
ensure_in_workspace "$0" "$@"

cd "$PROJECT_ROOT"

echo "[lint] Validating deps.json and schemas/deps.schema.json..."
python3 - <<'PY'
import json
import pathlib
import sys

root = pathlib.Path(".")
deps = json.loads((root / "deps.json").read_text(encoding="utf-8"))
schema = json.loads((root / "schemas/deps.schema.json").read_text(encoding="utf-8"))

for key in schema.get("required", []):
    if key not in deps:
        print(f"error: deps.json missing required top-level key '{key}'", file=sys.stderr)
        sys.exit(1)

allowed_top = set(schema.get("properties", {}).keys())
extra_top = set(deps.keys()) - allowed_top
if extra_top:
    print(f"error: deps.json contains unknown top-level keys: {sorted(extra_top)}", file=sys.stderr)
    sys.exit(1)

for lib in ("ws-error-cpp23", "ws-config-cpp23", "ws-bus-cpp23"):
    if lib not in deps["ws_libs"]:
        print(f"error: deps.json missing ws_libs entry '{lib}'", file=sys.stderr)
        sys.exit(1)

for lib_name, entry in deps["ws_libs"].items():
    if lib_name == "ws-error-typescript" or entry.get("language") == "typescript":
        print(
            f"error: deps.json must not duplicate TypeScript dependency '{lib_name}'; "
            "ui/package.json is the sole authoritative manifest (indexed via native_manifests)",
            file=sys.stderr,
        )
        sys.exit(1)

native_manifests = deps.get("native_manifests")
if not isinstance(native_manifests, dict) or not native_manifests:
    print("error: deps.json native_manifests must be a non-empty object", file=sys.stderr)
    sys.exit(1)
if native_manifests.get("ui") != "ui/package.json":
    print(
        f"error: deps.json native_manifests.ui must be 'ui/package.json' (got {native_manifests.get('ui')!r})",
        file=sys.stderr,
    )
    sys.exit(1)
for key, rel_path in native_manifests.items():
    if not isinstance(rel_path, str) or not rel_path or rel_path.startswith("/"):
        print(f"error: deps.json native_manifests.{key} must be a non-empty relative path", file=sys.stderr)
        sys.exit(1)
    p = pathlib.Path(rel_path)
    if p.is_absolute() or ".." in p.parts:
        print(f"error: deps.json native_manifests.{key} must not traverse outside repo root ('{rel_path}')", file=sys.stderr)
        sys.exit(1)
    if not (root / p).is_file():
        print(f"error: deps.json native_manifests.{key} points to missing file '{rel_path}'", file=sys.stderr)
        sys.exit(1)

for pkg in ("Boost", "OpenSSL", "nlohmann_json", "Catch2"):
    if pkg not in deps["system_packages"]:
        print(f"error: deps.json missing system_packages entry '{pkg}'", file=sys.stderr)
        sys.exit(1)

# Verify no host-specific absolute paths were committed into project build/code files.
forbidden = ("/" + "srv/", "/" + "home/")
scan_targets = [
    root / "CMakeLists.txt",
    root / "CMakePresets.json",
    root / "deps.json",
    root / "AGENTS.md",
    root / "CODEOWNERS",
]
for directory in ("app", "cli", "cmake", "include", "src", "tests", "scripts", "schemas"):
    d = root / directory
    if d.is_dir():
        scan_targets.extend(p for p in d.rglob("*") if p.is_file())

for path in scan_targets:
    if not path.is_file():
        continue
    text = path.read_text(encoding="utf-8", errors="ignore")
    for bad in forbidden:
        if bad in text:
            print(f"error: forbidden host path prefix '{bad}' found in {path}", file=sys.stderr)
            sys.exit(1)
PY

echo "[lint] Checking clang-format..."
CPP_SCAN_DIRS=()
for d in app cli include src tests; do
  if [ -d "$d" ]; then
    CPP_SCAN_DIRS+=("$d")
  fi
done
CPP_FILES=()
if [ "${#CPP_SCAN_DIRS[@]}" -gt 0 ]; then
  mapfile -t CPP_FILES < <(
    find "${CPP_SCAN_DIRS[@]}" -type f \( -name '*.h' -o -name '*.cpp' \) | sort
  )
fi
if [ "${#CPP_FILES[@]}" -gt 0 ]; then
  clang-format --style=file --fallback-style=Google --dry-run --Werror "${CPP_FILES[@]}"
fi

echo "[lint] Building clang-tidy preset (Clang 21 + clang-tidy)..."
cmake --preset clang-tidy
cmake --build --preset clang-tidy

echo "[lint] All C++ lint checks passed."
