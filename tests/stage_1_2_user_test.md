# Stage 1.2 Gate-4 User-Testing Checklist

- **Stage:** `1.2` — Protected `AcquisitionSystem` (64B-Aligned `SlabPool`, SIMD Analog Decimator & Fused Stats, Digital RLE / Envelope Compressor, `CaptureStore` & Cold `mmap`, `RequestIdCache`, `LogicSource`) (Phase 1 — Protected Core Engine)
- **Hardware Required:** `None (MockDriver / offline)`
- **Precondition:** Gates 1–3 (`scripts/ci.sh fast` & `scripts/ci.sh deep`, including unit, ASan/UBSan/LSan, TSan, Clang 21 `clang-tidy`, `acquisition_bench >= 200 MS/s`, and Stage `1.2` integration suite) are already green. Per `docs/testing_spec.md` §9.2, this checklist does **not** duplicate Gate-3 CI runs.
- **Execution Order:**
  - **Gate 4A (Cold-Consumer Testing Sub-Agent First Pass):** Runs all steps below as a cold consumer reading **only** public headers (`<user_types.h>`, `<isystem.h>`, `<systems/config/config_system.h>`, `<systems/hardware/hardware_system.h>`, `<systems/acquisition/acquisition_system.h>`), `deps.json`, `config/`, and `schemas/` — with **zero `src/` inspection** — and writes findings + a **Cold-Consumer Audit** to `tmp/handoff/gate4_stage_1_2.md`.
  - **Gate 4B (Lead Sign-Off):** Reviews Gate 4A's report, interactively explores the sandbox (`--interactive`), confirms the include-root & `CODEOWNERS` boundary checks, and signs off Stage `1.2` closure before Stage `1.3` (`AnalysisSystem`).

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

# 4. Ensure public debug archives & generated user_types.h exist (builds only if missing)
if [ ! -f build/debug/src/systems/acquisition/libws-sys-acquisition.a ] || \
   [ ! -f build/debug/generated/include/user/user_types.h ]; then
  scripts/build.sh debug
fi
test -f build/debug/src/systems/config/libws-sys-config.a && echo "OK: libws-sys-config.a"
test -f build/debug/src/systems/hardware/libws-sys-hardware.a && echo "OK: libws-sys-hardware.a"
test -f build/debug/src/systems/acquisition/libws-sys-acquisition.a && echo "OK: libws-sys-acquisition.a"
test -f build/debug/generated/include/user/user_types.h && echo "OK: user_types.h"
```

**Expected outcomes:**
- [ ] `WS_ROOT` resolves cleanly and `ws-workspaces-cpp23-web:latest` + `run.sh` are reachable.
- [ ] `libws-sys-config.a`, `libws-sys-hardware.a`, `libws-sys-acquisition.a`, and `build/debug/generated/include/user/user_types.h` are present.

---

## 1. Cold-Consumer Sandbox (`tmp/sandbox/stage_1_2/` — `--demo` & `--interactive`)

This sandbox compiles **strictly** against public headers (`<user_types.h>`, `<isystem.h>`, `<systems/config/config_system.h>`, `<systems/hardware/hardware_system.h>`, `<systems/acquisition/acquisition_system.h>`) and built `.a` archives — with **zero `src/` include paths** — and provides both:
- **`--demo`**: deterministic end-to-end scripted walkthrough for Gate 4A (`[1/8]`–`[8/8]`: mixed-signal capture, viewport zoom/slice + `AgentInspectionRecorded`, `request_id` dedup, RAM eviction -> cold 64B-aligned `mmap` reload, `.bin`/`.json` raw stream export, Stage `1.1` config hot-reload carry-forward, 4 fault triggers — analog clipping, `InvalidCaptureId`, `SampleLimitExceeded`, `ManualLockActive` — with clean `ws::format_error`-aligned formatting, and 2-slab `PreviewEnvelopeReady` pinned-capture isolation).
- **`--interactive`**: hands-on stdin menu/REPL for Gate 4B interactive exploration (options `1`–`9`, `p` for 2-slab preview isolation probe, `0` to quit).

### 1.1 Build the Cold-Consumer Sandbox

```bash
rm -rf tmp/sandbox/stage_1_2
mkdir -p tmp/sandbox/stage_1_2

cat <<'EOF' > tmp/sandbox/stage_1_2/CMakeLists.txt
cmake_minimum_required(VERSION 3.28)
project(stage_1_2_cold_consumer LANGUAGES CXX)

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

