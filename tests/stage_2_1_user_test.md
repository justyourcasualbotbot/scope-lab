# Stage 2.1 Gate-4 User-Testing Checklist

- **Stage:** `2.1` — Portable OS Shims & `TransportSystem` (`ApiDispatcher`, `AuthMiddleware`, Binary `SCPF` WS Codec, Boost.Beast HTTP/HTTPS/WS, `0660` UDS)
- **Hardware Required:** `None (MockDriver / offline)`
- **Precondition:** Gates 1–3 (`debug`, `minimal`, `dev-asan`, `dev-tsan`, Clang 21 `clang-tidy`, `ws_encode_bench <= 10 ms`, `acquisition_bench`, and `scope_lab_transport_security_fuzz_test`) are already green. Per `docs/testing_spec.md` §9.2–§9.3, this checklist does **not** duplicate Gate-3 CI, lint, or unit/sanitizer test commands — every step below exercises real TCP/TLS/WebSocket/UDS wire protocols through a cold-consumer harness linked strictly against public headers and `.a` archives.
- **Execution Order:**
  - **Gate 4A (Cold-Consumer Testing Sub-Agent First Pass):** Executes Sections 0–6 strictly from public headers (`<isystem.h>`, `<user_types.h>`, `<systems/{config,hardware,acquisition,analysis,transport}/*_system.h>`), `config/`, `schemas/`, and `docs/api_projection.md` — with **zero `src/` inspection** — and records results + Cold-Consumer Audit in `tmp/handoff/gate4_stage_2_1.md`.
  - **Gate 4B (Lead Sign-Off):** Reviews Gate 4A's report, runs any desired interactive real-wire probes, and signs off Stage `2.1`.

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

# 4. Ensure public debug archives and generated user_types.h exist (builds only if missing)
if [ ! -f build/debug/src/systems/transport/libws-sys-transport.a ] || \
   [ ! -f build/debug/generated/include/user/user_types.h ]; then
  scripts/build.sh debug
fi

for a in \
  build/debug/src/systems/config/libws-sys-config.a \
  build/debug/src/systems/hardware/libws-sys-hardware.a \
  build/debug/src/systems/acquisition/libws-sys-acquisition.a \
  build/debug/src/systems/analysis/libws-sys-analysis.a \
  build/debug/src/systems/transport/libws-sys-transport.a \
  build/debug/src/details/systems/transport/libscope_lab_transport_core.a \
  build/debug/src/details/platform/libscope_lab_platform.a \
  build/debug/generated/include/user/user_types.h; do
  test -f "$a" && echo "OK: $a"
done
```

**Expected outcomes:**
- [ ] `WS_ROOT` resolves cleanly and `ws-workspaces-cpp23-web:latest` + `run.sh` are reachable.
- [ ] All five `build/debug` system archives (`libws-sys-{config,hardware,acquisition,analysis,transport}.a`), support archives, and `build/debug/generated/include/user/user_types.h` are present.

---

## 1. Build the Cold-Consumer Live-Transport Harness (`tmp/sandbox/stage_2_1/`)

This harness compiles **strictly** against public headers (`include/system`, `include/user`, and generated `user_types.h`) and built `.a` archives — with **zero `src/` include paths** — wiring all five systems (`ConfigSystem`, `HardwareSystem` [`MockDriver`], `AcquisitionSystem`, `AnalysisSystem`, `TransportSystem`) on one `ws::Bus` with disposable `data_dir`, `PORTMAP_HOME`, UDS socket, and self-signed TLS certs under `tmp/sandbox/stage_2_1/`.

```bash
rm -rf tmp/sandbox/stage_2_1
mkdir -p tmp/sandbox/stage_2_1/certs tmp/sandbox/stage_2_1/portmap_home

# Generate disposable self-signed TLS cert + key for LAN HTTPS/WSS checks
"$WS_ROOT/ws-workspaces/cpp23-web/run.sh" openssl req -x509 -newkey ec \
  -pkeyopt ec_paramgen_curve:prime256v1 -nodes \
  -keyout tmp/sandbox/stage_2_1/certs/server.key \
  -out tmp/sandbox/stage_2_1/certs/server.crt \
  -days 1 -subj "/CN=127.0.0.1" \
  -addext "subjectAltName=DNS:localhost,IP:127.0.0.1,IP:::1" >/dev/null &&
  test -s tmp/sandbox/stage_2_1/certs/server.crt &&
  test -s tmp/sandbox/stage_2_1/certs/server.key &&
  echo "OK TLS cert + key" || echo "FAIL: TLS certificate generation" >&2

