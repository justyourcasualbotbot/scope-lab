# Stage 0.1 Gate-4 User-Testing Checklist

- **Stage:** `0.1` — Build Tooling, `deps.json`, UI Scaffold, Configs, Schemas & CI (Phase 0 — Bootstrap & Repo Scaffold)
- **Hardware Required:** `None (MockDriver / offline)`
- **Execution Order:**
  - **Gate 4A (Testing Sub-Agent First Pass):** Runs all steps below as a cold consumer (reading only public headers, `deps.json`, `schemas/`, `README.md`, `docs/user/README.md`, `docs/agent/README.md`, and `docs/api_projection.md` — no internal `cmake/` or `src/` inspection) and writes findings to `tmp/handoff/gate4_stage_0_1.md`.
  - **Gate 4B (Lead Sign-Off):** Reviews Gate 4A report, runs/confirms steps below, and signs off Phase 0 closure (`dev -> main` PR + `phase/0` tag).

---

## 0. Prerequisites & Setup

Run every command from the **`scope-lab` project root**. Copy and paste this setup block first:

```bash
# 1. Confirm working directory is the scope-lab project root
test -f deps.json && test -f CMakeLists.txt && test -f scripts/ci.sh && echo "OK: project root"

# 2. Export shared workspace root with safe default
export WS_ROOT="${WS_ROOT:-$HOME/ws}"
echo "WS_ROOT=$WS_ROOT"

# 3. Verify Docker daemon and cpp23-web workspace runner
docker info >/dev/null && echo "OK: Docker daemon reachable"
test -x "$WS_ROOT/ws-workspaces/cpp23-web/run.sh" && echo "OK: cpp23-web runner executable"
docker image inspect ws-workspaces-cpp23-web:latest >/dev/null && echo "OK: cpp23-web image present"

# 4. Verify pinned ws-base-libs exist under $WS_ROOT/ws-libs/
for lib in ws-error-cpp23 ws-config-cpp23 ws-bus-cpp23; do
  test -f "$WS_ROOT/ws-libs/$lib/CMakeLists.txt" && echo "OK: $lib"
done

# 5. Verify host portmap tool and persistent scope-lab reservations (20700 & 20710)
scripts/portmap.sh --version
scripts/portmap.sh list --app scope-lab-api
scripts/portmap.sh list --app scope-lab-dev-ui
```

**Expected outcomes:**
- [ ] `WS_ROOT` resolves cleanly and `ws-workspaces-cpp23-web:latest` + `run.sh` are available.
- [ ] `ws-error-cpp23`, `ws-config-cpp23`, and `ws-bus-cpp23` are present under `$WS_ROOT/ws-libs/`.
- [ ] `scripts/portmap.sh list` shows persistent static reservations for `scope-lab-api` (`127.0.0.1:20700`) and `scope-lab-dev-ui` (`127.0.0.1:20710`).

---

## 1. Cold-Consumer Sandbox (`tmp/sandbox/stage_0_1/`)

This exercise validates that an external consumer can use `scope_lab::system_headers` (`<isystem.h>`, `<plugin_registry.h>`, `<user_types.h>`), `deps.json`, and wire schemas (`schemas/*.schema.json` + generated `ui/src/types/generated/`) **without reading internal project source**. All throwaway files stay under gitignored `tmp/sandbox/stage_0_1/`.

### 1.1 Prepare Generated Public Headers (Canonical Scripts)

```bash
scripts/build.sh debug
scripts/build.sh minimal
scripts/generate_ui.sh
```

- [ ] Both `debug` and `minimal` presets configure and build cleanly with zero warnings into `build/debug/` and `build/minimal/`.
- [ ] `scripts/generate_ui.sh` generates `ui/src/types/generated/{api,common,ws_events,index}.ts` cleanly.

### 1.2 Build & Run Cold-Consumer C++23 & Wire-Schema Probe

