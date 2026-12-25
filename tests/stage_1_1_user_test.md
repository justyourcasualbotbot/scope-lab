# Stage 1.1 Gate-4 User-Testing Checklist

- **Stage:** `1.1` — `ConfigSystem` + Protected `HardwareSystem` (`MockDriver`, `DeviceProfile`, `HardwareWorker` + Watchdog, `LeaseLock`) (Phase 1 — Protected Core Engine)
- **Hardware Required:** `None (MockDriver / offline)`
- **Execution Order:**
  - **Gate 4A (Testing Sub-Agent First Pass):** Runs all steps below as a cold consumer (reading only public headers `<user_types.h>`, `<isystem.h>`, `<systems/config/config_system.h>`, `<systems/hardware/hardware_system.h>`, `deps.json`, `config/`, and `schemas/` — no `src/` inspection) and writes findings to `tmp/handoff/gate4_stage_1_1.md`.
  - **Gate 4B (Lead Sign-Off):** Reviews Gate 4A report, runs/confirms steps below, and signs off Stage `1.1` closure before Stage `1.2` (`AcquisitionSystem`).

---

## 0. Prerequisites & Setup

Run every command from the **`scope-lab` project root**:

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
```

**Expected outcomes:**
- [ ] `WS_ROOT` resolves cleanly and `ws-workspaces-cpp23-web:latest` + `run.sh` are available.
- [ ] `ws-error-cpp23`, `ws-config-cpp23`, and `ws-bus-cpp23` are present under `$WS_ROOT/ws-libs/`.

---

## 1. Cold-Consumer Sandbox (`tmp/sandbox/stage_1_1/`)

This exercise validates that an external consumer can link ONLY public headers (`<user_types.h>`, `<isystem.h>`, `<systems/config/config_system.h>`, `<systems/hardware/hardware_system.h>`) and built static archives (`libws-sys-config.a`, `libws-sys-hardware.a`) **without inspecting `src/`**, and exercise the full Stage `1.1` runtime contract end-to-end. All throwaway files stay under gitignored `tmp/sandbox/stage_1_1/`.

### 1.1 Build Public Archives & Generated Headers

```bash
scripts/build.sh debug
test -f build/debug/src/systems/config/libws-sys-config.a && echo "OK: libws-sys-config.a"
test -f build/debug/src/systems/hardware/libws-sys-hardware.a && echo "OK: libws-sys-hardware.a"
test -f build/debug/generated/include/user/user_types.h && echo "OK: user_types.h"
```

- [ ] `scripts/build.sh debug` completes with 0 warnings and produces `libws-sys-config.a`, `libws-sys-hardware.a`, and `build/debug/generated/include/user/user_types.h`.

### 1.2 Build & Run Cold-Consumer Stage 1.1 Probe

```bash
rm -rf tmp/sandbox/stage_1_1
mkdir -p tmp/sandbox/stage_1_1

