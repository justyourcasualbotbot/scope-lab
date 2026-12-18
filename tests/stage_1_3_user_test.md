# Stage 1.3 Gate-4 User-Testing Checklist

- **Stage:** `1.3` — `AnalysisSystem`, Two-Level `PluginRegistry`, Tier-1 Plugins (`basic_voltage`, `timing_edges`, `gpio_events`), Golden Fixtures & Mandatory Dual Plugin Docs (Final Stage of Phase 1 — Protected Core Engine)
- **Hardware Required:** `None (MockDriver / offline)`
- **Precondition:** Gates 1–3 (`scripts/ci.sh fast` & `scripts/ci.sh deep`, including unit, ASan/UBSan/LSan, TSan, Clang 21 `clang-tidy`, `minimal` zero-plugin suite, `acquisition_bench >= 200 MS/s`, and Stage `1.3` 4-system integration suite) are already green. Per `docs/testing_spec.md` §9.2, this checklist does **not** duplicate Gate-3 CI runs.
- **Execution Order:**
  - **Gate 4A (Cold-Consumer Testing Sub-Agent First Pass):** Runs all steps below as a cold consumer reading **only** public headers (`<user_types.h>`, `<isystem.h>`, `<systems/{config,hardware,acquisition,analysis}/*_system.h>`), `deps.json`, `config/`, `schemas/`, `docs/user/plugins/`, and `docs/agent/plugins/` — with **zero `src/` inspection** — and writes findings + a **Cold-Consumer Audit** to `tmp/handoff/gate4_stage_1_3.md`.
  - **Gate 4B (Lead Sign-Off):** Reviews Gate 4A's report, interactively explores the sandbox (`--interactive`), confirms the `minimal` zero-plugin probe, include-root/isolation checks, and dual plugin documentation cold-reader audit, and signs off Stage `1.3` & **Phase 1** closure (PR `dev -> main` + annotated tag `phase/1`).

---

## 0. Prerequisites & Setup

Run every command from the **`scope-lab` project root**:

```bash
# 1. Confirm working directory is the scope-lab project root
test -f deps.json && test -f CMakeLists.txt && test -f CODEOWNERS && echo "OK: project root"

# 2. Export shared workspace root with safe default
export WS_ROOT="${WS_ROOT:-$HOME/ws}"
echo "WS_ROOT=$WS_ROOT"

# 3. Verify Docker daemon and cpp23-web workspace runner
docker info >/dev/null && echo "OK: Docker daemon reachable"
test -x "$WS_ROOT/ws-workspaces/cpp23-web/run.sh" && echo "OK: cpp23-web runner executable"
docker image inspect ws-workspaces-cpp23-web:latest >/dev/null && echo "OK: cpp23-web image present"

# 4. Ensure public debug & minimal archives and generated user_types.h exist (builds only if missing)
if [ ! -f build/debug/src/systems/analysis/libws-sys-analysis.a ] || \
   [ ! -f build/debug/generated/include/user/user_types.h ]; then
  scripts/build.sh debug
fi
if [ ! -f build/minimal/src/systems/analysis/libws-sys-analysis.a ]; then
  scripts/build.sh minimal
fi

for a in \
  build/debug/src/systems/config/libws-sys-config.a \
  build/debug/src/systems/hardware/libws-sys-hardware.a \
  build/debug/src/systems/acquisition/libws-sys-acquisition.a \
  build/debug/src/systems/analysis/libws-sys-analysis.a \
  build/debug/generated/include/user/user_types.h \
  build/minimal/src/systems/analysis/libws-sys-analysis.a; do
  test -f "$a" && echo "OK: $a"
done
```

**Expected outcomes:**
- [ ] `WS_ROOT` resolves cleanly and `ws-workspaces-cpp23-web:latest` + `run.sh` are reachable.
- [ ] All four `build/debug` system archives (`libws-sys-{config,hardware,acquisition,analysis}.a`), `build/debug/generated/include/user/user_types.h`, and `build/minimal/src/systems/analysis/libws-sys-analysis.a` are present.

---

## 1. Cold-Consumer Sandbox (`tmp/sandbox/stage_1_3/` — `--demo` & `--interactive`)

This sandbox compiles **strictly** against public headers (`<user_types.h>`, `<isystem.h>`, `<systems/{config,hardware,acquisition,analysis}/*_system.h>`) and built `.a` archives — with **zero `src/` include paths** — wiring all four Phase 1 systems (`ConfigSystem` + `HardwareSystem` [`MockDriver`] + `AcquisitionSystem` + `AnalysisSystem`) on one `ws::Bus`.

It provides:
- **`--demo`**: deterministic end-to-end walkthrough for Gate 4A (`[1/7]`–`[7/7]`: `ListPlugins`, live mixed-signal capture + Tier-1 plugins + `AnalysisCompleted`, viewport slicing + RAM-evicted cold `mmap` analysis, committed golden fixtures `analog_sine_clipped`/`pwm_dual_ch`/`gpio_burst`, live `ConfigSystem` hot-reload disable/re-enable of `"gpio_events"`, fault triggers including upstream `CaptureNotFound` and `ManualLockActive` carry-forward, and clean reverse-order teardown).
- **`--interactive`**: hands-on stdin menu/REPL for Gate 4B exploration (list plugins/schemas, fire live captures, run any Tier-1 plugin with custom channel/viewport/JSON params on a live capture or golden fixture, run golden showcase, toggle `"gpio_events"` hot-reload, trigger structured faults, toggle `Manual` lock, and quit cleanly).
- **`--dump-schemas`**: emits live `ListPlugins` Draft-07 `params_schema_json` objects as JSON for automated parity verification against `docs/agent/plugins/*.md` in Section 3.3.

### 1.1 Build the Cold-Consumer Sandbox