```bash
rm -rf tmp/sandbox/stage_0_1
mkdir -p tmp/sandbox/stage_0_1

cat <<'EOF' > tmp/sandbox/stage_0_1/CMakeLists.txt
cmake_minimum_required(VERSION 3.28)
project(stage_0_1_cold_consumer LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

get_filename_component(SCOPE_LAB_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
file(READ "${SCOPE_LAB_ROOT}/deps.json" DEPS_JSON)

find_package(nlohmann_json CONFIG REQUIRED)

set(WS_ERROR_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(WS_CONFIG_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(WS_BUS_BUILD_TESTS OFF CACHE BOOL "" FORCE)

foreach(LIB_NAME ws-error-cpp23 ws-config-cpp23 ws-bus-cpp23)
  string(JSON LIB_SUBPATH GET "${DEPS_JSON}" "ws_libs" "${LIB_NAME}" "subpath")
  add_subdirectory(
    "$ENV{WS_ROOT}/${LIB_SUBPATH}"
    "${CMAKE_BINARY_DIR}/_deps/${LIB_NAME}"
    EXCLUDE_FROM_ALL
    SYSTEM
  )
endforeach()

# Consume scope-lab public contract headers for the requested preset (debug or minimal)
set(SCOPE_PRESET "debug" CACHE STRING "Preset whose generated headers to inspect")

add_executable(cold_consumer consumer.cpp)
target_include_directories(cold_consumer PRIVATE
  "${SCOPE_LAB_ROOT}/include/system"
  "${SCOPE_LAB_ROOT}/build/${SCOPE_PRESET}/generated/include/system"
  "${SCOPE_LAB_ROOT}/include/user"
  "${SCOPE_LAB_ROOT}/build/${SCOPE_PRESET}/generated/include/user"
)
target_link_libraries(cold_consumer PRIVATE
  ws::error
  ws::config
  ws::bus
  nlohmann_json::nlohmann_json
)
target_compile_options(cold_consumer PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_compile_definitions(cold_consumer PRIVATE
  SCOPE_LAB_ROOT_DIR="${SCOPE_LAB_ROOT}"
  SCOPE_PRESET_NAME="${SCOPE_PRESET}"
)
EOF

cat <<'EOF' > tmp/sandbox/stage_0_1/consumer.cpp
#include <isystem.h>
#include <plugin_registry.h>
#include <user_types.h>
#include <ws/bus/bus.h>
#include <ws/config/config_loader.h>
#include <ws/error/error.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <string_view>

namespace {

class SandboxSystem final : public ws::systems::ISystem {
 public:
  auto initialize(std::filesystem::path const& config_path,
                  std::string_view /*user_overrides_json*/)
      -> std::expected<void, ws::systems::SystemError> override {
    if (config_path.empty()) {
      return ws::unexpected_error(ws::systems::SystemErrorCode::InitFailed,
                                  "missing config");
    }
    state_ = ws::systems::Health::Degraded;
    return {};
  }
  auto start() -> std::expected<void, ws::systems::SystemError> override {
    state_ = ws::systems::Health::Healthy;
    return {};
  }
  auto stop() -> std::expected<void, ws::systems::SystemError> override {
    state_ = ws::systems::Health::Stopped;
    return {};
  }
  [[nodiscard]] auto name() const -> std::string_view override { return "sandbox"; }
  [[nodiscard]] auto version() const -> std::string_view override { return "0.1.0"; }
  [[nodiscard]] auto health() const -> ws::systems::HealthStatus override {
    return ws::systems::HealthStatus{.state = state_, .detail = std::nullopt};
  }

 private:
  ws::systems::Health state_ = ws::systems::Health::Stopped;
};

}  // namespace

int main() {
  const std::filesystem::path root{SCOPE_LAB_ROOT_DIR};
  const std::string_view preset{SCOPE_PRESET_NAME};

  // 1. Verify ISystem contract from <isystem.h>
  SandboxSystem sys;
  if (!sys.initialize(root / "config/app.config.json", "{}").has_value() ||
      !sys.start().has_value() || !sys.health().is_healthy() ||
      !sys.stop().has_value()) {
    std::cerr << "FAIL: ISystem lifecycle transition\n";
    return 1;
  }

  // 2. Verify plugin_registry.h contract matches preset
  const auto plugins = ws::enabled_plugins();
  std::cout << "preset=" << preset << " enabled_plugins=" << plugins.size() << "\n";
  if (preset == "debug" && plugins.size() != 7U) {
    std::cerr << "FAIL: expected 7 MVP plugins in debug preset\n";
    return 1;
  }
  if (preset == "minimal" && plugins.size() != 0U) {
    std::cerr << "FAIL: expected 0 plugins in minimal preset\n";
    return 1;
  }

  // 3. Verify deps.json + wire schemas are valid JSON and consumable
  for (const auto* rel : {"deps.json", "schemas/common.schema.json",
                          "schemas/api.schema.json",
                          "schemas/ws_events.schema.json"}) {
    std::ifstream in(root / rel);
    if (!in) {
      std::cerr << "FAIL: cannot open " << rel << "\n";
      return 1;
    }
    const auto doc = nlohmann::json::parse(in);
    if (!doc.is_object()) {
      std::cerr << "FAIL: invalid JSON object in " << rel << "\n";
      return 1;
    }
  }

  std::cout << "PASS: cold-consumer sandbox (" << preset << ")\n";
  return 0;
}
EOF

# Build & run against debug headers (7 plugins) and minimal headers (0 plugins)
"$WS_ROOT/ws-workspaces/cpp23-web/run.sh" '
  set -euo pipefail
  cmake -S tmp/sandbox/stage_0_1 -B tmp/sandbox/stage_0_1/build-debug -G Ninja -DSCOPE_PRESET=debug
  cmake --build tmp/sandbox/stage_0_1/build-debug
  ./tmp/sandbox/stage_0_1/build-debug/cold_consumer

  cmake -S tmp/sandbox/stage_0_1 -B tmp/sandbox/stage_0_1/build-minimal -G Ninja -DSCOPE_PRESET=minimal
  cmake --build tmp/sandbox/stage_0_1/build-minimal
  ./tmp/sandbox/stage_0_1/build-minimal/cold_consumer
'
```