cat <<'EOF' > tmp/sandbox/stage_1_1/CMakeLists.txt
cmake_minimum_required(VERSION 3.28)
project(stage_1_1_cold_consumer LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

get_filename_component(SCOPE_LAB_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
file(READ "${SCOPE_LAB_ROOT}/deps.json" DEPS_JSON)

find_package(nlohmann_json CONFIG REQUIRED)
find_package(Threads REQUIRED)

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

add_executable(stage_1_1_consumer consumer.cpp)
target_include_directories(stage_1_1_consumer PRIVATE
  "${SCOPE_LAB_ROOT}/include/system"
  "${SCOPE_LAB_ROOT}/build/debug/generated/include/system"
  "${SCOPE_LAB_ROOT}/include/user"
  "${SCOPE_LAB_ROOT}/build/debug/generated/include/user"
)
target_link_libraries(stage_1_1_consumer PRIVATE
  "${SCOPE_LAB_ROOT}/build/debug/src/systems/config/libws-sys-config.a"
  "${SCOPE_LAB_ROOT}/build/debug/src/systems/hardware/libws-sys-hardware.a"
  ws::bus
  ws::config
  ws::error
  nlohmann_json::nlohmann_json
  Threads::Threads
)
target_compile_options(stage_1_1_consumer PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_compile_definitions(stage_1_1_consumer PRIVATE
  SCOPE_LAB_ROOT_DIR="${SCOPE_LAB_ROOT}"
)
EOF

cat <<'EOF' > tmp/sandbox/stage_1_1/consumer.cpp
#include <isystem.h>
#include <systems/config/config_system.h>
#include <systems/hardware/hardware_system.h>
#include <unistd.h>
#include <user_types.h>
#include <ws/bus/bus.h>

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <span>
#include <string>
#include <vector>

namespace {

int fail(const std::string& msg) {
  std::cerr << "FAIL: " << msg << "\n";
  return 1;
}

}  // namespace

int main() {
  using namespace ws::systems::config;
  using namespace ws::systems::hardware;

  // Prepare isolated temp copy of config/ so repo files are untouched.
  std::string tmpl = (std::filesystem::temp_directory_path() /
                      "scope_lab_sandbox_1_1_XXXXXX")
                         .string();
  std::vector<char> buf(tmpl.begin(), tmpl.end());
  buf.push_back('\0');
  char* created = ::mkdtemp(buf.data());
  if (created == nullptr) {
    return fail("mkdtemp failed");
  }
  const std::filesystem::path tmp_root(created);
  std::filesystem::copy(std::filesystem::path{SCOPE_LAB_ROOT_DIR} / "config",
                        tmp_root / "config",
                        std::filesystem::copy_options::recursive);

  auto cleanup = [&]() {
    std::error_code ec;
    std::filesystem::remove_all(tmp_root, ec);
  };

  ws::Bus bus;
  ConfigSystem cfg(bus);
  HardwareSystem hw(bus);

  auto manifest = cfg.load_app_config(tmp_root / "config/app.config.json");
  if (!manifest.has_value()) {
    cleanup();
    return fail("load_app_config failed");
  }

  const auto& cfg_entry = manifest->systems.at("config");
  const auto& hw_entry = manifest->systems.at("hardware");

  if (!cfg.initialize(cfg_entry.config_path,
                      cfg.extract_system_overrides("config"))
           .has_value() ||
      !cfg.start().has_value()) {
    cleanup();
    return fail("ConfigSystem initialize/start failed");
  }

  if (!hw.initialize(hw_entry.config_path,
                     cfg.extract_system_overrides("hardware"))
           .has_value() ||
      !hw.start().has_value()) {
    cleanup();
    return fail("HardwareSystem initialize/start failed");
  }

  // 1. Hot-reload temp hardware.json and confirm HardwareSystem settings update.
  {
    std::ifstream in(hw_entry.config_path);
    auto doc = nlohmann::json::parse(in);
    doc["values"]["capture_timeout_default_ms"] = 2500;
    doc["values"]["ws_disconnect_grace_s"] = 20;
    std::ofstream out(hw_entry.config_path, std::ios::trunc);
    out << doc.dump(2) << '\n';
    out.flush();
  }
  if (cfg.poll_watched_files() == 0) {
    cleanup();
    return fail("ConfigSystem::poll_watched_files did not detect change");
  }

  // Synchronize with HardwareSystem control endpoint via GetHardwareStatus.
  const auto st = bus.send_request<HardwareStatusSnapshot>(
      GetHardwareStatus{}, {}, std::chrono::milliseconds{2000});
  if (!st.has_value() || !st->profile_matched ||
      hw.settings().capture_timeout_default_ms != 2500U ||
      hw.settings().ws_disconnect_grace_s != 20U) {
    cleanup();
    return fail("HardwareSystem hot-reload did not apply updated settings");
  }

  // 2. Zero-copy MockDriver block capture.
  std::vector<std::int16_t> samples_a(4096, 0);
  const std::int16_t* orig_ptr = samples_a.data();
  CaptureBufferTarget target;
  target.analog[0] = std::span<std::int16_t>(samples_a);

  auto cap = bus.send_request<HardwareResult<CapturedBlockMetadata>>(
      ExecuteBlockCapture{.target = target, .request_id = "sandbox-cap-1"}, {},
      std::chrono::milliseconds{2000});
  if (!cap.has_value() || !cap->has_value() || (*cap)->num_samples != 4096U ||
      samples_a.data() != orig_ptr) {
    cleanup();
    return fail("Zero-copy ExecuteBlockCapture failed");
  }

  // 3. Manual lease -> ManualLockActive rejection -> ForceReleaseLease.
  auto lease = bus.send_request<HardwareResult<LeaseOperationResult>>(
      AcquireLease{.holder_id = "sandbox-ui"}, {},
      std::chrono::milliseconds{2000});
  if (!lease.has_value() || !lease->has_value() ||
      (*lease)->lease.mode != ControlMode::Manual) {
    cleanup();
    return fail("AcquireLease failed");
  }

  auto blocked = bus.send_request<HardwareResult<CapturedBlockMetadata>>(
      ExecuteBlockCapture{.target = target, .request_id = "sandbox-blocked"},
      {}, std::chrono::milliseconds{2000});
  if (!blocked.has_value() || blocked->has_value() ||
      blocked->error().code != HardwareErrorCode::ManualLockActive) {
    cleanup();
    return fail("Expected ManualLockActive while Manual lease active");
  }

  auto forced = bus.send_request<HardwareResult<LeaseOperationResult>>(
      ForceReleaseLease{.reason = "sandbox admin override"}, {},
      std::chrono::milliseconds{2000});
  if (!forced.has_value() || !forced->has_value() ||
      (*forced)->lease.mode != ControlMode::Observe) {
    cleanup();
    return fail("ForceReleaseLease failed");
  }

  // 4. ReleaseHardware -> HardwareReleased -> AcquireHardware recovery.
  auto rel = bus.send_request<HardwareResult<HardwareLifecycleResult>>(
      ReleaseHardware{.reason = "handoff"}, {},
      std::chrono::milliseconds{2000});
  if (!rel.has_value() || !rel->has_value() || !(*rel)->released) {
    cleanup();
    return fail("ReleaseHardware failed");
  }

  auto cap_rel = bus.send_request<HardwareResult<CapturedBlockMetadata>>(
      ExecuteBlockCapture{.target = target, .request_id = "sandbox-rel"}, {},
      std::chrono::milliseconds{2000});
  if (!cap_rel.has_value() || cap_rel->has_value() ||
      cap_rel->error().code != HardwareErrorCode::HardwareReleased) {
    cleanup();
    return fail("Expected HardwareReleased after ReleaseHardware");
  }

  auto acq = bus.send_request<HardwareResult<HardwareLifecycleResult>>(
      AcquireHardware{.reason = "reclaim"}, {},
      std::chrono::milliseconds{2000});
  if (!acq.has_value() || !acq->has_value() || (*acq)->released) {
    cleanup();
    return fail("AcquireHardware recovery failed");
  }

  if (!hw.stop().has_value() || !cfg.stop().has_value()) {
    cleanup();
    return fail("System stop failed");
  }

  cleanup();
  std::cout << "PASS: Stage 1.1 cold-consumer sandbox (hot-reload, zero-copy "
               "capture, ManualLockActive, ForceReleaseLease, "
               "ReleaseHardware/AcquireHardware)\n";
  return 0;
}
EOF

"$WS_ROOT/ws-workspaces/cpp23-web/run.sh" '
  set -euo pipefail
  cmake -S tmp/sandbox/stage_1_1 -B tmp/sandbox/stage_1_1/build -G Ninja
  cmake --build tmp/sandbox/stage_1_1/build
  ./tmp/sandbox/stage_1_1/build/stage_1_1_consumer
'
rm -rf tmp/sandbox/stage_1_1
```

**Expected outcomes:**
- [ ] Cold-consumer sandbox compiles cleanly under `-Wall -Wextra -Wpedantic -Werror` using ONLY public headers and built `.a` archives (zero `src/` include paths).
- [ ] Output prints `PASS: Stage 1.1 cold-consumer sandbox (hot-reload, zero-copy capture, ManualLockActive, ForceReleaseLease, ReleaseHardware/AcquireHardware)`.
- [ ] Temporary sandbox directory `tmp/sandbox/stage_1_1/` is removed cleanly.

---

## 2. Canonical Gate 1–3 Verification

Run the canonical deep CI suite (which executes every Fast Gate step plus Clang 21 cross-compile, `bench-release`, Stage 1.1 C++ integration tests via `-L integration`, and isolated `PORTMAP_HOME` checks):

```bash
scripts/ci.sh deep
```

And explicitly confirm the Stage `1.1` integration test suite runs via `-L integration`:

```bash
scripts/test.sh debug -L integration
```

**Expected outcomes:**
- [ ] `scripts/lint.sh` passes (`deps.json` + host-path hygiene, `clang-format --dry-run --Werror`, Clang 21 + `clang-tidy --warnings-as-errors=*`).
- [ ] `scripts/test.sh` passes 100% across `debug`, `minimal` (`0` plugins), `dev-asan` (ASan+UBSan+LSan), `dev-tsan` (TSan), and `clang-tidy` (Clang 21).
- [ ] `scripts/test.sh debug -L integration` discovers and passes `Stage 1.1 integration: ConfigSystem + HardwareSystem hot-reload, zero-copy capture, watchdog timeout & LeaseLock auto-expiry`.
- [ ] `scripts/bench.sh` (`bench-release`) and isolated `PORTMAP_HOME` check pass without modifying `~/.portmap/registry.json`.

---

## 3. Include-Root & Hygiene Verification

### 3.1 Verify `user_types.h` Self-Containment Without `include/system/` Leakage

```bash
mkdir -p tmp/sandbox/stage_1_1_inc

cat <<'EOF' > tmp/sandbox/stage_1_1_inc/user_only_ok.cpp
#include <user_types.h>

int main() {
  ws::systems::config::ConfigChanged cfg_ev{};
  ws::systems::hardware::HardwareStatusSnapshot hw_snap{};
  const auto code_name =
      ws::systems::hardware::to_string(ws::systems::hardware::HardwareErrorCode::QueueFull);
  return (cfg_ev.revision == 0 && hw_snap.config_revision == 0 && !code_name.empty()) ? 0 : 1;
}
EOF

cat <<'EOF' > tmp/sandbox/stage_1_1_inc/user_only_fail.cpp
#include <systems/hardware/hardware_system.h>
int main() { return 0; }
EOF

"$WS_ROOT/ws-workspaces/cpp23-web/run.sh" '
  set -euo pipefail
  g++ -std=c++23 -Wall -Wextra -Wpedantic -Werror -fsyntax-only \
      -I include/user \
      -I build/debug/generated/include/user \
      -isystem /ws/ws-libs/ws-error-cpp23/include \
      tmp/sandbox/stage_1_1_inc/user_only_ok.cpp
  echo "PASS: user_types.h exposes config_types.h + hardware_types.h under user-only include root"

  if g++ -std=c++23 -fsyntax-only \
      -I include/user \
      -I build/debug/generated/include/user \
      -isystem /ws/ws-libs/ws-error-cpp23/include \
      tmp/sandbox/stage_1_1_inc/user_only_fail.cpp 2>/dev/null; then
    echo "FAIL: user include root unexpectedly resolved hardware_system.h" >&2
    exit 1
  else
    echo "PASS: user include root rejected include/system/ header as required"
  fi
'
rm -rf tmp/sandbox/stage_1_1_inc
```

- [ ] `user_only_ok.cpp` compiles cleanly under `-Wall -Wextra -Wpedantic -Werror` with only `scope_lab::user_headers`.
- [ ] `user_only_fail.cpp` fails to resolve `<systems/hardware/hardware_system.h>` under user-only include paths.

### 3.2 Verify System Isolation, Named Include Guards & `CODEOWNERS`

```bash
# Confirm HardwareSystem never includes config_system.h (only config_types.h)
if grep -rn "config_system\.h" include/system/systems/hardware src/systems/hardware src/details/systems/hardware; then
  echo "FAIL: HardwareSystem illegally included config_system.h" >&2
  exit 1
else
  echo "PASS: HardwareSystem only includes config_types.h (strict system isolation)"
fi

# Confirm zero #pragma once in project headers
if grep -rn "#pragma once" include/ src/; then
  echo "FAIL: #pragma once found in project headers" >&2
  exit 1
else
  echo "PASS: zero #pragma once; named include guards enforced"
fi

# Confirm CODEOWNERS protects all 3 exact systems/hardware paths
for path in \
  "/include/system/systems/hardware/" \
  "/src/systems/hardware/" \
  "/src/details/systems/hardware/"; do
  if ! grep -Fq "$path" CODEOWNERS; then
    echo "FAIL: CODEOWNERS missing protected path $path" >&2
    exit 1
  fi
done
echo "PASS: CODEOWNERS protects all 3 systems/hardware paths"
```

- [ ] `HardwareSystem` includes `<systems/config/config_types.h>` only (zero references to `config_system.h`).
- [ ] Zero `#pragma once` occurrences across `include/` and `src/`.
- [ ] `CODEOWNERS` protects `/include/system/systems/hardware/`, `/src/systems/hardware/`, and `/src/details/systems/hardware/`.

---

## 4. Gate 4B Sign-Off Criteria

- **Gate 4A (Cold-Consumer Testing Sub-Agent):**
  - [ ] All checklist items above verified; report written to `tmp/handoff/gate4_stage_1_1.md`.
- **Gate 4B (Lead Sign-Off):**
  - [ ] Hands-on confirmation completed; Stage `1.1` (`ConfigSystem` + protected `HardwareSystem`) approved to proceed to Stage `1.2` (`AcquisitionSystem`).