```bash
rm -rf tmp/sandbox/stage_1_3
mkdir -p tmp/sandbox/stage_1_3

cat <<'EOF' > tmp/sandbox/stage_1_3/CMakeLists.txt
cmake_minimum_required(VERSION 3.28)
project(stage_1_3_cold_consumer LANGUAGES CXX)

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

add_executable(stage_1_3_sandbox sandbox.cpp)
target_include_directories(stage_1_3_sandbox PRIVATE
  "${SCOPE_LAB_ROOT}/include/system"
  "${SCOPE_LAB_ROOT}/build/debug/generated/include/system"
  "${SCOPE_LAB_ROOT}/include/user"
  "${SCOPE_LAB_ROOT}/build/debug/generated/include/user"
)
target_link_libraries(stage_1_3_sandbox PRIVATE
  "${SCOPE_LAB_ROOT}/build/debug/src/systems/analysis/libws-sys-analysis.a"
  "${SCOPE_LAB_ROOT}/build/debug/src/systems/acquisition/libws-sys-acquisition.a"
  "${SCOPE_LAB_ROOT}/build/debug/src/systems/hardware/libws-sys-hardware.a"
  "${SCOPE_LAB_ROOT}/build/debug/src/systems/config/libws-sys-config.a"
  ws::bus
  ws::config
  ws::error
  nlohmann_json::nlohmann_json
  Threads::Threads
)
target_compile_options(stage_1_3_sandbox PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_compile_definitions(stage_1_3_sandbox PRIVATE
  SCOPE_LAB_ROOT_DIR="${SCOPE_LAB_ROOT}"
)
EOF

cat <<'EOF' > tmp/sandbox/stage_1_3/sandbox.cpp
#include <isystem.h>
#include <systems/acquisition/acquisition_system.h>
#include <systems/analysis/analysis_system.h>
#include <systems/config/config_system.h>
#include <systems/hardware/hardware_system.h>
#include <unistd.h>
#include <user_types.h>
#include <ws/bus/bus.h>

#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

using ws::systems::Health;
using namespace ws::systems::config;
using namespace ws::systems::hardware;
using namespace ws::systems::acquisition;
using namespace ws::systems::analysis;

struct TempSandboxRoot {
  std::filesystem::path root;
  std::filesystem::path data_dir;

  TempSandboxRoot() {
    std::string tmpl = (std::filesystem::temp_directory_path() /
                        "scope_lab_sandbox_1_3_XXXXXX")
                           .string();
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    char* created = ::mkdtemp(buf.data());
    if (created == nullptr) {
      std::cerr << "FAIL: mkdtemp failed\n";
      std::exit(1);
    }
    root = std::filesystem::path(created);
    data_dir = root / "var/captures";
    std::filesystem::copy(std::filesystem::path{SCOPE_LAB_ROOT_DIR} / "config",
                          root / "config",
                          std::filesystem::copy_options::recursive);
    std::filesystem::create_directories(data_dir);

    // Pre-seed a disposable copy of the committed golden fixtures into data_dir
    // so AcquisitionSystem discovers them cleanly on startup (zero src/ access).
    const auto fixtures_src =
        std::filesystem::path{SCOPE_LAB_ROOT_DIR} / "tests/fixtures";
    for (const char* name :
         {"analog_sine_clipped", "pwm_dual_ch", "gpio_burst"}) {
      for (const char* ext : {".bin", ".json"}) {
        const auto file = std::string(name) + ext;
        std::filesystem::copy_file(fixtures_src / file, data_dir / file);
      }
    }
  }

  ~TempSandboxRoot() {
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
  }
};

template <typename EventT>
struct EventTracker {
  std::mutex mu;
  std::condition_variable cv;
  std::vector<EventT> events;

  void push(const EventT& ev) {
    {
      std::scoped_lock lk(mu);
      events.push_back(ev);
    }
    cv.notify_all();
  }

  bool wait_for(std::size_t target, std::chrono::milliseconds timeout) {
    std::unique_lock lk(mu);
    return cv.wait_for(lk, timeout, [&]() { return events.size() >= target; });
  }

  std::size_t count() {
    std::scoped_lock lk(mu);
    return events.size();
  }
};

const std::string kMixedSignalOverride = R"({
  "num_samples": 4096,
  "sample_rate_hz": 10000000.0,
  "channels": [
    {"channel": "A", "enabled": true, "coupling": "DC", "range_mv": 2000, "offset_v": 0.0, "probe_attenuation": 1},
    {"channel": "B", "enabled": true, "coupling": "DC", "range_mv": 2000, "offset_v": 0.0, "probe_attenuation": 1},
    {"channel": "C", "enabled": false, "coupling": "DC", "range_mv": 2000, "offset_v": 0.0, "probe_attenuation": 1},
    {"channel": "D", "enabled": false, "coupling": "DC", "range_mv": 2000, "offset_v": 0.0, "probe_attenuation": 1}
  ],
  "digital_ports": [
    {"port": "PORT0", "enabled": true, "threshold_v": 1.5},
    {"port": "PORT1", "enabled": true, "threshold_v": 1.5}
  ]
})";

int fail(const std::string& msg) {
  std::cerr << "FAIL: " << msg << '\n';
  return 1;
}

bool approx_eq(double actual, double expected, double tol) {
  return std::isfinite(actual) && std::abs(actual - expected) <= tol;
}

void write_analysis_enabled_plugins(
    const std::filesystem::path& analysis_cfg_path,
    const std::vector<std::string>& enabled) {
  std::ifstream in(analysis_cfg_path);
  auto doc = nlohmann::json::parse(in);
  doc["values"]["enabled_plugins"] = enabled;
  std::ofstream out(analysis_cfg_path, std::ios::trunc);
  out << doc.dump(2) << '\n';
}

bool run_golden_showcase(ws::Bus& bus) {
  // 1. analog_sine_clipped (Ch A clean, Ch B clipped)
  auto a_res = run_analysis_sync(
      bus, RunAnalysis{.request = AnalyzeRequest{
                           .capture_id = "analog_sine_clipped",
                           .plugin = "basic_voltage",
                           .params_json = R"({"channel":"A"})",
                       }});
  auto b_res = run_analysis_sync(
      bus, RunAnalysis{.request = AnalyzeRequest{
                           .capture_id = "analog_sine_clipped",
                           .plugin = "basic_voltage",
                           .params_json = R"({"channel":"B"})",
                       }});
  if (!a_res.has_value() || !b_res.has_value()) {
    std::cerr << "  Golden analog_sine_clipped failed\n";
    return false;
  }
  const auto a_j = nlohmann::json::parse(a_res->measurements_json);
  const auto b_j = nlohmann::json::parse(b_res->measurements_json);
  if (!approx_eq(a_j.at("v_rms").get<double>(), 0.707107, 1e-4) ||
      a_j.at("clipped").get<bool>() || !b_j.at("clipped").get<bool>() ||
      b_j.at("clipped_samples").get<std::uint64_t>() != 1640U ||
      b_res->warnings.empty()) {
    std::cerr << "  Golden analog_sine_clipped metrics mismatch\n";
    return false;
  }
  std::cout << "  [analog_sine_clipped] Ch A: v_pp=" << std::fixed
            << std::setprecision(4) << a_j.at("v_pp").get<double>()
            << "V v_rms=" << a_j.at("v_rms").get<double>()
            << "V clipped=false | Ch B: clipped=true clipped_samples="
            << b_j.at("clipped_samples").get<std::uint64_t>()
            << " warning=\"" << b_res->warnings.front() << "\"\n";

  // 2. pwm_dual_ch (Ch A PWM + Ch B vs Ch A skew)
  auto pwm_a = run_analysis_sync(
      bus, RunAnalysis{.request = AnalyzeRequest{
                           .capture_id = "pwm_dual_ch",
                           .plugin = "timing_edges",
                           .params_json = R"({"channel":"A"})",
                       }});
  auto pwm_skew = run_analysis_sync(
      bus, RunAnalysis{
               .request = AnalyzeRequest{
                   .capture_id = "pwm_dual_ch",
                   .plugin = "timing_edges",
                   .params_json = R"({"channel":"B","reference_channel":"A"})",
               }});
  if (!pwm_a.has_value() || !pwm_skew.has_value()) {
    std::cerr << "  Golden pwm_dual_ch failed\n";
    return false;
  }
  const auto pa_j = nlohmann::json::parse(pwm_a->measurements_json);
  const auto ps_j = nlohmann::json::parse(pwm_skew->measurements_json);
  if (!approx_eq(pa_j.at("frequency_hz").get<double>(), 10000.0, 1.0) ||
      !approx_eq(pa_j.at("duty_cycle_pct").get<double>(), 30.0, 0.1) ||
      !approx_eq(pa_j.at("rise_time_ns").get<double>(), 400.0, 1.0) ||
      !approx_eq(ps_j.at("delta_t_ns").get<double>(), 2500.0, 1.0) ||
      !approx_eq(ps_j.at("phase_deg").get<double>(), 9.0, 0.1)) {
    std::cerr << "  Golden pwm_dual_ch metrics mismatch\n";
    return false;
  }
  std::cout << "  [pwm_dual_ch] Ch A: freq=" << std::setprecision(1)
            << pa_j.at("frequency_hz").get<double>()
            << "Hz duty=" << pa_j.at("duty_cycle_pct").get<double>()
            << "% rise=" << pa_j.at("rise_time_ns").get<double>()
            << "ns | Ch B vs A: delta_t=" << ps_j.at("delta_t_ns").get<double>()
            << "ns phase=" << ps_j.at("phase_deg").get<double>() << "deg\n";

  // 3. gpio_burst (MSO digital D0/D3/D8 + analog Schmitt Ch A)
  auto gpio_dig = run_analysis_sync(
      bus, RunAnalysis{.request = AnalyzeRequest{
                           .capture_id = "gpio_burst",
                           .plugin = "gpio_events",
                           .params_json = R"({"source":"digital","pins":[0,3,8]})",
                       }});
  auto gpio_ana = run_analysis_sync(
      bus, RunAnalysis{
               .request = AnalyzeRequest{
                   .capture_id = "gpio_burst",
                   .plugin = "gpio_events",
                   .params_json =
                       R"({"source":"analog","channel":"A","v_low":1.0,"v_high":2.0})",
               }});
  if (!gpio_dig.has_value() || !gpio_ana.has_value()) {
    std::cerr << "  Golden gpio_burst failed\n";
    return false;
  }
  const auto gd_j = nlohmann::json::parse(gpio_dig->measurements_json);
  const auto ga_j = nlohmann::json::parse(gpio_ana->measurements_json);
  const auto& d0 = gd_j.at("channels").at(0);
  const auto& d3 = gd_j.at("channels").at(1);
  const auto& d8 = gd_j.at("channels").at(2);
  const auto& ana_ch = ga_j.at("channels").at(0);
  if (d0.at("total_edges").get<std::uint64_t>() != 40U ||
      d3.at("total_edges").get<std::uint64_t>() != 6U ||
      d8.at("total_edges").get<std::uint64_t>() != 2U ||
      ana_ch.at("total_edges").get<std::uint64_t>() != 8U) {
    std::cerr << "  Golden gpio_burst edge counts mismatch\n";
    return false;
  }
  std::cout << "  [gpio_burst] MSO: D0=" << d0.at("total_edges")
            << " edges, D3=" << d3.at("total_edges")
            << " edges (high=[" << d3.at("min_high_pulse_ns") << ", "
            << d3.at("max_high_pulse_ns") << "]ns), D8=" << d8.at("total_edges")
            << " edges | Analog Schmitt Ch A (1.0/2.0V): "
            << ana_ch.at("total_edges") << " edges (chatter suppressed)\n";
  return true;
}

int run_dump_schemas(ws::Bus& bus) {
  auto listed = bus.send_request<ListPlugins::Response>(
      ListPlugins{}, {}, std::chrono::milliseconds{2000});
  if (!listed.has_value()) {
    return fail("ListPlugins failed");
  }
  nlohmann::json out = nlohmann::json::object();
  for (const auto& d : *listed) {
    out[d.id] = nlohmann::json{
        {"kind", std::string(to_string(d.kind))},
        {"version", d.version},
        {"compiled", d.compiled},
        {"enabled", d.enabled},
        {"description", d.description},
        {"params_schema", nlohmann::json::parse(d.params_schema_json)},
    };
  }
  std::cout << out.dump(2) << '\n';
  return 0;
}

int run_demo(ws::Bus& bus, ConfigSystem& cfg_sys, AcquisitionSystem& acq_sys,
             EventTracker<AnalysisCompleted>& completed,
             EventTracker<ConfigChanged>& cfg_changed,
             const std::filesystem::path& analysis_cfg_path) {
  std::cout << "=== Stage 1.3 Cold-Consumer Sandbox (--demo) ===\n";

  // [1/7] ListPlugins
  std::cout << "\n[1/7] ListPlugins (compiled & enabled Tier-1 plugins)\n";
  auto listed = bus.send_request<ListPlugins::Response>(
      ListPlugins{}, {}, std::chrono::milliseconds{2000});
  if (!listed.has_value() || listed->size() != 3U) {
    return fail("Expected 3 compiled Tier-1 plugins from ListPlugins");
  }
  for (const auto& d : *listed) {
    const auto schema = nlohmann::json::parse(d.params_schema_json);
    if (!d.compiled || !d.enabled || !schema.is_object() ||
        schema.at("type") != "object") {
      return fail("Unexpected PluginDescriptor for " + d.id);
    }
    std::cout << "  " << d.id << " kind=" << to_string(d.kind)
              << " v=" << d.version << " compiled=true enabled=true\n";
  }

  // [2/7] Live mixed-signal MockDriver capture + Tier-1 plugins + AnalysisCompleted
  std::cout << "\n[2/7] Live MockDriver capture -> basic_voltage, timing_edges, gpio_events\n";
  auto cap = request_capture_sync(
      bus,
      RequestCapture{
          .config_override_json = kMixedSignalOverride,
          .request_id = std::string("stage13-demo-cap-0"),
          .persist = true,
      },
      std::chrono::milliseconds{5000});
  if (!cap.has_value()) {
    return fail("Live MockDriver capture failed: " +
                format_capture_error(cap.error()));
  }
  const std::string live_id = cap->capture_id;
  auto ram_bv = run_analysis_sync(
      bus, RunAnalysis{.request = AnalyzeRequest{
                           .capture_id = live_id,
                           .plugin = "basic_voltage",
                           .params_json = R"({"channel":"A"})",
                       }});
  auto ram_te = run_analysis_sync(
      bus, RunAnalysis{
               .request = AnalyzeRequest{
                   .capture_id = live_id,
                   .plugin = "timing_edges",
                   .params_json = R"({"channel":"A","reference_channel":"B"})",
               }});
  auto ram_gpio = run_analysis_sync(
      bus, RunAnalysis{.request = AnalyzeRequest{
                           .capture_id = live_id,
                           .plugin = "gpio_events",
                           .params_json = R"({"pins":[0,1,8]})",
                       }});
  if (!ram_bv.has_value() || !ram_te.has_value() || !ram_gpio.has_value()) {
    return fail("Tier-1 plugin execution on live capture failed");
  }
  if (!completed.wait_for(3U, std::chrono::milliseconds{2000})) {
    return fail("Expected >= 3 AnalysisCompleted events");
  }
  const auto live_bv_j = nlohmann::json::parse(ram_bv->measurements_json);
  const auto live_te_j = nlohmann::json::parse(ram_te->measurements_json);
  const auto live_gp_j = nlohmann::json::parse(ram_gpio->measurements_json);
  std::cout << "  capture_id=" << live_id
            << " AnalysisCompleted=" << completed.count() << '\n'
            << "  basic_voltage Ch A: v_pp=" << std::fixed
            << std::setprecision(4) << live_bv_j.at("v_pp").get<double>()
            << "V v_rms=" << live_bv_j.at("v_rms").get<double>() << "V\n"
            << "  timing_edges Ch A/B: rising=" << live_te_j.at("rising_edges")
            << " freq_hz=" << live_te_j.at("frequency_hz") << '\n'
            << "  gpio_events D0/D1/D8: channels="
            << live_gp_j.at("channels").size() << '\n';

  // [3/7] Viewport slicing + RAM eviction -> cold mmap analysis
  std::cout << "\n[3/7] Viewport slice & RAM-evicted cold mmap analysis\n";
  const std::int64_t vt0 = cap->metadata.t_start_ns / 2;
  const std::int64_t vt1 = cap->metadata.t_end_ns / 2;
  auto sliced = run_analysis_sync(
      bus, RunAnalysis{.request = AnalyzeRequest{
                           .capture_id = live_id,
                           .plugin = "basic_voltage",
                           .params_json = R"({"channel":"A"})",
                           .t_start_ns = vt0,
                           .t_end_ns = vt1,
                       }});
  if (!sliced.has_value()) {
    return fail("Viewport-sliced analysis failed");
  }
  const auto sliced_n =
      nlohmann::json::parse(sliced->measurements_json).at("sample_count").get<std::uint64_t>();
  if (sliced_n == 0U || sliced_n >= cap->metadata.num_samples) {
    return fail("Expected reduced sample_count for viewport slice");
  }
  const std::uint32_t extra = acq_sys.settings().capture_ring_slabs + 2U;
  for (std::uint32_t i = 0; i < extra; ++i) {
    auto c = request_capture_sync(bus, RequestCapture{.persist = true},
                                  std::chrono::milliseconds{5000});
    if (!c.has_value()) {
      return fail("Eviction capture failed");
    }
  }
  if (!acq_sys.flush_persistence()) {
    return fail("flush_persistence timed out");
  }
  auto meta_after = bus.send_request<AcquisitionResult<CaptureSummary>>(
      GetCaptureMetadata{.capture_id = live_id}, {},
      std::chrono::milliseconds{2000});
  if (!meta_after.has_value() || !meta_after->has_value() ||
      (*meta_after)->in_ram || !(*meta_after)->persisted) {
    return fail("Expected live capture evicted from RAM and persisted");
  }
  auto cold_bv = run_analysis_sync(
      bus, RunAnalysis{.request = AnalyzeRequest{
                           .capture_id = live_id,
                           .plugin = "basic_voltage",
                           .params_json = R"({"channel":"A"})",
                       }});
  if (!cold_bv.has_value() ||
      cold_bv->measurements_json != ram_bv->measurements_json) {
    return fail("Cold mmap analysis mismatch vs RAM analysis");
  }
  std::cout << "  Viewport slice [" << vt0 << ", " << vt1
            << "]ns -> sample_count=" << sliced_n << " (< "
            << cap->metadata.num_samples << ")\n"
            << "  Evicted " << live_id
            << " (in_ram=false, persisted=true) -> cold mmap JSON matches RAM bit-for-bit\n";

  // [4/7] Golden fixtures via AcquisitionSystem + AnalysisSystem
  std::cout << "\n[4/7] Committed golden fixtures (analog_sine_clipped, pwm_dual_ch, gpio_burst)\n";
  if (!run_golden_showcase(bus)) {
    return fail("Golden fixture showcase failed");
  }

  // [5/7] Live ConfigSystem hot-reload disable & restore of gpio_events
  std::cout << "\n[5/7] Live ConfigSystem hot-reload (disable & restore gpio_events)\n";
  const std::size_t cfg_before = cfg_changed.count();
  write_analysis_enabled_plugins(analysis_cfg_path,
                                 {"basic_voltage", "timing_edges"});
  if (cfg_sys.poll_watched_files() == 0U ||
      !cfg_changed.wait_for(cfg_before + 1U, std::chrono::milliseconds{2000})) {
    return fail("ConfigSystem hot-reload disable missed");
  }
  (void)bus.send_request<ListPlugins::Response>(
      ListPlugins{}, {}, std::chrono::milliseconds{2000});
  auto dis = run_analysis_sync(
      bus, RunAnalysis{.request = AnalyzeRequest{
                           .capture_id = "gpio_burst",
                           .plugin = "gpio_events",
                           .params_json = R"({"pins":[0]})",
                       }});
  if (dis.has_value() || dis.error().is_upstream_error() ||
      dis.error().error.code != AnalysisErrorCode::PluginDisabled) {
    return fail("Expected PluginDisabled after removing gpio_events");
  }
  std::cout << "  Disabled gpio_events -> " << format_analyze_error(dis.error())
            << '\n';

  write_analysis_enabled_plugins(
      analysis_cfg_path, {"basic_voltage", "timing_edges", "gpio_events"});
  if (cfg_sys.poll_watched_files() == 0U ||
      !cfg_changed.wait_for(cfg_before + 2U, std::chrono::milliseconds{2000})) {
    return fail("ConfigSystem hot-reload restore missed");
  }
  (void)bus.send_request<ListPlugins::Response>(
      ListPlugins{}, {}, std::chrono::milliseconds{2000});
  auto restored = run_analysis_sync(
      bus, RunAnalysis{.request = AnalyzeRequest{
                           .capture_id = "gpio_burst",
                           .plugin = "gpio_events",
                           .params_json = R"({"pins":[0]})",
                       }});
  if (!restored.has_value()) {
    return fail("Expected gpio_events to succeed after hot-reload restore");
  }
  std::cout << "  Restored gpio_events -> OK (duration_us="
            << std::setprecision(1) << restored->duration_us << ")\n";

  // [6/7] Fault & error triggers + ManualLockActive carry-forward
  std::cout << "\n[6/7] Fault & error triggers (+ ManualLockActive carry-forward)\n";
  auto bad_params = run_analysis_sync(
      bus, RunAnalysis{.request = AnalyzeRequest{
                           .capture_id = "pwm_dual_ch",
                           .plugin = "timing_edges",
                           .params_json = R"({"low_pct":90,"high_pct":10})",
                       }});
  if (bad_params.has_value() ||
      bad_params.error().error.code != AnalysisErrorCode::InvalidPluginParams) {
    return fail("Expected InvalidPluginParams");
  }
  std::cout << "  [InvalidPluginParams] "
            << format_analyze_error(bad_params.error()) << '\n';

  auto missing_ch = run_analysis_sync(
      bus, RunAnalysis{.request = AnalyzeRequest{
                           .capture_id = "analog_sine_clipped",
                           .plugin = "basic_voltage",
                           .params_json = R"({"channel":"C"})",
                       }});
  if (missing_ch.has_value() ||
      missing_ch.error().error.code != AnalysisErrorCode::MissingInputChannel) {
    return fail("Expected MissingInputChannel");
  }
  std::cout << "  [MissingInputChannel] "
            << format_analyze_error(missing_ch.error()) << '\n';

  auto not_found = run_analysis_sync(
      bus, RunAnalysis{.request = AnalyzeRequest{
                           .capture_id = "analog_sine_clipped",
                           .plugin = "unknown_plugin",
                       }});
  if (not_found.has_value() ||
      not_found.error().error.code != AnalysisErrorCode::PluginNotFound) {
    return fail("Expected PluginNotFound");
  }
  std::cout << "  [PluginNotFound]      "
            << format_analyze_error(not_found.error()) << '\n';

  auto cap_missing = run_analysis_sync(
      bus, RunAnalysis{.request = AnalyzeRequest{
                           .capture_id = "cap-does-not-exist",
                           .plugin = "basic_voltage",
                       }});
  if (cap_missing.has_value() || !cap_missing.error().is_upstream_error() ||
      cap_missing.error().wire_domain() != "acquisition" ||
      cap_missing.error().wire_code() != "CaptureNotFound") {
    return fail("Expected upstream CaptureNotFound");
  }
  std::cout << "  [CaptureNotFound]     "
            << format_analyze_error(cap_missing.error()) << '\n';

  auto lock_res = bus.send_request<HardwareResult<LeaseOperationResult>>(
      AcquireLease{.holder_id = "stage13-operator"}, {},
      std::chrono::milliseconds{2000});
  if (!lock_res.has_value() || !lock_res->has_value()) {
    return fail("AcquireLease failed");
  }
  auto locked_cap = request_capture_sync(bus, RequestCapture{.persist = false},
                                         std::chrono::milliseconds{2000});
  const bool saw_lock = !locked_cap.has_value() &&
                        locked_cap.error().is_upstream_error() &&
                        locked_cap.error().wire_code() == "ManualLockActive";
  (void)bus.send_request<HardwareResult<LeaseOperationResult>>(
      ForceReleaseLease{.reason = "demo cleanup"}, {},
      std::chrono::milliseconds{2000});
  if (!saw_lock) {
    return fail("Expected ManualLockActive carry-forward");
  }
  std::cout << "  [ManualLockActive]    "
            << format_capture_error(locked_cap.error()) << '\n';

  std::cout << "\n[7/7] Reverse-order teardown next (Analysis -> Acquisition -> Hardware -> Config)\n";
  return 0;
}

int run_interactive(ws::Bus& bus, ConfigSystem& cfg_sys,
                    EventTracker<ConfigChanged>& cfg_changed,
                    const std::filesystem::path& analysis_cfg_path) {
  std::cout << "=== Stage 1.3 Cold-Consumer Sandbox (--interactive) ===\n";
  std::string last_capture_id = "analog_sine_clipped";
  bool gpio_enabled = true;
  bool manual_locked = false;

  auto print_menu = [&]() {
    std::cout << "\nMenu (active_capture=" << last_capture_id
              << ", gpio_events=" << (gpio_enabled ? "ENABLED" : "DISABLED")
              << ", manual_lock=" << (manual_locked ? "ON" : "OFF") << "):\n"
              << "  1) List compiled & enabled plugins (+ params_schema)\n"
              << "  2) Trigger live mixed-signal MockDriver capture\n"
              << "  3) Run Tier-1 plugin (custom capture, params, optional viewport)\n"
              << "  4) Run golden fixture showcase (analog_sine_clipped, pwm_dual_ch, gpio_burst)\n"
              << "  5) Toggle gpio_events via live ConfigSystem hot-reload\n"
              << "  6) Trigger analysis faults (InvalidPluginParams / MissingInputChannel / PluginNotFound / CaptureNotFound)\n"
              << "  7) Toggle Manual lease lock & test foreign capture\n"
              << "  0) Quit\n"
              << "Select> " << std::flush;
  };

  std::string line;
  while (true) {
    print_menu();
    if (!std::getline(std::cin, line)) {
      break;
    }
    if (line.empty()) {
      continue;
    }
    const char choice = line[0];
    if (choice == '0' || choice == 'q' || choice == 'Q') {
      break;
    }
    if (choice == '1') {
      auto listed = bus.send_request<ListPlugins::Response>(
          ListPlugins{}, {}, std::chrono::milliseconds{2000});
      if (listed.has_value()) {
        for (const auto& d : *listed) {
          std::cout << "  " << d.id << " [" << to_string(d.kind) << " v"
                    << d.version << "] compiled="
                    << (d.compiled ? "true" : "false")
                    << " enabled=" << (d.enabled ? "true" : "false") << '\n'
                    << "    schema=" << d.params_schema_json << '\n';
        }
      }
    } else if (choice == '2') {
      auto res = request_capture_sync(
          bus,
          RequestCapture{.config_override_json = kMixedSignalOverride,
                         .persist = true},
          std::chrono::milliseconds{5000});
      if (!res.has_value()) {
        std::cout << "  Error: " << format_capture_error(res.error()) << '\n';
      } else {
        last_capture_id = res->capture_id;
        std::cout << "  Captured " << last_capture_id
                  << " samples=" << res->metadata.num_samples << " t=["
                  << res->metadata.t_start_ns << ", " << res->metadata.t_end_ns
                  << "]ns\n";
      }
    } else if (choice == '3') {
      std::cout << "  capture_id (empty=" << last_capture_id
                << "; fixtures: analog_sine_clipped, pwm_dual_ch, gpio_burst): "
                << std::flush;
      std::string cap_id;
      if (!std::getline(std::cin, cap_id)) {
        break;
      }
      if (cap_id.empty()) {
        cap_id = last_capture_id;
      }

      std::cout << "  plugin (basic_voltage | timing_edges | gpio_events; empty=basic_voltage): "
                << std::flush;
      std::string plugin;
      if (!std::getline(std::cin, plugin)) {
        break;
      }
      if (plugin.empty()) {
        plugin = "basic_voltage";
      }

      std::cout << "  params JSON (empty={}): " << std::flush;
      std::string params;
      if (!std::getline(std::cin, params)) {
        break;
      }
      if (params.empty()) {
        params = "{}";
      }

      std::cout << "  optional viewport 't_start_ns t_end_ns' (empty=full): "
                << std::flush;
      std::string vp;
      if (!std::getline(std::cin, vp)) {
        break;
      }
      std::optional<std::int64_t> ts;
      std::optional<std::int64_t> te;
      if (!vp.empty()) {
        std::istringstream iss(vp);
        std::int64_t a = 0;
        std::int64_t b = 0;
        if (iss >> a >> b) {
          ts = a;
          te = b;
        }
      }

      auto res = run_analysis_sync(
          bus, RunAnalysis{.request = AnalyzeRequest{
                               .capture_id = cap_id,
                               .plugin = plugin,
                               .params_json = params,
                               .t_start_ns = ts,
                               .t_end_ns = te,
                           }});
      if (!res.has_value()) {
        std::cout << "  Error: " << format_analyze_error(res.error()) << '\n';
      } else {
        std::cout << "  OK (" << std::fixed << std::setprecision(1)
                  << res->duration_us << " us):\n"
                  << nlohmann::json::parse(res->measurements_json).dump(2)
                  << '\n';
        for (const auto& w : res->warnings) {
          std::cout << "  Warning: " << w << '\n';
        }
      }
    } else if (choice == '4') {
      const bool ok = run_golden_showcase(bus);
      std::cout << "  Golden showcase: " << (ok ? "PASS" : "FAIL") << '\n';
    } else if (choice == '5') {
      const std::size_t before = cfg_changed.count();
      gpio_enabled = !gpio_enabled;
      std::vector<std::string> next{"basic_voltage", "timing_edges"};
      if (gpio_enabled) {
        next.emplace_back("gpio_events");
      }
      write_analysis_enabled_plugins(analysis_cfg_path, next);
      (void)cfg_sys.poll_watched_files();
      (void)cfg_changed.wait_for(before + 1U, std::chrono::milliseconds{2000});
      (void)bus.send_request<ListPlugins::Response>(
          ListPlugins{}, {}, std::chrono::milliseconds{2000});
      std::cout << "  Hot-reloaded gpio_events="
                << (gpio_enabled ? "ENABLED" : "DISABLED") << '\n';
    } else if (choice == '6') {
      for (const auto& [label, req] :
           std::vector<std::pair<std::string, AnalyzeRequest>>{
               {"InvalidPluginParams",
                AnalyzeRequest{.capture_id = "pwm_dual_ch",
                               .plugin = "timing_edges",
                               .params_json = R"({"bad_key":1})"}},
               {"MissingInputChannel",
                AnalyzeRequest{.capture_id = "analog_sine_clipped",
                               .plugin = "basic_voltage",
                               .params_json = R"({"channel":"D"})"}},
               {"PluginNotFound",
                AnalyzeRequest{.capture_id = "analog_sine_clipped",
                               .plugin = "no_such_plugin"}},
               {"CaptureNotFound",
                AnalyzeRequest{.capture_id = "missing-capture",
                               .plugin = "basic_voltage"}},
           }) {
        auto r = run_analysis_sync(bus, RunAnalysis{.request = req});
        if (!r.has_value()) {
          std::cout << "  [" << label << "] " << format_analyze_error(r.error())
                    << '\n';
        }
      }
    } else if (choice == '7') {
      if (!manual_locked) {
        auto r = bus.send_request<HardwareResult<LeaseOperationResult>>(
            AcquireLease{.holder_id = "interactive-reviewer"}, {},
            std::chrono::milliseconds{2000});
        manual_locked = r.has_value() && r->has_value();
        auto blocked = request_capture_sync(bus, RequestCapture{.persist = false},
                                            std::chrono::milliseconds{2000});
        if (!blocked.has_value()) {
          std::cout << "  Manual lock ON; foreign capture rejected: "
                    << format_capture_error(blocked.error()) << '\n';
        }
      } else {
        (void)bus.send_request<HardwareResult<LeaseOperationResult>>(
            ForceReleaseLease{.reason = "interactive unlock"}, {},
            std::chrono::milliseconds{2000});
        manual_locked = false;
        std::cout << "  Manual lock OFF (Observe mode).\n";
      }
    } else {
      std::cout << "  Unknown option '" << line << "'\n";
    }
  }

  std::cout << "Interactive session exited cleanly.\n";
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  std::string mode = "--demo";
  if (argc >= 2) {
    mode = argv[1];
  }
  if (mode != "--demo" && mode != "--interactive" && mode != "--dump-schemas") {
    std::cerr << "usage: stage_1_3_sandbox [--demo|--interactive|--dump-schemas]\n";
    return 2;
  }

  TempSandboxRoot sandbox_root;
  const auto acq_cfg_path =
      sandbox_root.root / "config/systems/acquisition.json";
  const auto analysis_cfg_path =
      sandbox_root.root / "config/systems/analysis.json";
  {
    std::ifstream in(acq_cfg_path);
    auto doc = nlohmann::json::parse(in);
    doc["values"]["max_samples_per_capture"] = 65536;
    doc["values"]["capture_ring_slabs"] = 2;
    doc["values"]["data_dir"] = sandbox_root.data_dir.string();
    doc["values"]["persist_captures"] = true;
    doc["values"]["default_envelope_bins"] = 128;
    std::ofstream out(acq_cfg_path, std::ios::trunc);
    out << doc.dump(2) << '\n';
  }

  ws::Bus bus;
  EventTracker<AnalysisCompleted> completed;
  EventTracker<ConfigChanged> cfg_changed;
  auto obs_ep_res = bus.create_endpoint(ws::EndpointConfig{
      .name = "stage13_observer",
      .queue_capacity = 128,
      .overflow_policy = ws::OverflowPolicy::DropOldest,
  });
  if (!obs_ep_res.has_value()) {
    return fail("create_endpoint failed");
  }
  auto obs_ep = std::move(*obs_ep_res);
  auto h_done = bus.subscribe<AnalysisCompleted>(
      obs_ep, [&](const AnalysisCompleted& ev) { completed.push(ev); });
  auto h_cfg = bus.subscribe<ConfigChanged>(
      obs_ep, [&](const ConfigChanged& ev) { cfg_changed.push(ev); });
  if (!h_done.has_value() || !h_cfg.has_value() ||
      !obs_ep->start_worker().has_value()) {
    return fail("observer setup failed");
  }

  ConfigSystem cfg_sys(bus);
  auto manifest =
      cfg_sys.load_app_config(sandbox_root.root / "config/app.config.json");
  if (!manifest.has_value()) {
    return fail("load_app_config failed");
  }

  if (!cfg_sys
           .initialize(manifest->systems.at("config").config_path,
                       cfg_sys.extract_system_overrides("config"))
           .has_value() ||
      !cfg_sys.start().has_value()) {
    return fail("ConfigSystem init/start failed");
  }

  HardwareSystem hw_sys(bus);
  if (!hw_sys
           .initialize(manifest->systems.at("hardware").config_path,
                       cfg_sys.extract_system_overrides("hardware"))
           .has_value() ||
      !hw_sys.start().has_value()) {
    return fail("HardwareSystem init/start failed");
  }

  AcquisitionSystem acq_sys(bus);
  if (!acq_sys
           .initialize(manifest->systems.at("acquisition").config_path,
                       cfg_sys.extract_system_overrides("acquisition"))
           .has_value() ||
      !acq_sys.start().has_value()) {
    return fail("AcquisitionSystem init/start failed");
  }

  AnalysisSystem analysis_sys(bus);
  if (!analysis_sys
           .initialize(manifest->systems.at("analysis").config_path,
                       cfg_sys.extract_system_overrides("analysis"))
           .has_value() ||
      !analysis_sys.start().has_value()) {
    return fail("AnalysisSystem init/start failed");
  }

  int rc = 0;
  if (mode == "--dump-schemas") {
    rc = run_dump_schemas(bus);
  } else if (mode == "--demo") {
    rc = run_demo(bus, cfg_sys, acq_sys, completed, cfg_changed,
                  analysis_cfg_path);
  } else {
    rc = run_interactive(bus, cfg_sys, cfg_changed, analysis_cfg_path);
  }

  const bool clean_stop =
      analysis_sys.stop().has_value() && acq_sys.stop().has_value() &&
      hw_sys.stop().has_value() && cfg_sys.stop().has_value() &&
      analysis_sys.health().state == Health::Stopped &&
      acq_sys.health().state == Health::Stopped &&
      hw_sys.health().state == Health::Stopped &&
      cfg_sys.health().state == Health::Stopped;

  h_cfg->unsubscribe();
  h_done->unsubscribe();
  (void)obs_ep->stop_and_drain();
  (void)bus.stop_and_drain();

  if (!clean_stop) {
    return fail("Reverse-order system teardown failed");
  }
  if (rc == 0 && mode == "--demo") {
    std::cout << "PASS: Stage 1.3 cold-consumer sandbox --demo verified all paths.\n";
  }
  return rc;
}
EOF

"${WS_ROOT:-$HOME/ws}/ws-workspaces/cpp23-web/run.sh" '
  set -euo pipefail
  cmake -S tmp/sandbox/stage_1_3 -B tmp/sandbox/stage_1_3/build -G Ninja
  cmake --build tmp/sandbox/stage_1_3/build
'
```