**Expected outcomes:**
- [ ] `debug` sandbox build compiles cleanly under `-Wall -Wextra -Wpedantic -Werror` and prints `preset=debug enabled_plugins=7` and `PASS: cold-consumer sandbox (debug)`.
- [ ] `minimal` sandbox build compiles cleanly and prints `preset=minimal enabled_plugins=0` and `PASS: cold-consumer sandbox (minimal)`.

### 1.3 Negative Check — User Include-Root Isolation

Verify that a consumer seeing ONLY `scope_lab::user_headers` (`include/user/` + `build/debug/generated/include/user/`) **cannot** include `<isystem.h>`:

```bash
cat <<'EOF' > tmp/sandbox/stage_0_1/user_isolation_fail.cpp
#include <isystem.h>
int main() { return 0; }
EOF

"$WS_ROOT/ws-workspaces/cpp23-web/run.sh" '
  if g++ -std=c++23 -fsyntax-only \
      -I include/user \
      -I build/debug/generated/include/user \
      -isystem /ws/ws-libs/ws-error-cpp23/include \
      tmp/sandbox/stage_0_1/user_isolation_fail.cpp 2>/dev/null; then
    echo "FAIL: user include root unexpectedly resolved <isystem.h>" >&2
    exit 1
  else
    echo "PASS: user include root rejected <isystem.h> as required"
  fi
'
```

- [ ] Compilation fails with missing `<isystem.h>` and prints `PASS: user include root rejected <isystem.h> as required`.

### 1.4 Verify Generated UI Wire Types & Clean Sandbox

```bash
"$WS_ROOT/ws-workspaces/cpp23-web/run.sh" '
  set -euo pipefail
  node -e "
    const fs = require(\"node:fs\");
    for (const f of [\"index.ts\", \"api.ts\", \"common.ts\", \"ws_events.ts\"]) {
      const p = \"ui/src/types/generated/\" + f;
      const s = fs.readFileSync(p, \"utf8\");
      if (!s.includes(\"GENERATED\")) throw new Error(\"Missing banner in \" + p);
    }
    console.log(\"PASS: generated TS wire types present with headers\");
  "
'
rm -rf tmp/sandbox/stage_0_1
```