cat <<'EOF' > tmp/sandbox/stage_2_1/CMakeLists.txt
cmake_minimum_required(VERSION 3.28)
project(stage_2_1_cold_consumer LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

get_filename_component(SCOPE_LAB_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
file(READ "${SCOPE_LAB_ROOT}/deps.json" DEPS_JSON)

find_package(nlohmann_json CONFIG REQUIRED)
find_package(OpenSSL REQUIRED)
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

add_executable(stage_2_1_harness harness.cpp)
# Public headers ONLY — zero src/ include paths
target_include_directories(stage_2_1_harness PRIVATE
  "${SCOPE_LAB_ROOT}/include/system"
  "${SCOPE_LAB_ROOT}/build/debug/generated/include/system"
  "${SCOPE_LAB_ROOT}/include/user"
  "${SCOPE_LAB_ROOT}/build/debug/generated/include/user"
)
target_link_libraries(stage_2_1_harness PRIVATE
  "${SCOPE_LAB_ROOT}/build/debug/src/systems/transport/libws-sys-transport.a"
  "${SCOPE_LAB_ROOT}/build/debug/src/details/systems/transport/libscope_lab_transport_core.a"
  "${SCOPE_LAB_ROOT}/build/debug/src/details/platform/libscope_lab_platform.a"
  "${SCOPE_LAB_ROOT}/build/debug/src/systems/analysis/libws-sys-analysis.a"
  "${SCOPE_LAB_ROOT}/build/debug/src/systems/acquisition/libws-sys-acquisition.a"
  "${SCOPE_LAB_ROOT}/build/debug/src/systems/hardware/libws-sys-hardware.a"
  "${SCOPE_LAB_ROOT}/build/debug/src/systems/config/libws-sys-config.a"
  ws::bus
  ws::config
  ws::error
  OpenSSL::SSL
  OpenSSL::Crypto
  nlohmann_json::nlohmann_json
  Threads::Threads
)
target_compile_options(stage_2_1_harness PRIVATE -Wall -Wextra -Wpedantic -Werror)
target_compile_definitions(stage_2_1_harness PRIVATE
  SCOPE_LAB_ROOT_DIR="${SCOPE_LAB_ROOT}"
)
EOF

cat <<'EOF' > tmp/sandbox/stage_2_1/harness.cpp
#include <isystem.h>
#include <systems/acquisition/acquisition_system.h>
#include <systems/analysis/analysis_system.h>
#include <systems/config/config_system.h>
#include <systems/hardware/hardware_system.h>
#include <systems/transport/transport_system.h>
#include <unistd.h>
#include <user_types.h>
#include <ws/bus/bus.h>

#include <atomic>
#include <chrono>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <string>
#include <thread>

namespace {

std::atomic<bool> g_stop{false};

void handle_signal(int) noexcept {
  g_stop.store(true, std::memory_order_release);
}

}  // namespace

int main(int argc, char** argv) {
  std::string mode = "local";
  std::filesystem::path run_dir;
  for (int i = 1; i + 1 < argc; i += 2) {
    const std::string arg = argv[i];
    if (arg == "--mode") {
      mode = argv[i + 1];
    } else if (arg == "--run-dir") {
      run_dir = argv[i + 1];
    }
  }
  if (run_dir.empty()) {
    std::cerr << "usage: stage_2_1_harness --mode <local|lan|cidr-deny|lan-no-token> --run-dir <dir>\n";
    return 2;
  }

  std::signal(SIGINT, &handle_signal);
  std::signal(SIGTERM, &handle_signal);

  const std::filesystem::path repo_root{SCOPE_LAB_ROOT_DIR};
  const std::filesystem::path cfg_dir = run_dir / "config";
  // Absolute: the daemon resolves a relative data_dir or ui_dist_dir from the
  // parent of the config directory, not from the working directory.
  const std::filesystem::path data_dir =
      std::filesystem::absolute(run_dir) / "captures";
  const std::filesystem::path uds_path = run_dir / "scoped.sock";
  const std::filesystem::path ui_dir =
      std::filesystem::absolute(run_dir) / "ui_dist";
  std::filesystem::remove_all(cfg_dir);
  std::filesystem::copy(repo_root / "config", cfg_dir,
                        std::filesystem::copy_options::recursive);
  std::filesystem::create_directories(data_dir);
  std::filesystem::create_directories(ui_dir);
  {
    std::ofstream idx(ui_dir / "index.html");
    idx << "<!doctype html><html><body>stage-2-1-ui</body></html>\n";
  }

  ws::Bus bus;
  ws::systems::config::ConfigSystem config_sys(bus);

  ws::systems::hardware::HardwareSystemOptions hw_opts;
  hw_opts.tier1_overrides_json = nlohmann::json{
      {"driver", "mock"},
      {"profiles_dir", (cfg_dir / "profiles").string()},
  }.dump();
  ws::systems::hardware::HardwareSystem hardware_sys(bus, std::move(hw_opts));

  ws::systems::acquisition::AcquisitionSystemOptions acq_opts;
  acq_opts.tier1_overrides_json = nlohmann::json{
      {"data_dir", data_dir.string()},
      {"capture_ring_slabs", 4},
      {"preview_slab_count", 2},
      {"preview_target_fps", 15},
      {"max_samples_per_capture", 65536},
  }.dump();
  ws::systems::acquisition::AcquisitionSystem acquisition_sys(bus, std::move(acq_opts));

  ws::systems::analysis::AnalysisSystem analysis_sys(bus);

  nlohmann::json tx_override{
      {"node_id", "stage21-sandbox"},
      {"bind_host", "127.0.0.1"},
      {"http_port", 0},
      {"uds_path", uds_path.string()},
      {"ui_dist_dir", ui_dir.string()},
  };
  ws::systems::transport::TransportSystemOptions tx_opts;
  tx_opts.enable_portmap = false;
  tx_opts.enable_tcp = true;
  tx_opts.enable_uds = true;

  if (mode == "local") {
    tx_override["mode"] = "local";
    tx_opts.auth_token_override = std::string("");
  } else if (mode == "lan") {
    const std::filesystem::path cert_dir = repo_root / "tmp/sandbox/stage_2_1/certs";
    tx_override["mode"] = "lan";
    tx_override["tls_enabled"] = true;
    tx_override["tls_cert_path"] = (cert_dir / "server.crt").string();
    tx_override["tls_key_path"] = (cert_dir / "server.key").string();
    tx_override["ws_ticket_ttl_s"] = 30;
    tx_override["allowed_origins"] = nlohmann::json::array({"https://127.0.0.1:20700"});
    tx_opts.auth_token_override = std::nullopt;  // reads SCOPED_API_TOKEN from env
  } else if (mode == "cidr-deny") {
    tx_override["mode"] = "local";
    tx_override["allowed_cidrs"] = nlohmann::json::array({"10.0.0.0/8"});
    tx_opts.auth_token_override = std::string("");
  } else if (mode == "lan-no-token") {
    tx_override["mode"] = "lan";
    tx_override["behind_tls_proxy"] = true;
    tx_opts.auth_token_override = std::string("");
  } else {
    std::cerr << "Unknown mode: " << mode << '\n';
    return 2;
  }
  tx_opts.tier1_overrides_json = tx_override.dump();
  ws::systems::transport::TransportSystem transport_sys(bus, std::move(tx_opts));

  if (auto r = config_sys.initialize(cfg_dir / "systems/config.json", "{}"); !r) {
    std::cerr << "Config init failed: " << ws::systems::format_system_error(r.error()) << '\n';
    return 1;
  }
  if (auto r = hardware_sys.initialize(cfg_dir / "systems/hardware.json", "{}"); !r) {
    std::cerr << "Hardware init failed: " << ws::systems::format_system_error(r.error()) << '\n';
    return 1;
  }
  if (auto r = acquisition_sys.initialize(cfg_dir / "systems/acquisition.json", "{}"); !r) {
    std::cerr << "Acquisition init failed: " << ws::systems::format_system_error(r.error()) << '\n';
    return 1;
  }
  if (auto r = analysis_sys.initialize(cfg_dir / "systems/analysis.json", "{}"); !r) {
    std::cerr << "Analysis init failed: " << ws::systems::format_system_error(r.error()) << '\n';
    return 1;
  }
  if (auto r = transport_sys.initialize(cfg_dir / "systems/transport.json", "{}"); !r) {
    std::cerr << "Transport init refused: " << ws::systems::format_system_error(r.error()) << '\n';
    return 1;
  }

  if (!config_sys.start() || !hardware_sys.start() ||
      !acquisition_sys.start() || !analysis_sys.start()) {
    std::cerr << "Core system start failed\n";
    return 1;
  }
  if (auto r = transport_sys.start(); !r) {
    std::cerr << "Transport start failed: " << ws::systems::format_system_error(r.error()) << '\n';
    return 1;
  }

  const auto ep = transport_sys.endpoint_info();
  {
    std::ofstream out(run_dir / "endpoints.json");
    out << nlohmann::json{
               {"pid", ::getpid()},
               {"http_port", ep.bound_http_port},
               {"tls_enabled", ep.tls_enabled},
               {"uds_path", ep.resolved_uds_path},
               {"data_dir", data_dir.string()},
           }
               .dump(2)
        << '\n';
  }
  std::cout << "READY mode=" << mode << " port=" << ep.bound_http_port
            << " uds=" << ep.resolved_uds_path << std::endl;

  while (!g_stop.load(std::memory_order_acquire)) {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }

  (void)transport_sys.stop();
  (void)analysis_sys.stop();
  (void)acquisition_sys.stop();
  (void)hardware_sys.stop();
  (void)config_sys.stop();
  if (auto r = bus.stop_and_drain(); !r) {
    std::cerr << "Bus drain failed: " << ws::format_bus_error(r.error()) << '\n';
    return 1;
  }
  return 0;
}
EOF

"$WS_ROOT/ws-workspaces/cpp23-web/run.sh" '
  set -euo pipefail
  cmake -S tmp/sandbox/stage_2_1 -B tmp/sandbox/stage_2_1/build -G Ninja &&
  cmake --build tmp/sandbox/stage_2_1/build
'
```

**Expected outcomes:**
- [ ] `stage_2_1_harness` compiles with **0 warnings** (`-Wall -Wextra -Wpedantic -Werror`) using public headers only (zero `src/` includes).
- [ ] Disposable self-signed TLS cert & key exist in `tmp/sandbox/stage_2_1/certs/`.

---

## 2. Live HTTP (`curl`) & `0660` UDS (`curl --unix-socket`) Parity

Start the cold-consumer harness in `local` mode inside `cpp23-web` and execute live HTTP + `0660` UDS checks:

```bash
"$WS_ROOT/ws-workspaces/cpp23-web/run.sh" '
  set -euo pipefail
  RUN_DIR="tmp/sandbox/stage_2_1/run_local"
  rm -rf "$RUN_DIR" && mkdir -p "$RUN_DIR"
  export PORTMAP_HOME="$(pwd)/tmp/sandbox/stage_2_1/portmap_home"

  ./tmp/sandbox/stage_2_1/build/stage_2_1_harness --mode local --run-dir "$RUN_DIR" >"$RUN_DIR/daemon.log" 2>&1 &
  DPID=$!
  trap "kill -TERM $DPID 2>/dev/null || true; wait $DPID 2>/dev/null || true" EXIT

  for _ in $(seq 1 50); do [ -f "$RUN_DIR/endpoints.json" ] && break; sleep 0.1; done
  PORT="$(python3 -c "import json; print(json.load(open(\"$RUN_DIR/endpoints.json\"))[\"http_port\"])")"
  SOCK="$(python3 -c "import json; print(json.load(open(\"$RUN_DIR/endpoints.json\"))[\"uds_path\"])")"
  echo "Live endpoints: http://127.0.0.1:$PORT  uds=$SOCK"

  echo "--- 2.1 HTTP GET /api/v1/status & /api/v1/capabilities ---"
  curl -sf "http://127.0.0.1:$PORT/api/v1/status" | python3 -c "
import json, sys
s = json.load(sys.stdin)
assert s[\"node_id\"] == \"stage21-sandbox\", s
assert s[\"transport_mode\"] == \"local\", s
assert s[\"auth_required\"] is False, s
print(\"OK status:\", s[\"node_id\"], s[\"transport_mode\"], s[\"hardware_state\"])
"
  curl -sf "http://127.0.0.1:$PORT/api/v1/capabilities" | python3 -c "
import json, sys
c = json.load(sys.stdin)
assert c[\"node_id\"] == \"stage21-sandbox\"
assert len(c[\"plugins\"]) == 3
print(\"OK capabilities:\", c[\"variant\"], [p[\"id\"] for p in c[\"plugins\"]])
"

  echo "--- 2.2 HTTP POST /api/v1/capture, POST /api/v1/analyze, GET /raw (bin + json) ---"
  CAP_ID="$(curl -sf -X POST "http://127.0.0.1:$PORT/api/v1/capture" \
    -H "Content-Type: application/json" \
    -d "{\"persist\":true,\"num_samples\":2048}" | python3 -c "import json,sys; print(json.load(sys.stdin)[\"capture_id\"])")"
  echo "Captured: $CAP_ID"

  curl -sf -X POST "http://127.0.0.1:$PORT/api/v1/analyze" \
    -H "Content-Type: application/json" \
    -d "{\"capture_id\":\"$CAP_ID\",\"plugin\":\"basic_voltage\",\"params\":{\"channel\":\"A\"}}" | python3 -c "
import json, sys
a = json.load(sys.stdin)
assert a[\"plugin\"] == \"basic_voltage\" and \"v_rms\" in a[\"measurements\"]
print(\"OK basic_voltage: v_rms=\", round(a[\"measurements\"][\"v_rms\"], 4))
"

  curl -sf "http://127.0.0.1:$PORT/api/v1/captures/$CAP_ID/raw?part=bin" -o "$RUN_DIR/dl.bin"
  curl -sf "http://127.0.0.1:$PORT/api/v1/captures/$CAP_ID/raw?part=json" -o "$RUN_DIR/dl.json"
  python3 -c "
import json, pathlib
b = pathlib.Path(\"$RUN_DIR/dl.bin\").read_bytes()
assert b[:8] == b\"SCOPBIN1\", b[:8]
j = json.loads(pathlib.Path(\"$RUN_DIR/dl.json\").read_text())
assert j[\"capture_id\"] == \"$CAP_ID\"
print(\"OK raw stream: SCOPBIN1\", len(b), \"bytes; sidecar capture_id=\", j[\"capture_id\"])
"

  echo "--- 2.3 UDS 0660 permissions & HTTP parity (status + lock/force-release) ---"
  MODE="$(stat -c %a "$SOCK")"
  test "$MODE" = "660" && echo "OK UDS mode: $MODE"
  curl -sf --unix-socket "$SOCK" "http://localhost/api/v1/status" | grep -q "\"node_id\":\"stage21-sandbox\"" && echo "OK UDS /api/v1/status"
  curl -sf --unix-socket "$SOCK" -X POST "http://localhost/api/v1/lock" \
    -H "Content-Type: application/json" -d "{\"action\":\"acquire\",\"holder_id\":\"operator-1\"}" | grep -q "\"mode\":\"manual\"" && echo "OK UDS lock acquire"
  curl -sf --unix-socket "$SOCK" "http://localhost/api/v1/lock" | python3 -c "
import json, sys, time
l = json.load(sys.stdin)
left = l[\"expires_at_ns\"] / 1e9 - time.time()
assert abs(left - l[\"remaining_s\"]) < 5, (left, l)
print(\"OK lease expires_at_ns is Unix time: expires in\", round(left), \"s\")
"
  HTTP_FR_CODE="$(curl -s -o "$RUN_DIR/http_fr.json" -w "%{http_code}" -X POST "http://127.0.0.1:$PORT/api/v1/lock/force-release" \
    -H "Content-Type: application/json" -d "{\"reason\":\"unauth http\"}")"
  test "$HTTP_FR_CODE" = "401" && grep -q "\"code\":\"Unauthorized\"" "$RUN_DIR/http_fr.json" && echo "OK HTTP unauth lock force-release rejected (401)"
  curl -sf --unix-socket "$SOCK" -X POST "http://localhost/api/v1/lock/force-release" \
    -H "Content-Type: application/json" -d "{\"reason\":\"uds recovery\"}" | grep -q "\"mode\":\"observe\"" && echo "OK UDS lock force-release"
'
```

**Expected outcomes:**
- [ ] `GET /api/v1/status` returns `node_id: "stage21-sandbox"`, `transport_mode: "local"`, `auth_required: false`.
- [ ] `GET /api/v1/capabilities` returns `variant: "5444DMSO"` and the 3 Tier-1 plugins (`basic_voltage`, `timing_edges`, `gpio_events`).
- [ ] `POST /api/v1/capture` + `POST /api/v1/analyze` (`basic_voltage`) succeed; `GET /api/v1/captures/{id}/raw?part=bin` begins with `SCOPBIN1` and `?part=json` matches `capture_id`.
- [ ] `stat -c %a` on the bound UDS socket prints `660`; `curl --unix-socket` achieves full parity for `/api/v1/status` and `/api/v1/lock/force-release`.
- [ ] While the lock is held, `expires_at_ns` is Unix time and agrees with `remaining_s`.

---

## 3. Live Real WebSocket (`/ws/stream` — `hello`, Binary `SCPF` Frames & JSON Events)

Uses Node 24's built-in `WebSocket` inside `cpp23-web` against the live `local` harness to verify `hello`, live binary **`SCPF`** v1 preview frames (exact magic, version, masks, scale records, and byte length), and bridged `capture.ready` + `agent.inspection_recorded` JSON events:

```bash
"$WS_ROOT/ws-workspaces/cpp23-web/run.sh" '
  set -euo pipefail
  RUN_DIR="tmp/sandbox/stage_2_1/run_ws"
  rm -rf "$RUN_DIR" && mkdir -p "$RUN_DIR"

  ./tmp/sandbox/stage_2_1/build/stage_2_1_harness --mode local --run-dir "$RUN_DIR" >"$RUN_DIR/daemon.log" 2>&1 &
  DPID=$!
  trap "kill -TERM $DPID 2>/dev/null || true; wait $DPID 2>/dev/null || true" EXIT

  for _ in $(seq 1 50); do [ -f "$RUN_DIR/endpoints.json" ] && break; sleep 0.1; done
  PORT="$(python3 -c "import json; print(json.load(open(\"$RUN_DIR/endpoints.json\"))[\"http_port\"])")"

  node -e "
const port = $PORT;
const ws = new WebSocket(\"ws://127.0.0.1:\" + port + \"/ws/stream\");
ws.binaryType = \"arraybuffer\";
let sawHello = false, sawBinary = false, sawCapture = false, sawInspection = false;

function popcount4(m) { return ((m&1)?1:0)+((m&2)?1:0)+((m&4)?1:0)+((m&8)?1:0); }

ws.addEventListener(\"open\", async () => {
  ws.send(JSON.stringify({ type: \"subscribe\", preview_enabled: true }));
  const capRes = await fetch(\"http://127.0.0.1:\" + port + \"/api/v1/capture\", {
    method: \"POST\",
    headers: { \"Content-Type\": \"application/json\" },
    body: JSON.stringify({ persist: false, num_samples: 1024 }),
  });
  const cap = await capRes.json();
  await fetch(\"http://127.0.0.1:\" + port + \"/api/v1/captures/\" + cap.capture_id + \"/envelope?bins=64&source=agent&source_tool=gate4-ws-check\");
});

ws.addEventListener(\"message\", (ev) => {
  if (typeof ev.data === \"string\") {
    const msg = JSON.parse(ev.data);
    if (msg.type === \"hello\") {
      if (msg.payload.node_id !== \"stage21-sandbox\" || msg.payload.transport_mode !== \"local\") process.exit(1);
      sawHello = true;
      console.log(\"OK WS hello:\", msg.payload.ws_client_id, msg.payload.contract_version);
    } else if (msg.type === \"capture.ready\") {
      sawCapture = true;
      console.log(\"OK WS capture.ready:\", msg.payload.capture_id);
    } else if (msg.type === \"agent.inspection_recorded\") {
      sawInspection = true;
      console.log(\"OK WS agent.inspection_recorded:\", msg.payload.source_tool);
    }
  } else {
    const dv = new DataView(ev.data);
    const magic = String.fromCharCode(dv.getUint8(0), dv.getUint8(1), dv.getUint8(2), dv.getUint8(3));
    const version = dv.getUint16(4, true);
    const frameKind = dv.getUint8(6);
    const analogMask = dv.getUint8(7);
    const digitalMask = dv.getUint16(8, true);
    const binCount = dv.getUint32(12, true);
    const na = popcount4(analogMask);
    const expected = 40 + 16 * na + 4 * na * binCount + (digitalMask !== 0 ? 6 * binCount : 0);
    if (magic !== \"SCPF\" || version !== 1 || frameKind !== 1 || ev.data.byteLength !== expected) {
      console.error(\"FAIL binary frame:\", { magic, version, frameKind, byteLength: ev.data.byteLength, expected });
      process.exit(1);
    }
    if (!sawBinary) {
      sawBinary = true;
      console.log(\"OK WS binary SCPF:\", { version, analogMask, digitalMask, binCount, bytes: ev.data.byteLength });
    }
  }
  if (sawHello && sawBinary && sawCapture && sawInspection) {
    ws.close();
    process.exit(0);
  }
});

setTimeout(() => {
  console.error(\"TIMEOUT waiting for WS events:\", { sawHello, sawBinary, sawCapture, sawInspection });
  process.exit(1);
}, 5000);
"
'
```

**Expected outcomes:**
- [ ] Node 24 WebSocket receives `hello` (`node_id: "stage21-sandbox"`, `contract_version: "0.1.0"`).
- [ ] Live binary **`SCPF`** preview frames validate magic `"SCPF"`, version `1`, `frame_kind == 1`, `analog_mask`, `digital_mask`, `bin_count`, and exact total byte length (`40 + 16*N_a + 4*N_a*B + (digital_mask ? 6*B : 0)`).
- [ ] Bridged JSON text events `capture.ready` and `agent.inspection_recorded` arrive on `/ws/stream`.

---

## 4. Live `lan` HTTPS/TLS + Bearer Auth + Single-Use `ws-ticket` Replay Rejection

```bash
"$WS_ROOT/ws-workspaces/cpp23-web/run.sh" '
  set -euo pipefail
  RUN_DIR="tmp/sandbox/stage_2_1/run_lan"
  rm -rf "$RUN_DIR" && mkdir -p "$RUN_DIR"
  export SCOPED_API_TOKEN="gate4-lan-secret-token"

  ./tmp/sandbox/stage_2_1/build/stage_2_1_harness --mode lan --run-dir "$RUN_DIR" >"$RUN_DIR/daemon.log" 2>&1 &
  DPID=$!
  trap "kill -TERM $DPID 2>/dev/null || true; wait $DPID 2>/dev/null || true" EXIT

  for _ in $(seq 1 50); do [ -f "$RUN_DIR/endpoints.json" ] && break; sleep 0.1; done
  PORT="$(python3 -c "import json; print(json.load(open(\"$RUN_DIR/endpoints.json\"))[\"http_port\"])")"

  echo "--- 4.1 Unauthenticated HTTPS -> 401 Unauthorized (severity: recoverable) ---"
  HTTP_CODE="$(curl -sk -o "$RUN_DIR/unauth.json" -w "%{http_code}" "https://127.0.0.1:$PORT/api/v1/status")"
  test "$HTTP_CODE" = "401"
  python3 -c "
import json
e = json.load(open(\"$RUN_DIR/unauth.json\"))
assert e[\"code\"] == \"Unauthorized\" and e[\"severity\"] == \"recoverable\", e
print(\"OK 401 unauth:\", e[\"code\"], e[\"severity\"])
"

  echo "--- 4.2 Bearer HTTPS POST /api/v1/auth/ws-ticket -> WSS once -> replay returns 401 InvalidWsTicket ---"
  TICKET="$(curl -skf -X POST "https://127.0.0.1:$PORT/api/v1/auth/ws-ticket" \
    -H "Authorization: Bearer $SCOPED_API_TOKEN" \
    -H "Content-Type: application/json" -d "{}" | python3 -c "import json,sys; print(json.load(sys.stdin)[\"ticket\"])")"
  echo "Issued 64-char ws-ticket (${#TICKET} chars)"

  NODE_TLS_REJECT_UNAUTHORIZED=0 node -e "
const ws = new WebSocket(\"wss://127.0.0.1:$PORT/ws/stream?ticket=$TICKET\");
ws.addEventListener(\"message\", (ev) => {
  const m = JSON.parse(ev.data);
  if (m.type !== \"hello\") process.exit(1);
  console.log(\"OK WSS first-use ticket hello:\", m.payload.ws_client_id);
  ws.close();
  process.exit(0);
});
setTimeout(() => process.exit(1), 4000);
"

  # Replay the exact same single-use ?ticket= over TLS -> must fail with HTTP 401 InvalidWsTicket
  REPLAY_CODE="$(curl -sk -o "$RUN_DIR/replay.json" -w "%{http_code}" \
    -H "Connection: Upgrade" -H "Upgrade: websocket" \
    -H "Sec-WebSocket-Version: 13" -H "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==" \
    "https://127.0.0.1:$PORT/ws/stream?ticket=$TICKET")"
  test "$REPLAY_CODE" = "401"
  python3 -c "
import json
e = json.load(open(\"$RUN_DIR/replay.json\"))
assert e[\"code\"] == \"InvalidWsTicket\" and e[\"severity\"] == \"recoverable\", e
print(\"OK 401 replay rejected:\", e[\"code\"], e[\"severity\"])
"
'
```

**Expected outcomes:**
- [ ] Unauthenticated `GET https://127.0.0.1:<port>/api/v1/status` returns HTTP `401` with `code: "Unauthorized"`, `severity: "recoverable"`.
- [ ] `POST /api/v1/auth/ws-ticket` with `Authorization: Bearer` returns a 64-char single-use ticket.
- [ ] Connecting to `wss://127.0.0.1:<port>/ws/stream?ticket=<ticket>` succeeds once and receives `hello`.
- [ ] Replaying the same `?ticket=` fails upgrade with HTTP `401` and `code: "InvalidWsTicket"`, `severity: "recoverable"`.

---

## 5. Live `403 ForbiddenOrigin` & `allowed_cidrs` Guardrails

```bash
"$WS_ROOT/ws-workspaces/cpp23-web/run.sh" '
  set -euo pipefail
  echo "--- 5.1 Disallowed Origin -> 403 ForbiddenOrigin ---"
  RUN_O="tmp/sandbox/stage_2_1/run_origin"
  rm -rf "$RUN_O" && mkdir -p "$RUN_O"
  ./tmp/sandbox/stage_2_1/build/stage_2_1_harness --mode local --run-dir "$RUN_O" >"$RUN_O/daemon.log" 2>&1 &
  DPID=$!
  for _ in $(seq 1 50); do [ -f "$RUN_O/endpoints.json" ] && break; sleep 0.1; done
  PORT="$(python3 -c "import json; print(json.load(open(\"$RUN_O/endpoints.json\"))[\"http_port\"])")"
  CODE="$(curl -s -o "$RUN_O/orig.json" -w "%{http_code}" -H "Origin: https://evil.example" "http://127.0.0.1:$PORT/api/v1/status")"
  BAD_BYTE="$(printf "\377")"
  CODE_RAW="$(curl -s -o "$RUN_O/raw.json" -w "%{http_code}" -H "Origin: http://$BAD_BYTE" \
    -H "Connection: Upgrade" -H "Upgrade: websocket" \
    -H "Sec-WebSocket-Version: 13" -H "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==" \
    "http://127.0.0.1:$PORT/ws/stream")" || true
  CODE_ALIVE="$(curl -s -o /dev/null -w "%{http_code}" "http://127.0.0.1:$PORT/api/v1/status")" || true
  kill -TERM "$DPID" 2>/dev/null || true; wait "$DPID" 2>/dev/null || true
  test "$CODE" = "403"
  grep -q "\"code\":\"ForbiddenOrigin\"" "$RUN_O/orig.json" && echo "OK 403 ForbiddenOrigin"
  test "$CODE_RAW" = "403" && python3 -c "import json; json.load(open(\"$RUN_O/raw.json\", encoding=\"utf-8\"))"
  test "$CODE_ALIVE" = "200" && echo "OK invalid UTF-8 Origin rejected with valid JSON; daemon still serving"

  echo "--- 5.2 Disallowed CIDR (allowed_cidrs=[\"10.0.0.0/8\"]) -> closed at once ---"
  RUN_C="tmp/sandbox/stage_2_1/run_cidr"
  rm -rf "$RUN_C" && mkdir -p "$RUN_C"
  ./tmp/sandbox/stage_2_1/build/stage_2_1_harness --mode cidr-deny --run-dir "$RUN_C" >"$RUN_C/daemon.log" 2>&1 &
  DPID=$!
  for _ in $(seq 1 50); do [ -f "$RUN_C/endpoints.json" ] && break; sleep 0.1; done
  PORT="$(python3 -c "import json; print(json.load(open(\"$RUN_C/endpoints.json\"))[\"http_port\"])")"
  CODE="$(curl -s -o /dev/null -w "%{http_code}" "http://127.0.0.1:$PORT/api/v1/status")" || true
  kill -TERM "$DPID" 2>/dev/null || true; wait "$DPID" 2>/dev/null || true
  test "$CODE" = "000" && grep -q "allowed_cidrs" "$RUN_C/daemon.log" && echo "OK closed without an answer, reason in the log"
'
```

**Expected outcomes:**
- [ ] Request with `Origin: https://evil.example` returns HTTP `403` (`code: "ForbiddenOrigin"`).
- [ ] A WebSocket upgrade whose `Origin` contains the invalid byte `0xFF` returns `403` with a valid JSON body, and the daemon keeps serving `/api/v1/status`.
- [ ] Request from loopback `127.0.0.1` against `allowed_cidrs: ["10.0.0.0/8"]` gets no answer (`curl` prints `000`), and `daemon.log` names `allowed_cidrs`.

---

## 6. Fail-Closed `lan` Refusal (Missing Token) & Full Cleanup

```bash
"$WS_ROOT/ws-workspaces/cpp23-web/run.sh" '
  set -euo pipefail
  RUN_F="tmp/sandbox/stage_2_1/run_failclosed"
  rm -rf "$RUN_F" && mkdir -p "$RUN_F"
  set +e
  OUT="$(./tmp/sandbox/stage_2_1/build/stage_2_1_harness --mode lan-no-token --run-dir "$RUN_F" 2>&1)"
  RC=$?
  set -e
  echo "$OUT"
  test "$RC" -ne 0
  echo "$OUT" | grep -q "InvalidTransportConfig"
  echo "OK lan fail-closed refused startup cleanly (exit $RC)"
'

# Clean up disposable sandbox artifacts
rm -rf tmp/sandbox/stage_2_1
test ! -e tmp/sandbox/stage_2_1 && echo "OK: tmp/sandbox/stage_2_1 cleaned up"
```

**Expected outcomes:**
- [ ] Starting `lan` mode without `SCOPED_API_TOKEN` exits non-zero immediately with `InvalidTransportConfig`.
- [ ] `tmp/sandbox/stage_2_1/` is removed cleanly, leaving `var/captures/` and host `~/.portmap/registry.json` untouched.