- [ ] Cold-consumer sandbox compiles cleanly under `-std=c++23 -Wall -Wextra -Wpedantic -Werror` using ONLY public headers and `build/debug` `.a` archives (zero `src/` include paths).

### 1.2 Run `--demo` Mode (Gate 4A Deterministic Walkthrough)

```bash
"${WS_ROOT:-$HOME/ws}/ws-workspaces/cpp23-web/run.sh" '
  set -euo pipefail
  ./tmp/sandbox/stage_1_3/build/stage_1_3_sandbox --demo
'
```

**Expected outcomes:**
- [ ] `[1/7]` `ListPlugins` reports all 3 compiled & enabled Tier-1 plugins (`basic_voltage`, `timing_edges`, `gpio_events`) with valid Draft-07 `params_schema_json`.
- [ ] `[2/7]` Live mixed-signal `MockDriver` capture executes `basic_voltage`, `timing_edges`, and `gpio_events` cleanly and emits `>= 3` `AnalysisCompleted` bus events.
- [ ] `[3/7]` Viewport-sliced analysis reduces `sample_count`; RAM eviction burst evicts the live capture (`in_ram=false`, `persisted=true`) and cold `mmap` analysis matches RAM JSON bit-for-bit.
- [ ] `[4/7]` All 3 committed golden fixtures (`analog_sine_clipped`, `pwm_dual_ch`, `gpio_burst`) match expected metrics (`Ch A` `0.7071 V` RMS, `Ch B` `clipped=true` `1640` samples + warning, `pwm_dual_ch` `10 kHz`/`30%`/`400 ns`/`+2500 ns`/`+9.0 deg`, `gpio_burst` `D0=40`/`D3=6`/`D8=2` + analog Schmitt `Ch A=8` edges).
- [ ] `[5/7]` Live `ConfigSystem` hot-reload disabling `"gpio_events"` causes `RunAnalysis("gpio_events")` to fail with `PluginDisabled`; restoring `"gpio_events"` succeeds again without restart.
- [ ] `[6/7]` All fault triggers produce clean formatted errors: `InvalidPluginParams`, `MissingInputChannel`, `PluginNotFound`, upstream `CaptureNotFound` (`is_upstream_error() == true`, `wire_domain() == "acquisition"`, `wire_code() == "CaptureNotFound"`), and `ManualLockActive` carry-forward.
- [ ] `[7/7]` Clean reverse-order teardown completes with `PASS: Stage 1.3 cold-consumer sandbox --demo verified all paths.`