- [ ] All four generated TS files (`index.ts`, `api.ts`, `common.ts`, `ws_events.ts`) exist with `GENERATED` banners.
- [ ] `tmp/sandbox/stage_0_1` cleaned up cleanly (and remains gitignored).

---

## 2. Canonical Scripts — Happy Paths & Performance Budgets

### 2.1 Consecutive `scripts/generate_ui.sh` Zero-Diff Determinism

```bash
TMP_H="$(mktemp -d)"
scripts/generate_ui.sh
find ui/src/types/generated -type f | sort | xargs sha256sum > "$TMP_H/run1.sha256"
scripts/generate_ui.sh
find ui/src/types/generated -type f | sort | xargs sha256sum > "$TMP_H/run2.sha256"
diff -u "$TMP_H/run1.sha256" "$TMP_H/run2.sha256" && echo "PASS: identical SHA-256 across consecutive runs"
rm -rf "$TMP_H"
```

- [ ] `diff -u` exits `0` with empty diff (`PASS: identical SHA-256 across consecutive runs`).

### 2.2 Full Local CI Parity (`fast` and `deep`)

```bash
scripts/ci.sh fast
scripts/ci.sh deep
```

**Expected outcomes (Functionality & Budgets):**
- [ ] `scripts/ci.sh fast` passes all 11 Fast Gate steps: `scripts/lint.sh`, `build/test debug`, `build/test minimal`, `test dev-asan`, `test dev-tsan`, `generate_ui.sh` determinism, `lint_ui.sh`, `build_ui.sh`, and `test_ui.sh`.
- [ ] `scripts/build_ui.sh` reports initial gzipped JS bundle `<= 250 KB` with content-hashed filenames and sibling `.map` source maps.
- [ ] `scripts/ci.sh deep` passes all Fast Gate steps plus `scripts/test.sh clang-tidy` (Clang 21), `scripts/bench.sh` (`bench-release`), integration/E2E guarded notices, and isolated `PORTMAP_HOME` verification.

---

## 3. Failure & Guardrail Paths

### 3.1 `portmap` Collision Refusal Under Isolated `PORTMAP_HOME`

Verify `scripts/portmap.sh` refuses a colliding claim with exit `1`/`2` without touching `~/.portmap/registry.json`:

```bash
TMP_PM="$(mktemp -d)"
ORIG_HASH=""
if [ -f "$HOME/.portmap/registry.json" ]; then
  ORIG_HASH="$(sha256sum "$HOME/.portmap/registry.json" | awk '{print $1}')"
fi

PORTMAP_HOME="$TMP_PM" scripts/portmap.sh claim --app stage01-owner-a --port 29710 --pid "$$" --no-prompt
set +e
PORTMAP_HOME="$TMP_PM" scripts/portmap.sh claim --app stage01-owner-b --port 29710 --pid "$$" --no-prompt
COLLISION_RC=$?
set -e
PORTMAP_HOME="$TMP_PM" scripts/portmap.sh release --app stage01-owner-a
rm -rf "$TMP_PM"

echo "collision_rc=$COLLISION_RC"
test "$COLLISION_RC" -eq 1 -o "$COLLISION_RC" -eq 2 && echo "PASS: collision refused"
if [ -n "$ORIG_HASH" ]; then
  NEW_HASH="$(sha256sum "$HOME/.portmap/registry.json" | awk '{print $1}')"
  test "$ORIG_HASH" = "$NEW_HASH" && echo "PASS: host registry.json untouched"
fi
```

- [ ] Second claim on port `29710` is refused with exit code `1` (or `2`) and prints the existing owner (`stage01-owner-a`).
- [ ] Host `~/.portmap/registry.json` SHA-256 hash is completely unchanged.

### 3.2 `minimal` Preset 0-Plugin Verification

```bash
grep -E 'kEnabledPluginCount|SCOPED_PLUGIN_ENABLED_' build/minimal/generated/include/system/plugin_registry.h
scripts/test.sh minimal
```

- [ ] `kEnabledPluginCount = 0` and all 7 `SCOPED_PLUGIN_ENABLED_*` macros equal `0` in `build/minimal/generated/include/system/plugin_registry.h`.
- [ ] `scripts/test.sh minimal` passes all tests with zero plugins compiled.