add_executable(stage_1_2_sandbox sandbox.cpp)
target_include_directories(stage_1_2_sandbox PRIVATE
  "${SCOPE_LAB_ROOT}/include/system"
  "${SCOPE_LAB_ROOT}/build/debug/generated/include/system"
  "${SCOPE_LAB_ROOT}/include/user"
  "${SCOPE_LAB_ROOT}/build/debug/generated/include/user"
)
target_link_libraries(stage_1_2_sandbox PRIVATE
  "${SCOPE_LAB_ROOT}/build/debug/src/systems/acquisition/libws-sys-acquisition.a"
  "${SCOPE_LAB_ROOT}/build/debug/src/systems/hardware/libws-sys-hardware.a"
  "${SCOPE_LAB_ROOT}/build/debug/src/systems/config/libws-sys-config.a"
  ws::bus
  ws::config
  ws::error
  nlohmann_json::nlohmann_json
  Threads::Threads
)
target_compile_options(stage_1_2_sandbox PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_compile_definitions(stage_1_2_sandbox PRIVATE
  SCOPE_LAB_ROOT_DIR="${SCOPE_LAB_ROOT}"
)
EOF

cat <<'EOF' > tmp/sandbox/stage_1_2/sandbox.cpp
#include <isystem.h>
#include <systems/acquisition/acquisition_system.h>
#include <systems/config/config_system.h>
#include <systems/hardware/hardware_system.h>
#include <unistd.h>
#include <user_types.h>
#include <ws/bus/bus.h>

#include <atomic>
#include <chrono>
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

using namespace ws::systems::config;
using namespace ws::systems::hardware;
using namespace ws::systems::acquisition;

struct TempSandboxRoot {
  std::filesystem::path root;

  TempSandboxRoot() {
    std::string tmpl = (std::filesystem::temp_directory_path() /
                        "scope_lab_sandbox_1_2_XXXXXX")
                           .string();
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    char* created = ::mkdtemp(buf.data());
    if (created == nullptr) {
      std::cerr << "FAIL: mkdtemp failed\n";
      std::exit(1);
    }
    root = std::filesystem::path(created);
    std::filesystem::copy(std::filesystem::path{SCOPE_LAB_ROOT_DIR} / "config",
                          root / "config",
                          std::filesystem::copy_options::recursive);
  }

  ~TempSandboxRoot() {
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
  }
};

struct InspectionTracker {
  std::mutex mu;
  std::condition_variable cv;
  std::vector<AgentInspectionEvent> events;

  void push(const AgentInspectionEvent& ev) {
    {
      std::scoped_lock lk(mu);
      events.push_back(ev);
    }
    cv.notify_all();
  }

  bool wait_for(std::size_t count, std::chrono::milliseconds timeout) {
    std::unique_lock lk(mu);
    return cv.wait_for(lk, timeout, [&]() { return events.size() >= count; });
  }
};

struct PreviewTracker {
  std::mutex mu;
  std::condition_variable cv;
  std::vector<PreviewEnvelopeReady> events;

  void push(const PreviewEnvelopeReady& ev) {
    {
      std::scoped_lock lk(mu);
      events.push_back(ev);
    }
    cv.notify_all();
  }

  std::size_t count() {
    std::scoped_lock lk(mu);
    return events.size();
  }

  bool wait_for(std::size_t target, std::chrono::milliseconds timeout) {
    std::unique_lock lk(mu);
    return cv.wait_for(lk, timeout, [&]() { return events.size() >= target; });
  }

  std::vector<PreviewEnvelopeReady> snapshot() {
    std::scoped_lock lk(mu);
    return events;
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

void print_summary(const CaptureSummary& s) {
  std::cout << "  capture_id=" << s.capture_id
            << " samples=" << s.metadata.num_samples
            << " rate_hz=" << std::fixed << std::setprecision(0)
            << s.metadata.sample_rate_hz
            << " t=[" << s.metadata.t_start_ns << ", " << s.metadata.t_end_ns
            << "]ns"
            << " dedup=" << (s.deduplicated ? "true" : "false")
            << " in_ram=" << (s.in_ram ? "true" : "false")
            << " persisted=" << (s.persisted ? "true" : "false") << '\n';
  for (const auto& a : s.analog_stats) {
    std::cout << "    Ch " << analog_channel_name(a.channel) << ": min="
              << std::fixed << std::setprecision(4) << a.min_v
              << "V max=" << a.max_v << "V mean=" << a.mean_v
              << "V clipped=" << (a.clipped ? "true" : "false") << '\n';
  }
  for (const auto& d : s.digital_summary) {
    std::cout << "    " << digital_port_name(d.port)
              << ": transitions=" << d.transition_count
              << " active_pin_mask=0x" << std::hex
              << static_cast<unsigned>(d.active_pin_mask) << std::dec << '\n';
  }
}

// Public-header-only analog clipping fault probe using a secondary ws::Bus
// responder that drives full-scale rail counts (+32512/-32512) into the
// zero-copy slab passed by AcquisitionSystem.
bool run_clipping_fault_probe(const std::filesystem::path& acq_cfg_path) {
  ws::Bus clip_bus;
  auto ep_res = clip_bus.create_endpoint(ws::EndpointConfig{
      .name = "clip_probe_hw",
      .queue_capacity = 16,
      .overflow_policy = ws::OverflowPolicy::Reject,
  });
  if (!ep_res.has_value()) {
    return false;
  }
  auto ep = std::move(*ep_res);
  auto h = clip_bus.register_request_handler<ExecuteBlockCapture>(
      ep, [](const ExecuteBlockCapture& req)
              -> HardwareResult<CapturedBlockMetadata> {
        const std::size_t n = req.target.analog[0].size();
        for (std::size_t i = 0; i < n; ++i) {
          req.target.analog[0][i] = (i % 2U == 0U) ? 32512 : -32512;
        }
        CapturedBlockMetadata meta;
        meta.captured_at_ns = 1'700'000'000'000'000'000ULL;
        meta.sample_rate_hz = 10'000'000.0;
        meta.sample_interval_ns = 100.0;
        meta.num_samples = n;
        meta.trigger_index = n / 4U;
        meta.t_start_ns = -static_cast<std::int64_t>((n / 4U) * 100U);
        meta.t_end_ns = static_cast<std::int64_t>((n - 1U - (n / 4U)) * 100U);
        meta.resolution_bits = FlexResBits::Bits12;
        meta.trigger_fired = true;
        meta.analog_scales[0] = HardwareChannelScale{
            .channel = AnalogChannelId::A,
            .volts_per_count = 2.0 / 32512.0,
            .offset_volts = 0.0,
            .range_mv = 2000,
            .probe_attenuation = ProbeAttenuation::X1,
            .coupling = Coupling::Dc,
            .clip_low = -32512,
            .clip_high = 32512,
        };
        meta.analog_scale_count = 1;
        meta.clipped_channels_mask = 1U;
        return meta;
      });
  if (!h.has_value() || !ep->start_worker().has_value()) {
    return false;
  }

  AcquisitionSystem clip_acq(clip_bus);
  if (!clip_acq.initialize(acq_cfg_path, R"({"persist_captures": false})")
           .has_value() ||
      !clip_acq.start().has_value()) {
    h->unsubscribe();
    (void)ep->stop_and_drain();
    return false;
  }

  auto cap = request_capture_sync(
      clip_bus, RequestCapture{.num_samples = 1024U, .persist = false},
      std::chrono::milliseconds{2000});
  bool clipped_ok = false;
  if (cap.has_value() && !cap->analog_stats.empty()) {
    std::cout << "[FAULT: Analog Clipping]\n";
    print_summary(*cap);
    auto env = clip_bus.send_request<AcquisitionResult<EnvelopePayload>>(
        GetCaptureEnvelope{
            .capture_id = cap->capture_id, .bins = 32U, .channels = {}},
        {}, std::chrono::milliseconds{2000});
    clipped_ok = cap->analog_stats[0].clipped && env.has_value() &&
                 env->has_value() && !(*env)->analog.empty() &&
                 (*env)->analog[0].clipped;
  }

  (void)clip_acq.stop();
  h->unsubscribe();
  (void)ep->stop_and_drain();
  return clipped_ok;
}

int fail(const std::string& msg) {
  std::cerr << "FAIL: " << msg << '\n';
  return 1;
}

bool run_preview_isolation_probe(ws::Bus& bus, AcquisitionSystem& acq_sys,
                                 PreviewTracker& previews) {
  const std::uint32_t ring_slabs = acq_sys.settings().capture_ring_slabs;
  std::vector<CaptureViewRef> pinned;
  pinned.reserve(ring_slabs);

  for (std::uint32_t i = 0; i < ring_slabs; ++i) {
    auto cap = request_capture_sync(bus, RequestCapture{.persist = false},
                                    std::chrono::milliseconds{5000});
    if (!cap.has_value()) {
      std::cerr << "  Pin setup capture " << i
                << " failed: " << format_capture_error(cap.error()) << '\n';
      return false;
    }
    auto view = bus.send_request<AcquisitionResult<CaptureViewRef>>(
        GetCaptureView{.capture_id = cap->capture_id}, {},
        std::chrono::milliseconds{2000});
    if (!view.has_value() || !view->has_value() || !(*view)->is_in_ram()) {
      std::cerr << "  Pin setup GetCaptureView " << i << " failed\n";
      return false;
    }
    pinned.push_back(std::move(**view));
  }

  // With all capture_ring_slabs pinned, another RequestCapture must fail fast
  // with native AcquisitionErrorCode::NoFreeSlab.
  auto blocked_cap = request_capture_sync(bus, RequestCapture{.persist = false},
                                          std::chrono::milliseconds{2000});
  if (blocked_cap.has_value() || blocked_cap.error().is_upstream_error() ||
      blocked_cap.error().error.code != AcquisitionErrorCode::NoFreeSlab) {
    std::cerr << "  Expected NoFreeSlab while all " << ring_slabs
              << " capture slabs are pinned\n";
    return false;
  }
  std::cout << "  Pinned all " << ring_slabs
            << " capture slabs -> RequestCapture rejected: "
            << format_capture_error(blocked_cap.error()) << '\n';

  // Isolated 2-slab preview pool must still serve single-frame and streaming
  // PreviewEnvelopeReady while every capture slab remains pinned.
  const std::size_t before_single = previews.count();
  auto single_prv = bus.send_request<AcquisitionResult<PreviewEnvelopeReady>>(
      CapturePreviewFrame{.bins = 64U}, {}, std::chrono::milliseconds{2000});
  if (!single_prv.has_value() || !single_prv->has_value() ||
      (*single_prv)->envelope.bin_count != 64U ||
      (*single_prv)->envelope.analog.empty() ||
      !previews.wait_for(before_single + 1U, std::chrono::milliseconds{2000})) {
    std::cerr << "  CapturePreviewFrame failed while capture slabs pinned\n";
    return false;
  }
  std::cout << "  CapturePreviewFrame OK while pinned: seq="
            << (*single_prv)->sequence
            << " bins=" << (*single_prv)->envelope.bin_count
            << " analog_series=" << (*single_prv)->envelope.analog.size()
            << '\n';

  const std::size_t before_stream = previews.count();
  auto start_res = bus.send_request<AcquisitionResult<void>>(
      StartPreviewStream{.target_fps = 30U, .bins = 64U}, {},
      std::chrono::milliseconds{2000});
  if (!start_res.has_value() || !start_res->has_value()) {
    std::cerr << "  StartPreviewStream failed\n";
    return false;
  }
  const bool got_stream =
      previews.wait_for(before_stream + 2U, std::chrono::milliseconds{2000});
  auto stop_res = bus.send_request<AcquisitionResult<void>>(
      StopPreviewStream{}, {}, std::chrono::milliseconds{2000});
  if (!got_stream || !stop_res.has_value() || !stop_res->has_value()) {
    std::cerr << "  StartPreviewStream / StopPreviewStream failed\n";
    return false;
  }
  const auto snap = previews.snapshot();
  const std::size_t delivered = snap.size() - before_stream;
  std::cout << "  StartPreviewStream OK while pinned: delivered=" << delivered
            << " seq=" << snap[before_stream].sequence << ".."
            << snap.back().sequence
            << " dropped=" << acq_sys.preview_frames_dropped() << '\n';

  // Unpinning capture slabs restores normal RequestCapture admission.
  pinned.clear();
  auto restored = request_capture_sync(bus, RequestCapture{.persist = false},
                                       std::chrono::milliseconds{5000});
  if (!restored.has_value()) {
    std::cerr << "  RequestCapture after unpin failed: "
              << format_capture_error(restored.error()) << '\n';
    return false;
  }
  std::cout << "  Unpinned capture slabs -> RequestCapture restored: "
            << restored->capture_id << '\n';
  return true;
}

int run_demo(ws::Bus& bus, ConfigSystem& cfg_sys, AcquisitionSystem& acq_sys,
             InspectionTracker& inspections, PreviewTracker& previews,
             const std::filesystem::path& acq_cfg_path) {
  std::cout << "=== Stage 1.2 Cold-Consumer Sandbox (--demo) ===\n";

  // 1. Mixed-signal MockDriver capture
  std::cout << "\n[1/8] Mixed-signal MockDriver capture (A, B, PORT0, PORT1)\n";
  auto cap1 = request_capture_sync(
      bus,
      RequestCapture{
          .config_override_json = kMixedSignalOverride,
          .request_id = std::string("demo-req-1"),
          .persist = true,
      },
      std::chrono::milliseconds{5000});
  if (!cap1.has_value()) {
    return fail("Initial mixed-signal RequestCapture failed");
  }
  print_summary(*cap1);
  const std::string first_id = cap1->capture_id;

  // 2. Viewport zoom & agent slice (+ AgentInspectionRecorded)
  std::cout << "\n[2/8] Zoomed GetCaptureEnvelope & GetCaptureSlice "
               "(is_agent_inspection=true)\n";
  const std::int64_t t0 = cap1->metadata.t_start_ns / 2;
  const std::int64_t t1 = cap1->metadata.t_end_ns / 2;
  auto slice = bus.send_request<AcquisitionResult<SliceResult>>(
      GetCaptureSlice{
          .request = SliceRequest{
              .capture_id = first_id,
              .t_start_ns = t0,
              .t_end_ns = t1,
              .bins = 64U,
              .channels = {"A", "PORT0"},
              .source_tool = "sandbox-demo",
              .is_agent_inspection = true,
              .include_transitions = true,
          }},
      {}, std::chrono::milliseconds{2000});
  if (!slice.has_value() || !slice->has_value() ||
      (*slice)->envelope.bin_count != 64U ||
      !inspections.wait_for(1, std::chrono::milliseconds{2000})) {
    return fail("GetCaptureSlice / AgentInspectionRecorded failed");
  }
  std::cout << "  Slice bins=" << (*slice)->envelope.bin_count
            << " analog_series=" << (*slice)->envelope.analog.size()
            << " digital_rle_transitions="
            << (*slice)->envelope.digital_rle.size()
            << " AgentInspectionRecorded=YES\n";

  // 3. request_id idempotency deduplication
  std::cout << "\n[3/8] request_id deduplication check\n";
  auto dedup = request_capture_sync(
      bus, RequestCapture{.request_id = std::string("demo-req-1")},
      std::chrono::milliseconds{2000});
  if (!dedup.has_value() || !dedup->deduplicated ||
      dedup->capture_id != first_id) {
    return fail("request_id deduplication failed");
  }
  std::cout << "  Deduplicated hit: capture_id=" << dedup->capture_id
            << " deduplicated=true\n";

  // 4. RAM eviction -> cold 64B-aligned mmap reload
  std::cout << "\n[4/8] RAM ring eviction -> cold 64B-aligned mmap reload\n";
  const std::uint32_t extra = acq_sys.settings().capture_ring_slabs + 1U;
  for (std::uint32_t i = 0; i < extra; ++i) {
    auto c = request_capture_sync(bus, RequestCapture{.persist = true},
                                  std::chrono::milliseconds{5000});
    if (!c.has_value()) {
      return fail("Eviction burst capture failed");
    }
  }
  if (!acq_sys.flush_persistence()) {
    return fail("flush_persistence timed out");
  }
  auto meta = bus.send_request<AcquisitionResult<CaptureSummary>>(
      GetCaptureMetadata{.capture_id = first_id}, {},
      std::chrono::milliseconds{2000});
  if (!meta.has_value() || !meta->has_value() || (*meta)->in_ram ||
      !(*meta)->persisted) {
    return fail("Expected first capture to be evicted from RAM and persisted");
  }
  auto cold_view = bus.send_request<AcquisitionResult<CaptureViewRef>>(
      GetCaptureView{.capture_id = first_id}, {},
      std::chrono::milliseconds{2000});
  if (!cold_view.has_value() || !cold_view->has_value() ||
      (*cold_view)->is_in_ram() ||
      (reinterpret_cast<std::uintptr_t>((*cold_view)->analog_span(0).data()) %
       kSlabAlignmentBytes) != 0U) {
    return fail("Cold 64B-aligned mmap reload failed");
  }
  std::cout << "  Cold mmap reload OK: capture_id=" << first_id
            << " in_ram=false persisted=true 64B-aligned=true\n";

  // 5. Raw .bin / .json stream export
  std::cout << "\n[5/8] OpenCaptureRawStream (.bin + .json sidecar)\n";
  auto bin_s = bus.send_request<AcquisitionResult<RawCaptureStreamInfo>>(
      OpenCaptureRawStream{.capture_id = first_id, .part = RawCapturePart::Bin},
      {}, std::chrono::milliseconds{2000});
  auto json_s = bus.send_request<AcquisitionResult<RawCaptureStreamInfo>>(
      OpenCaptureRawStream{.capture_id = first_id,
                           .part = RawCapturePart::Json},
      {}, std::chrono::milliseconds{2000});
  if (!bin_s.has_value() || !bin_s->has_value() || !json_s.has_value() ||
      !json_s->has_value()) {
    return fail("OpenCaptureRawStream failed");
  }
  auto magic = (*bin_s)->read_chunk(0U, 8U);
  auto sidecar = (*json_s)->read_chunk(0U, (*json_s)->total_bytes + 16U);
  if (!magic.has_value() || !sidecar.has_value() ||
      std::string_view(reinterpret_cast<const char*>(magic->data.data()),
                       magic->data.size()) != "SCOPBIN1") {
    return fail("Raw stream magic/sidecar validation failed");
  }
  std::cout << "  .bin bytes=" << (*bin_s)->total_bytes
            << " magic=SCOPBIN1 | .json bytes=" << (*json_s)->total_bytes
            << '\n';

  // 6. Stage 1.1 carry-forward: ConfigSystem live hot-reload -> AcquisitionSystem
  std::cout << "\n[6/8] Stage 1.1 carry-forward: ConfigSystem hot-reload\n";
  {
    std::ifstream in(acq_cfg_path);
    auto doc = nlohmann::json::parse(in);
    doc["values"]["default_envelope_bins"] = 512;
    std::ofstream out(acq_cfg_path, std::ios::trunc);
    out << doc.dump(2) << '\n';
  }
  if (cfg_sys.poll_watched_files() == 0U) {
    return fail("ConfigSystem::poll_watched_files missed edit");
  }
  (void)bus.send_request<AcquisitionResult<CaptureListResult>>(
      ListCaptures{}, {}, std::chrono::milliseconds{2000});
  if (acq_sys.settings().default_envelope_bins != 512U) {
    return fail("AcquisitionSystem hot-reload did not update default_envelope_bins");
  }
  std::cout << "  Hot-reloaded default_envelope_bins="
            << acq_sys.settings().default_envelope_bins << '\n';

  // 7. Fault triggers: analog clipping, InvalidCaptureId, SampleLimitExceeded,
  //    ManualLockActive
  std::cout << "\n[7/8] Fault triggers & formatted errors\n";
  if (!run_clipping_fault_probe(acq_cfg_path)) {
    return fail("Analog clipping fault probe failed");
  }

  auto bad_id = bus.send_request<AcquisitionResult<CaptureViewRef>>(
      GetCaptureView{.capture_id = "../etc/passwd"}, {},
      std::chrono::milliseconds{2000});
  if (!bad_id.has_value() || bad_id->has_value() ||
      bad_id->error().code != AcquisitionErrorCode::InvalidCaptureId) {
    return fail("Expected InvalidCaptureId on path traversal");
  }
  std::cout << "  [FAULT: InvalidCaptureId] "
            << format_acquisition_error(bad_id->error()) << '\n';

  auto over_limit = request_capture_sync(
      bus,
      RequestCapture{.num_samples =
                         acq_sys.settings().max_samples_per_capture + 1U},
      std::chrono::milliseconds{2000});
  if (over_limit.has_value() || over_limit.error().is_upstream_error() ||
      over_limit.error().error.code !=
          AcquisitionErrorCode::SampleLimitExceeded) {
    return fail("Expected native SampleLimitExceeded");
  }
  std::cout << "  [FAULT: SampleLimitExceeded] "
            << format_capture_error(over_limit.error()) << '\n';

  auto lock_res = bus.send_request<HardwareResult<LeaseOperationResult>>(
      AcquireLease{.holder_id = "sandbox-operator"}, {},
      std::chrono::milliseconds{2000});
  if (!lock_res.has_value() || !lock_res->has_value()) {
    return fail("AcquireLease failed");
  }
  auto locked_cap = request_capture_sync(bus, RequestCapture{.persist = false},
                                         std::chrono::milliseconds{2000});
  const bool saw_manual_lock =
      !locked_cap.has_value() && locked_cap.error().is_upstream_error() &&
      locked_cap.error().wire_domain() == "hardware" &&
      locked_cap.error().wire_code() == "ManualLockActive";
  (void)bus.send_request<HardwareResult<LeaseOperationResult>>(
      ForceReleaseLease{.reason = "demo cleanup"}, {},
      std::chrono::milliseconds{2000});
  if (!saw_manual_lock) {
    return fail("Expected ManualLockActive while Manual lease active");
  }
  const std::string formatted_lock = format_capture_error(locked_cap.error());
  if (formatted_lock.find("ManualLockActive") != 0U ||
      formatted_lock.find("ManualLockActive", 16U) != std::string::npos) {
    return fail("Unexpected duplicated prefix in format_capture_error: " +
                formatted_lock);
  }
  std::cout << "  [FAULT: ManualLockActive] " << formatted_lock << '\n';

  // 8. 2-slab PreviewEnvelopeReady pinned-capture isolation
  std::cout << "\n[8/8] 2-slab PreviewEnvelopeReady pinned-capture isolation\n";
  if (!run_preview_isolation_probe(bus, acq_sys, previews)) {
    return fail("2-slab PreviewEnvelopeReady pinned-capture isolation failed");
  }

  std::cout
      << "\nPASS: Stage 1.2 cold-consumer sandbox --demo verified all paths.\n";
  return 0;
}

int run_interactive(ws::Bus& bus, AcquisitionSystem& acq_sys,
                    PreviewTracker& previews,
                    const std::filesystem::path& acq_cfg_path) {
  std::cout << "=== Stage 1.2 Cold-Consumer Sandbox (--interactive) ===\n";
  bool manual_locked = false;
  std::string last_capture_id;

  auto print_menu = [&]() {
    std::cout
        << "\nMenu (manual_lock=" << (manual_locked ? "ON" : "OFF")
        << ", last_capture="
        << (last_capture_id.empty() ? "<none>" : last_capture_id) << "):\n"
        << "  1) Trigger mixed-signal capture\n"
        << "  2) Zoom / slice capture (custom t_start_ns, t_end_ns, bins)\n"
        << "  3) List captures (in_ram / persisted status)\n"
        << "  4) Inspect raw sidecar JSON & .bin magic\n"
        << "  5) Trigger fault: Analog clipping (clipped=true)\n"
        << "  6) Toggle Manual lease lock & test foreign capture\n"
        << "  7) Trigger fault: InvalidCaptureId (../etc/passwd)\n"
        << "  8) Trigger fault: SampleLimitExceeded\n"
        << "  9) Eviction burst (capture_ring_slabs + 2) & cold mmap check\n"
        << "  p) Probe 2-slab PreviewEnvelopeReady isolation (pin all capture slabs)\n"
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
      auto res = request_capture_sync(
          bus,
          RequestCapture{.config_override_json = kMixedSignalOverride,
                         .persist = true},
          std::chrono::milliseconds{5000});
      if (!res.has_value()) {
        std::cout << "  Error: " << format_capture_error(res.error()) << '\n';
      } else {
        last_capture_id = res->capture_id;
        (void)acq_sys.flush_persistence();
        auto refreshed = bus.send_request<AcquisitionResult<CaptureSummary>>(
            GetCaptureMetadata{.capture_id = last_capture_id}, {},
            std::chrono::milliseconds{2000});
        print_summary(
            (refreshed.has_value() && refreshed->has_value()) ? **refreshed
                                                              : *res);
      }
    } else if (choice == '2') {
      if (last_capture_id.empty()) {
        std::cout << "  No captures yet; select (1) first.\n";
        continue;
      }
      std::cout << "  Enter 't_start_ns t_end_ns bins' (or empty for full "
                   "range 64 bins): "
                << std::flush;
      std::string vline;
      std::optional<std::int64_t> ts;
      std::optional<std::int64_t> te;
      std::uint32_t bins = 64U;
      if (std::getline(std::cin, vline) && !vline.empty()) {
        std::istringstream iss(vline);
        std::int64_t a = 0;
        std::int64_t b = 0;
        std::uint32_t nb = 64U;
        if (iss >> a >> b >> nb) {
          ts = a;
          te = b;
          bins = nb;
        }
      }
      auto slice = bus.send_request<AcquisitionResult<SliceResult>>(
          GetCaptureSlice{
              .request = SliceRequest{
                  .capture_id = last_capture_id,
                  .t_start_ns = ts,
                  .t_end_ns = te,
                  .bins = bins,
                  .channels = {},
                  .source_tool = "sandbox-interactive",
                  .is_agent_inspection = true,
              }},
          {}, std::chrono::milliseconds{2000});
      if (!slice.has_value() || !slice->has_value()) {
        std::cout << "  Slice error: "
                  << (slice.has_value()
                          ? format_acquisition_error(slice->error())
                          : ws::format_bus_error(slice.error()))
                  << '\n';
      } else {
        std::cout << "  Slice OK: t=[" << (*slice)->envelope.t_start_ns << ", "
                  << (*slice)->envelope.t_end_ns
                  << "]ns bins=" << (*slice)->envelope.bin_count
                  << " analog=" << (*slice)->analog_stats.size()
                  << " digital_rle=" << (*slice)->envelope.digital_rle.size()
                  << '\n';
      }
    } else if (choice == '3') {
      auto list = bus.send_request<AcquisitionResult<CaptureListResult>>(
          ListCaptures{}, {}, std::chrono::milliseconds{2000});
      if (list.has_value() && list->has_value()) {
        std::cout << "  Total captures: " << (*list)->captures.size() << '\n';
        for (const auto& item : (*list)->captures) {
          std::cout << "    " << item.capture_id
                    << " samples=" << item.num_samples
                    << " in_ram=" << (item.in_ram ? "true" : "false")
                    << " persisted=" << (item.persisted ? "true" : "false")
                    << '\n';
        }
      }
    } else if (choice == '4') {
      if (last_capture_id.empty()) {
        std::cout << "  No captures yet; select (1) first.\n";
        continue;
      }
      auto bin_s = bus.send_request<AcquisitionResult<RawCaptureStreamInfo>>(
          OpenCaptureRawStream{.capture_id = last_capture_id,
                               .part = RawCapturePart::Bin},
          {}, std::chrono::milliseconds{2000});
      auto json_s = bus.send_request<AcquisitionResult<RawCaptureStreamInfo>>(
          OpenCaptureRawStream{.capture_id = last_capture_id,
                               .part = RawCapturePart::Json},
          {}, std::chrono::milliseconds{2000});
      if (bin_s.has_value() && bin_s->has_value() && json_s.has_value() &&
          json_s->has_value()) {
        auto hdr = (*bin_s)->read_chunk(0U, 8U);
        auto j = (*json_s)->read_chunk(0U, (*json_s)->total_bytes + 16U);
        if (hdr.has_value() && j.has_value()) {
          std::cout << "  .bin magic="
                    << std::string(hdr->data.begin(), hdr->data.end())
                    << " total_bytes=" << (*bin_s)->total_bytes << '\n';
          std::cout << "  .json sidecar:\n"
                    << std::string(j->data.begin(), j->data.end()) << '\n';
        }
      }
    } else if (choice == '5') {
      const bool ok = run_clipping_fault_probe(acq_cfg_path);
      std::cout << "  Clipping probe: " << (ok ? "PASS (clipped=true)" : "FAIL")
                << '\n';
    } else if (choice == '6') {
      if (!manual_locked) {
        auto r = bus.send_request<HardwareResult<LeaseOperationResult>>(
            AcquireLease{.holder_id = "interactive-reviewer"}, {},
            std::chrono::milliseconds{2000});
        manual_locked = r.has_value() && r->has_value();
        std::cout << "  Manual lock ACQUIRED. Testing foreign capture...\n";
        auto blocked = request_capture_sync(
            bus, RequestCapture{.persist = false},
            std::chrono::milliseconds{2000});
        if (!blocked.has_value()) {
          std::cout << "  Foreign capture rejected: "
                    << format_capture_error(blocked.error()) << '\n';
        }
      } else {
        (void)bus.send_request<HardwareResult<LeaseOperationResult>>(
            ForceReleaseLease{.reason = "interactive unlock"}, {},
            std::chrono::milliseconds{2000});
        manual_locked = false;
        std::cout << "  Manual lock RELEASED (Observe mode).\n";
      }
    } else if (choice == '7') {
      auto bad = bus.send_request<AcquisitionResult<CaptureViewRef>>(
          GetCaptureView{.capture_id = "../etc/passwd"}, {},
          std::chrono::milliseconds{2000});
      if (bad.has_value() && !bad->has_value()) {
        std::cout << "  Rejected: " << format_acquisition_error(bad->error())
                  << '\n';
      }
    } else if (choice == '8') {
      auto over = request_capture_sync(
          bus,
          RequestCapture{.num_samples =
                             acq_sys.settings().max_samples_per_capture + 1U},
          std::chrono::milliseconds{2000});
      if (!over.has_value()) {
        std::cout << "  Rejected: " << format_capture_error(over.error())
                  << '\n';
      }
    } else if (choice == '9') {
      const std::uint32_t count = acq_sys.settings().capture_ring_slabs + 2U;
      std::string oldest;
      for (std::uint32_t i = 0; i < count; ++i) {
        auto c = request_capture_sync(
            bus,
            RequestCapture{.config_override_json = kMixedSignalOverride,
                           .persist = true},
            std::chrono::milliseconds{5000});
        if (c.has_value()) {
          if (oldest.empty()) {
            oldest = c->capture_id;
          }
          last_capture_id = c->capture_id;
        }
      }
      (void)acq_sys.flush_persistence();
      auto v = bus.send_request<AcquisitionResult<CaptureViewRef>>(
          GetCaptureView{.capture_id = oldest}, {},
          std::chrono::milliseconds{2000});
      if (v.has_value() && v->has_value()) {
        std::cout << "  Burst complete (" << count << " captures). Oldest "
                  << oldest << " reloaded via cold mmap (in_ram="
                  << ((*v)->is_in_ram() ? "true" : "false") << ")\n";
      }
    } else if (choice == 'p' || choice == 'P') {
      const bool ok = run_preview_isolation_probe(bus, acq_sys, previews);
      std::cout << "  2-slab preview isolation probe: "
                << (ok ? "PASS" : "FAIL") << '\n';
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
  if (mode != "--demo" && mode != "--interactive") {
    std::cerr << "usage: stage_1_2_sandbox [--demo|--interactive]\n";
    return 2;
  }

  TempSandboxRoot sandbox_root;
  const auto acq_cfg_path =
      sandbox_root.root / "config/systems/acquisition.json";
  {
    std::ifstream in(acq_cfg_path);
    auto doc = nlohmann::json::parse(in);
    doc["values"]["max_samples_per_capture"] = 65536;
    doc["values"]["capture_ring_slabs"] = 4;
    doc["values"]["data_dir"] = (sandbox_root.root / "var/captures").string();
    doc["values"]["persist_captures"] = true;
    doc["values"]["default_envelope_bins"] = 256;
    std::ofstream out(acq_cfg_path, std::ios::trunc);
    out << doc.dump(2) << '\n';
  }

  ws::Bus bus;
  InspectionTracker inspections;
  PreviewTracker previews;
  auto obs_ep_res = bus.create_endpoint(ws::EndpointConfig{
      .name = "sandbox_observer",
      .queue_capacity = 64,
      .overflow_policy = ws::OverflowPolicy::DropOldest,
  });
  if (!obs_ep_res.has_value()) {
    return fail("create_endpoint failed");
  }
  auto obs_ep = std::move(*obs_ep_res);
  auto h_insp = bus.subscribe<AgentInspectionRecorded>(
      obs_ep, [&](const AgentInspectionRecorded& ev) {
        inspections.push(ev.inspection);
      });
  auto h_prv = bus.subscribe<PreviewEnvelopeReady>(
      obs_ep, [&](const PreviewEnvelopeReady& ev) { previews.push(ev); });
  if (!h_insp.has_value() || !h_prv.has_value() ||
      !obs_ep->start_worker().has_value()) {
    return fail("observer setup failed");
  }

  ConfigSystem cfg_sys(bus);
  auto manifest =
      cfg_sys.load_app_config(sandbox_root.root / "config/app.config.json");
  if (!manifest.has_value()) {
    return fail("load_app_config failed");
  }

  const auto& cfg_entry = manifest->systems.at("config");
  const auto& hw_entry = manifest->systems.at("hardware");
  const auto& acq_entry = manifest->systems.at("acquisition");

  if (!cfg_sys
           .initialize(cfg_entry.config_path,
                       cfg_sys.extract_system_overrides("config"))
           .has_value() ||
      !cfg_sys.start().has_value()) {
    return fail("ConfigSystem init/start failed");
  }

  HardwareSystem hw_sys(bus);
  if (!hw_sys
           .initialize(hw_entry.config_path,
                       cfg_sys.extract_system_overrides("hardware"))
           .has_value() ||
      !hw_sys.start().has_value()) {
    return fail("HardwareSystem init/start failed");
  }

  AcquisitionSystem acq_sys(bus);
  if (!acq_sys
           .initialize(acq_entry.config_path,
                       cfg_sys.extract_system_overrides("acquisition"))
           .has_value() ||
      !acq_sys.start().has_value()) {
    return fail("AcquisitionSystem init/start failed");
  }

  const int rc =
      (mode == "--demo")
          ? run_demo(bus, cfg_sys, acq_sys, inspections, previews, acq_cfg_path)
          : run_interactive(bus, acq_sys, previews, acq_cfg_path);

  (void)acq_sys.stop();
  (void)hw_sys.stop();
  (void)cfg_sys.stop();
  h_prv->unsubscribe();
  h_insp->unsubscribe();
  (void)obs_ep->stop_and_drain();
  return rc;
}
EOF

"${WS_ROOT:-$HOME/ws}/ws-workspaces/cpp23-web/run.sh" '
  set -euo pipefail
  cmake -S tmp/sandbox/stage_1_2 -B tmp/sandbox/stage_1_2/build -G Ninja
  cmake --build tmp/sandbox/stage_1_2/build
'
```

- [ ] Cold-consumer sandbox compiles cleanly under `-Wall -Wextra -Wpedantic -Werror` using ONLY public headers and built `.a` archives (zero `src/` include paths).

### 1.2 Run `--demo` Mode (Gate 4A Deterministic Walkthrough)

```bash
"${WS_ROOT:-$HOME/ws}/ws-workspaces/cpp23-web/run.sh" '
  set -euo pipefail
  ./tmp/sandbox/stage_1_2/build/stage_1_2_sandbox --demo
'
```

**Expected outcomes:**
- [ ] Mixed-signal `MockDriver` capture (`A`, `B`, `PORT0`, `PORT1`) prints non-zero `AnalogStats` and `DigitalPortSummary`.
- [ ] Zoomed `GetCaptureSlice` (`is_agent_inspection=true`) succeeds and triggers `AgentInspectionRecorded=YES`.
- [ ] Duplicate `request_id` returns the identical `capture_id` with `deduplicated=true`.
- [ ] RAM eviction burst (`capture_ring_slabs + 2` captures) evicts the earliest capture (`in_ram=false`, `persisted=true`) and reloads it via 64B-aligned cold `mmap`.
- [ ] `OpenCaptureRawStream` streams `.bin` (`SCOPBIN1`) and `.json` sidecar payloads cleanly.
- [ ] Stage `1.1` carry-forward: `ConfigSystem::poll_watched_files()` hot-reloads `default_envelope_bins=512` live into `AcquisitionSystem`.
- [ ] All 4 fault triggers produce clean `ws::format_error`-aligned formatted errors / flags (zero duplicated code prefix, e.g. `ManualLockActive: ... [hardware.lease_lock]` and `SampleLimitExceeded: ... [acquisition]`): analog clipping (`clipped=true`), `InvalidCaptureId` (`../etc/passwd`), `SampleLimitExceeded`, and `ManualLockActive`.
- [ ] `[8/8]` 2-slab `PreviewEnvelopeReady` pinned-capture isolation succeeds: pinning all `4` `capture_ring_slabs` causes `RequestCapture` to reject with `NoFreeSlab: ... [acquisition]`, while `CapturePreviewFrame` and `StartPreviewStream`/`StopPreviewStream` still deliver `PreviewEnvelopeReady` frames cleanly, and unpinning restores `RequestCapture`.
- [ ] Output ends with `PASS: Stage 1.2 cold-consumer sandbox --demo verified all paths.`

### 1.3 Run `--interactive` Mode (Gate 4B Hands-On Exploration)

```bash
"${WS_ROOT:-$HOME/ws}/ws-workspaces/cpp23-web/run.sh" '
  ./tmp/sandbox/stage_1_2/build/stage_1_2_sandbox --interactive
'
```

*(For non-TTY / scripted sanity check, pipe menu commands such as `printf "1\n2\n-50000 50000 32\n3\n4\n5\n6\n6\n7\n8\n9\np\n3\n0\n" | ...`.)*

**Expected outcomes:**
- [ ] Reviewer can interactively trigger captures, enter custom `[t_start_ns, t_end_ns]` + `bins` viewports, inspect `in_ram`/`persisted` capture listings, inspect `.json` sidecar + `.bin` magic, toggle `Manual` lease lock, inject clipping / traversal / sample-limit faults, probe 2-slab `PreviewEnvelopeReady` isolation (`p`), and exit cleanly via `0`.

### 1.4 Clean Up Temporary Sandbox

```bash
rm -rf tmp/sandbox/stage_1_2
```

- [ ] `tmp/sandbox/stage_1_2/` removed cleanly after Gate 4A / Gate 4B completion.

---

## 2. Include-Root & `CODEOWNERS` Protected-Core Verification

### 2.1 Verify `user_types.h` Exposes `acquisition_types.h` Without `include/system/` Leakage

```bash
mkdir -p tmp/sandbox/stage_1_2_inc

cat <<'EOF' > tmp/sandbox/stage_1_2_inc/user_only_ok.cpp
#include <user_types.h>

int main() {
  ws::systems::acquisition::CaptureSummary summary{};
  ws::systems::acquisition::CaptureViewRef view{};
  const auto err_name = ws::systems::acquisition::to_string(
      ws::systems::acquisition::AcquisitionErrorCode::NoFreeSlab);
  const auto cap_err = ws::systems::acquisition::CaptureError::from_acquisition(
      ws::make_error(ws::systems::acquisition::AcquisitionErrorCode::NoFreeSlab,
                     "No free capture slab", "acquisition"));
  const auto formatted =
      ws::systems::acquisition::format_capture_error(cap_err);
  const bool valid_id = ws::systems::acquisition::is_valid_capture_id("cap-1");
  const bool bad_id =
      ws::systems::acquisition::is_valid_capture_id("../escape");
  return (summary.in_ram && !view.valid() && !err_name.empty() &&
          !cap_err.is_upstream_error() && !formatted.empty() && valid_id &&
          !bad_id)
             ? 0
             : 1;
}
EOF

cat <<'EOF' > tmp/sandbox/stage_1_2_inc/user_only_fail_acq.cpp
#include <systems/acquisition/acquisition_system.h>
int main() { return 0; }
EOF

cat <<'EOF' > tmp/sandbox/stage_1_2_inc/user_only_fail_isystem.cpp
#include <isystem.h>
int main() { return 0; }
EOF

"${WS_ROOT:-$HOME/ws}/ws-workspaces/cpp23-web/run.sh" '
  set -euo pipefail
  g++ -std=c++23 -Wall -Wextra -Wpedantic -Werror -fsyntax-only \
      -I include/user \
      -I build/debug/generated/include/user \
      -isystem /ws/ws-libs/ws-error-cpp23/include \
      tmp/sandbox/stage_1_2_inc/user_only_ok.cpp
  echo "PASS: user_types.h exposes acquisition_types.h cleanly under user-only include root"

  if g++ -std=c++23 -fsyntax-only \
      -I include/user \
      -I build/debug/generated/include/user \
      -isystem /ws/ws-libs/ws-error-cpp23/include \
      tmp/sandbox/stage_1_2_inc/user_only_fail_acq.cpp 2>/dev/null; then
    echo "FAIL: user include root unexpectedly resolved acquisition_system.h" >&2
    exit 1
  else
    echo "PASS: user include root rejected <systems/acquisition/acquisition_system.h> as required"
  fi

  if g++ -std=c++23 -fsyntax-only \
      -I include/user \
      -I build/debug/generated/include/user \
      -isystem /ws/ws-libs/ws-error-cpp23/include \
      tmp/sandbox/stage_1_2_inc/user_only_fail_isystem.cpp 2>/dev/null; then
    echo "FAIL: user include root unexpectedly resolved <isystem.h>" >&2
    exit 1
  else
    echo "PASS: user include root rejected <isystem.h> as required"
  fi
'
rm -rf tmp/sandbox/stage_1_2_inc
```

- [ ] `user_only_ok.cpp` compiles cleanly under `-Wall -Wextra -Wpedantic -Werror` with only `scope_lab::user_headers`.
- [ ] `user_only_fail_acq.cpp` fails to resolve `<systems/acquisition/acquisition_system.h>` under user-only include paths.
- [ ] `user_only_fail_isystem.cpp` fails to resolve `<isystem.h>` under user-only include paths.

### 2.2 Verify System Isolation, Named Include Guards & `CODEOWNERS`

```bash
# 1. Confirm AcquisitionSystem never includes hardware_system.h or config_system.h
if grep -rnE "(hardware_system|config_system)\.h" \
     include/system/systems/acquisition \
     src/systems/acquisition \
     src/details/systems/acquisition; then
  echo "FAIL: AcquisitionSystem illegally included another system header" >&2
  exit 1
else
  echo "PASS: AcquisitionSystem only includes *_types.h (strict system isolation)"
fi

# 2. Confirm zero #pragma once in project headers
if grep -rn "#pragma once" include/ src/; then
  echo "FAIL: #pragma once found in project headers" >&2
  exit 1
else
  echo "PASS: zero #pragma once; named include guards enforced"
fi

# 3. Confirm CODEOWNERS protects all 3 exact systems/acquisition paths
for path in \
  "/include/system/systems/acquisition/" \
  "/src/systems/acquisition/" \
  "/src/details/systems/acquisition/"; do
  if ! grep -Fq "$path" CODEOWNERS; then
    echo "FAIL: CODEOWNERS missing protected path $path" >&2
    exit 1
  fi
done
echo "PASS: CODEOWNERS protects all 3 systems/acquisition paths"
```

- [ ] Zero `hardware_system.h` or `config_system.h` references across `systems/acquisition/` paths.
- [ ] Zero `#pragma once` occurrences across `include/` and `src/`.
- [ ] `CODEOWNERS` protects `/include/system/systems/acquisition/`, `/src/systems/acquisition/`, and `/src/details/systems/acquisition/`.

---

## 3. Gate 4B Sign-Off Criteria

- **Gate 4A (Cold-Consumer Testing Sub-Agent):**
  - [ ] All Section 0–2 checklist items verified (`--demo` + piped `--interactive` + include-root + `CODEOWNERS`), temporary sandboxes cleaned up, and report + Cold-Consumer Audit written to `tmp/handoff/gate4_stage_1_2.md`.
- **Gate 4B (Lead Sign-Off):**
  - [ ] Hands-on interactive review completed; Stage `1.2` (`AcquisitionSystem`) approved to proceed to Stage `1.3` (`AnalysisSystem` & Tier-1 Plugins).