### 1.3 Run `--interactive` Mode (Gate 4B Hands-On Exploration)

```bash
"${WS_ROOT:-$HOME/ws}/ws-workspaces/cpp23-web/run.sh" '
  ./tmp/sandbox/stage_1_3/build/stage_1_3_sandbox --interactive
'
```

*(For non-TTY / scripted sanity check, pipe menu commands such as: `printf "1\n2\n3\n\nbasic_voltage\n{\"channel\":\"A\"}\n\n3\npwm_dual_ch\ntiming_edges\n{\"channel\":\"B\",\"reference_channel\":\"A\"}\n\n3\ngpio_burst\ngpio_events\n{\"source\":\"analog\",\"channel\":\"A\",\"v_low\":1.0,\"v_high\":2.0}\n\n4\n5\n3\ngpio_burst\ngpio_events\n{\"pins\":[0]}\n\n5\n6\n7\n7\n0\n" | ...`.)*

**Expected outcomes:**
- [ ] Reviewer can interactively list plugins & schemas, fire live captures, run any Tier-1 plugin with custom JSON params and optional `[t_start_ns, t_end_ns]` viewports on either live captures or golden fixtures, toggle `"gpio_events"` live via hot-reload, trigger structured analysis & lease faults, and quit cleanly via `0`.