### 3.3 Invalid Script Arguments Refused Loudly

```bash
set +e
scripts/build.sh nonexistent-preset; BUILD_BAD_RC=$?
scripts/ci.sh nonexistent-mode; CI_BAD_RC=$?
set -e
echo "build_bad_rc=$BUILD_BAD_RC ci_bad_rc=$CI_BAD_RC"
test "$BUILD_BAD_RC" -eq 2 && test "$CI_BAD_RC" -eq 2 && echo "PASS: invalid args rejected with exit 2"
```

- [ ] Both `scripts/build.sh nonexistent-preset` and `scripts/ci.sh nonexistent-mode` fail cleanly with usage text and exit code `2`.

### 3.4 CI Workflow YAML Syntax & Path Hygiene

```bash
python3 - <<'PY'
import pathlib, re, sys, yaml

ci_path = pathlib.Path(".github/workflows/ci.yml")
data = yaml.safe_load(ci_path.read_text(encoding="utf-8"))
assert isinstance(data, dict) and "jobs" in data, "Invalid CI workflow"
print(f"PASS: .github/workflows/ci.yml parsed ({len(data['jobs'])} jobs)")

forbidden_re = re.compile(r"/(?:srv|home)/")
checked = [
    ".github/workflows/ci.yml",
    "scripts/ci.sh",
    "README.md",
    "docs/user/README.md",
    "docs/agent/README.md",
    "tests/stage_0_1_user_test.md",
]
for rel in checked:
    text = pathlib.Path(rel).read_text(encoding="utf-8")
    if forbidden_re.search(text):
        print(f"FAIL: host absolute path found in {rel}", file=sys.stderr)
        sys.exit(1)
print(f"PASS: zero host absolute paths across {len(checked)} Stage 0.1.4 deliverables")
PY
```

- [ ] `.github/workflows/ci.yml` parses cleanly with all Fast & Deep Gate jobs present.
- [ ] Zero host absolute paths appear in any deliverable file.

---

## 4. Documentation & Usability Cold-Reader Audit

Inspect `README.md`, `docs/user/README.md`, and `docs/agent/README.md`:

```bash
python3 - <<'PY'
import pathlib, re, sys

docs = ["README.md", "docs/user/README.md", "docs/agent/README.md"]
link_re = re.compile(r"\[[^\]]+\]\(([^)]+)\)")

for rel in docs:
    p = pathlib.Path(rel)
    text = p.read_text(encoding="utf-8")
    for target in link_re.findall(text):
        if target.startswith(("http://", "https://", "#")):
            continue
        target_path = (p.parent / target.split("#")[0]).resolve()
        if not target_path.exists():
            print(f"FAIL: broken link '{target}' in {rel}", file=sys.stderr)
            sys.exit(1)
print("PASS: zero broken relative links in README.md, docs/user/README.md, docs/agent/README.md")
PY
```

- [ ] Zero broken relative links exist across `README.md`, `docs/user/README.md`, and `docs/agent/README.md`.
- [ ] `README.md` presents `$WS_ROOT/ws-workspaces/cpp23-web`, persistent `portmap` reservations (`20700`/`20710`), and the complete verbatim canonical command set (`scripts/build.sh`, `test.sh`, `lint.sh`, `bench.sh`, `clean.sh`, `portmap.sh`, `generate_ui.sh`, `lint_ui.sh`, `test_ui.sh`, `build_ui.sh`, `dev_ui.sh`, `ci.sh`).
- [ ] `docs/user/README.md` and `docs/agent/README.md` index every planned guide (`getting-started/`, `operation/`, `plugins/`) with clear phase/stage labels and zero dead links.

---

## 5. Gate-4 Sign-Off

- **Gate 4A (Cold-Consumer Testing Sub-Agent):**
  - [ ] All checklist items above verified; report written to `tmp/handoff/gate4_stage_0_1.md` (including Cold-Consumer Audit notes).
- **Gate 4B (Lead Sign-Off):**
  - [ ] Hands-on confirmation completed; Stage `0.1` / Phase `0` approved to close (`dev -> main` PR + `phase/0` tag).