*(Keep `tmp/sandbox/stage_1_3/build/stage_1_3_sandbox` until after Section 3.3's live schema-parity check, then clean up in Section 3.4.)*

---

## 2. `minimal` Build Zero-Plugin Cold-Consumer Probe

Verifies as an external consumer linking against `build/minimal` archives (`SCOPED_ENABLE_PLUGINS=OFF`) that `ListPlugins` returns `0` built-in plugins and `RunAnalysis("basic_voltage")` returns `AnalysisErrorCode::PluginNotFound`.

```bash
rm -rf tmp/sandbox/stage_1_3_minimal
mkdir -p tmp/sandbox/stage_1_3_minimal

cat <<'EOF' > tmp/sandbox/stage_1_3_minimal/CMakeLists.txt
cmake_minimum_required(VERSION 3.28)
project(stage_1_3_minimal_probe LANGUAGES CXX)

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

add_executable(minimal_probe probe.cpp)
target_include_directories(minimal_probe PRIVATE
  "${SCOPE_LAB_ROOT}/include/system"
  "${SCOPE_LAB_ROOT}/build/minimal/generated/include/system"
  "${SCOPE_LAB_ROOT}/include/user"
  "${SCOPE_LAB_ROOT}/build/minimal/generated/include/user"
)
target_link_libraries(minimal_probe PRIVATE
  "${SCOPE_LAB_ROOT}/build/minimal/src/systems/analysis/libws-sys-analysis.a"
  "${SCOPE_LAB_ROOT}/build/minimal/src/systems/acquisition/libws-sys-acquisition.a"
  "${SCOPE_LAB_ROOT}/build/minimal/src/systems/hardware/libws-sys-hardware.a"
  "${SCOPE_LAB_ROOT}/build/minimal/src/systems/config/libws-sys-config.a"
  ws::bus
  ws::config
  ws::error
  nlohmann_json::nlohmann_json
  Threads::Threads
)
target_compile_options(minimal_probe PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_compile_definitions(minimal_probe PRIVATE
  SCOPE_LAB_ROOT_DIR="${SCOPE_LAB_ROOT}"
)
EOF

cat <<'EOF' > tmp/sandbox/stage_1_3_minimal/probe.cpp
#include <plugin_registry.h>
#include <systems/analysis/analysis_system.h>
#include <ws/bus/bus.h>

#include <chrono>
#include <filesystem>
#include <iostream>

int main() {
  using namespace ws::systems::analysis;
  static_assert(ws::kEnabledPluginCount == 0U,
                "minimal preset must compile with 0 enabled plugins");

  ws::Bus bus;
  AnalysisSystem analysis_sys(bus);
  const auto cfg =
      std::filesystem::path{SCOPE_LAB_ROOT_DIR} / "config/systems/analysis.json";
  if (!analysis_sys.initialize(cfg, "{}").has_value() ||
      !analysis_sys.start().has_value()) {
    std::cerr << "FAIL: AnalysisSystem init/start failed in minimal probe\n";
    return 1;
  }

  auto listed = bus.send_request<ListPlugins::Response>(
      ListPlugins{}, {}, std::chrono::milliseconds{2000});
  if (!listed.has_value() || !listed->empty()) {
    std::cerr << "FAIL: expected 0 built-in plugins in minimal preset\n";
    return 1;
  }

  auto res = run_analysis_sync(
      bus, RunAnalysis{.request = AnalyzeRequest{
                           .capture_id = "any-capture",
                           .plugin = "basic_voltage",
                       }});
  if (res.has_value() || res.error().is_upstream_error() ||
      res.error().error.code != AnalysisErrorCode::PluginNotFound) {
    std::cerr << "FAIL: expected PluginNotFound for basic_voltage in minimal preset\n";
    return 1;
  }

  std::cout << "PASS: minimal build zero-plugin probe: ListPlugins=0, "
               "RunAnalysis(basic_voltage) -> "
            << format_analyze_error(res.error()) << '\n';
  (void)analysis_sys.stop();
  (void)bus.stop_and_drain();
  return 0;
}
EOF

"${WS_ROOT:-$HOME/ws}/ws-workspaces/cpp23-web/run.sh" '
  set -euo pipefail
  cmake -S tmp/sandbox/stage_1_3_minimal -B tmp/sandbox/stage_1_3_minimal/build -G Ninja
  cmake --build tmp/sandbox/stage_1_3_minimal/build
  ./tmp/sandbox/stage_1_3_minimal/build/minimal_probe
'
rm -rf tmp/sandbox/stage_1_3_minimal
```

**Expected outcomes:**
- [ ] `minimal_probe` compiles cleanly with `static_assert(ws::kEnabledPluginCount == 0U)` against `build/minimal` archives.
- [ ] `ListPlugins` returns `0` built-in plugins and `RunAnalysis("basic_voltage")` returns `PluginNotFound: ... [analysis]`.

---

## 3. Include-Root Isolation, System Isolation & Dual Plugin Doc Cold-Reader Audit

### 3.1 Verify `user_types.h` Exposes `analysis_types.h` Without `include/system/` Leakage

```bash
mkdir -p tmp/sandbox/stage_1_3_inc

cat <<'EOF' > tmp/sandbox/stage_1_3_inc/user_only_ok.cpp
#include <user_types.h>

int main() {
  ws::systems::analysis::AnalyzeRequest req{
      .capture_id = "cap-1",
      .plugin = "basic_voltage",
  };
  ws::systems::analysis::PluginDescriptor desc{};
  const auto err = ws::systems::analysis::AnalyzeError::from_analysis(
      ws::make_error(ws::systems::analysis::AnalysisErrorCode::PluginDisabled,
                     "Disabled", "analysis"));
  const auto formatted = ws::systems::analysis::format_analyze_error(err);
  return (!req.capture_id.empty() &&
          ws::systems::analysis::to_string(desc.kind) == "measurement" &&
          !err.is_upstream_error() && !formatted.empty())
             ? 0
             : 1;
}
EOF

cat <<'EOF' > tmp/sandbox/stage_1_3_inc/user_only_fail_analysis.cpp
#include <systems/analysis/analysis_system.h>
int main() { return 0; }
EOF

cat <<'EOF' > tmp/sandbox/stage_1_3_inc/user_only_fail_isystem.cpp
#include <isystem.h>
int main() { return 0; }
EOF

"${WS_ROOT:-$HOME/ws}/ws-workspaces/cpp23-web/run.sh" '
  set -euo pipefail
  g++ -std=c++23 -Wall -Wextra -Wpedantic -Werror -fsyntax-only \
      -I include/user \
      -I build/debug/generated/include/user \
      -isystem /ws/ws-libs/ws-error-cpp23/include \
      tmp/sandbox/stage_1_3_inc/user_only_ok.cpp
  echo "PASS: user_types.h exposes analysis_types.h cleanly under user-only include root"

  if g++ -std=c++23 -fsyntax-only \
      -I include/user \
      -I build/debug/generated/include/user \
      -isystem /ws/ws-libs/ws-error-cpp23/include \
      tmp/sandbox/stage_1_3_inc/user_only_fail_analysis.cpp 2>/dev/null; then
    echo "FAIL: user include root unexpectedly resolved analysis_system.h" >&2
    exit 1
  else
    echo "PASS: user include root rejected <systems/analysis/analysis_system.h> as required"
  fi

  if g++ -std=c++23 -fsyntax-only \
      -I include/user \
      -I build/debug/generated/include/user \
      -isystem /ws/ws-libs/ws-error-cpp23/include \
      tmp/sandbox/stage_1_3_inc/user_only_fail_isystem.cpp 2>/dev/null; then
    echo "FAIL: user include root unexpectedly resolved <isystem.h>" >&2
    exit 1
  else
    echo "PASS: user include root rejected <isystem.h> as required"
  fi
'
rm -rf tmp/sandbox/stage_1_3_inc
```

- [ ] `user_only_ok.cpp` compiles cleanly under `-Wall -Wextra -Wpedantic -Werror` with only `scope_lab::user_headers`.
- [ ] `user_only_fail_analysis.cpp` fails to resolve `<systems/analysis/analysis_system.h>` under user-only include paths.
- [ ] `user_only_fail_isystem.cpp` fails to resolve `<isystem.h>` under user-only include paths.

### 3.2 Verify System Isolation & Named Include Guards (`#pragma once` Ban)

```bash
# 1. Confirm AnalysisSystem & plugins never include peer *_system.h headers
if grep -rnE "(acquisition_system|config_system|hardware_system)\.h" \
     include/system/systems/analysis \
     src/systems/analysis \
     src/details/systems/analysis \
     src/plugins; then
  echo "FAIL: AnalysisSystem or plugins illegally included a peer *_system.h header" >&2
  exit 1
else
  echo "PASS: AnalysisSystem & plugins only include *_types.h (strict system isolation)"
fi

# 2. Confirm zero #pragma once in project headers
if grep -rn "#pragma once" include/ src/; then
  echo "FAIL: #pragma once found in project headers" >&2
  exit 1
else
  echo "PASS: zero #pragma once; named include guards enforced"
fi
```

- [ ] Zero `acquisition_system.h`, `config_system.h`, or `hardware_system.h` references across `analysis/` and `src/plugins/`.
- [ ] Zero `#pragma once` occurrences across `include/` and `src/`.

### 3.3 Tier-1 Dual Plugin Documentation Cold-Reader Audit & Live Schema Parity

```bash
"${WS_ROOT:-$HOME/ws}/ws-workspaces/cpp23-web/run.sh" '
  set -euo pipefail
  python3 - <<'\''PY'\''
import json, pathlib, re, subprocess, sys

root = pathlib.Path(".")
docs = [
    root / "docs/user/README.md",
    root / "docs/user/plugins/overview.md",
    root / "docs/user/plugins/basic_voltage.md",
    root / "docs/user/plugins/timing_edges.md",
    root / "docs/user/plugins/gpio_events.md",
    root / "docs/agent/README.md",
    root / "docs/agent/plugins/authoring-guide.md",
    root / "docs/agent/plugins/basic_voltage.md",
    root / "docs/agent/plugins/timing_edges.md",
    root / "docs/agent/plugins/gpio_events.md",
]

errors = []
link_count = 0
link_re = re.compile(r"\[[^\]]+\]\(([^)]+)\)")
host_path_re = re.compile(r"/(" + "|".join(["home", "srv", "Users"]) + r")/[A-Za-z0-9._-]+")
jargon_re = re.compile(r"\b(Gate\s+[1-4][AB]?|Gates\s+1|Stage\s+\d+\.\d+|Task\s+\d+\.\d+\.\d+|Phase\s+\d+|Tier-1(\.5)?|L1[–-]L2|Catch2|Vitest)\b")

for p in docs:
    if not p.is_file():
        errors.append(f"Missing doc: {p}")
        continue
    text = p.read_text(encoding="utf-8")
    for m in host_path_re.finditer(text):
        errors.append(f"Host path in {p}: {m.group(0)}")
    if p.parts[:2] == ("docs", "user"):
        for m in jargon_re.finditer(text):
            errors.append(f"Internal jargon in {p}: {m.group(0)}")
    for m in link_re.finditer(text):
        target = m.group(1).strip()
        if target.startswith(("http://", "https://", "mailto:", "#")):
            continue
        rel = target.split("#", 1)[0]
        if not rel:
            continue
        link_count += 1
        resolved = (p.parent / rel).resolve()
        if not resolved.exists():
            errors.append(f"Broken link in {p}: {target}")

# Verify 100% live Draft-07 params_schema parity against ListPlugins
live = json.loads(subprocess.check_output(
    ["./tmp/sandbox/stage_1_3/build/stage_1_3_sandbox", "--dump-schemas"],
    text=True,
))
for pid in ("basic_voltage", "timing_edges", "gpio_events"):
    agent_doc = (root / f"docs/agent/plugins/{pid}.md").read_text(encoding="utf-8")
    m = re.search(r"## `params_schema`.*?```json\s*(\{.*?\})\s*```", agent_doc, re.S)
    if not m:
        errors.append(f"Missing params_schema JSON block in docs/agent/plugins/{pid}.md")
        continue
    doc_schema = json.loads(m.group(1))
    if doc_schema != live[pid]["params_schema"]:
        errors.append(f"params_schema drift for {pid}: doc != live ListPlugins")

if errors:
    for e in errors:
        print("FAIL:", e, file=sys.stderr)
    sys.exit(1)

print(f"PASS: 10/10 plugin docs audited ({link_count} relative links valid, 0 host paths, "
      "0 internal jargon in docs/user/, 3/3 live Draft-07 params_schema exact match)")
PY
'
```

- [ ] All 8 new Tier-1 plugin docs (`docs/user/plugins/{overview,basic_voltage,timing_edges,gpio_events}.md` & `docs/agent/plugins/{authoring-guide,basic_voltage,timing_edges,gpio_events}.md`) and both updated indexes (`docs/user/README.md`, `docs/agent/README.md`) pass with `0` broken relative links and `0` host absolute paths.
- [ ] `docs/user/` contains `0` internal process jargon (`Gate`, `Stage`, `Task`, `Phase`, `Tier-1`, `L1–L2`).
- [ ] All 3 documented Draft-07 `params_schema` JSON blocks in `docs/agent/plugins/` match live `ListPlugins` `params_schema_json` 100% identically.

### 3.4 Clean Up Temporary Sandbox

```bash
rm -rf tmp/sandbox/stage_1_3
```

- [ ] `tmp/sandbox/stage_1_3/` removed cleanly after Gate 4A / Gate 4B completion.

---

## 4. Gate 4B Sign-Off Criteria (Stage `1.3` & Phase 1 Closure)

- **Gate 4A (Cold-Consumer Testing Sub-Agent):**
  - [ ] All Sections 0–3 checklist items verified (`--demo`, piped `--interactive`, `minimal` zero-plugin probe, include-root & system isolation, dual plugin doc cold-reader audit + live schema parity), temporary sandboxes cleaned up, and report + Cold-Consumer Audit written to `tmp/handoff/gate4_stage_1_3.md`.
- **Gate 4B (Lead Sign-Off):**
  - [ ] Hands-on interactive review completed; Stage `1.3` (`AnalysisSystem` & Tier-1 Plugins) and **Phase 1 (Protected Core Engine)** approved for closure (PR `dev -> main` + annotated tag `phase/1`).
