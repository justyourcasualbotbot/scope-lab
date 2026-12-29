# scope-lab — Project Understanding

**Document:** Doc 2 (`docs/project_understanding.md`)
**Status:** Accepted (2026-12-11)
**Date:** 2026-12-11
**Project / Repository:** `scope-lab` (`justyourcasualbotbot/scope-lab`)
**Runtime Binaries:** daemon `scoped`, CLI `scope-cli` (with `scope` alias/symlink)
**Governing Spec Set (Doc 1):**
- 1a: `docs/base_tech_spec.md`
- 1b: `docs/cpp23_tech_spec.md`, `docs/typescript_tech_spec.md`
- 1c: `docs/system_architecture_spec.md`, `docs/web_ui_tech_spec.md`
**Companion Register:** `docs/services.md` (services, `portmap` allocations, runtime resource bindings)

---

## 1. Project Idea, Scope & Non-Goals

### 1.1 Purpose & Core Edge-Placement Rule
`scope-lab` is a lean, deterministic, performance-first C++23 Linux daemon (`scoped`) that owns exclusive USB access to a mixed-signal oscilloscope, exposes a token-efficient CLI (`scope-cli`) and a dual-communication UDS/HTTP/WebSocket API for local or remote AI coding agents, and serves a lightweight cross-OS browser UI.

- **Core architectural rule:** `scoped` (HAL + CoreEngine + Decimator + Plugins) **always runs on the host where the oscilloscope is physically plugged in**. Raw USB traffic and raw megapoint captures are **never** tunneled across networks during normal operation. Dual communication uses one compact HTTP + Binary WebSocket protocol across local, SSH reverse-tunnel, direct LAN/VPN, and future outbound-relay deployments:
  - **Agent → Scope Host:** `scope-cli` sends compact JSON config, capture, analyze, and slice commands.
  - **Scope Host → Agent & Browser UI:** `scoped` streams binary `int16_t` analog + digital RLE/envelope frames, `agent_inspection` overlays, `Observe/Manual` lock updates, and Agent Activity Log events in real time.
- **Primary users:**
  1. **Embedded firmware engineers** iterating on bring-up and debugging locally, over SSH tunnels, or over a trusted LAN/mesh VPN.
  2. **AI coding agents** running locally or on a remote agent server, automating capture, measurement, protocol decode, and fault isolation with compact, structured JSON outputs.
- **Primary signal workload:** Embedded firmware bring-up and debugging — ADC/power rails, Timers/PWM, 16-pin GPIO event monitoring, SPI, UART, and CAN.

### 1.2 Initial Target Hardware & Reference Documentation
- **Initial hardware:** PicoScope 5444D MSO (`libps5000a`, `PICO_VARIANT_INFO = "5444DMSO"`):
  - 4 analog channels (200 MHz bandwidth; FlexRes 8/12/14/15/16-bit resolution; 512 MS buffer @ 8-bit, 256 MS @ >= 12-bit).
  - 16 MSO digital channels (`PORT0`: `D0..D7`, `PORT1`: `D8..D15`).
  - Built-in AWG (hardware presence reported in `/api/v1/capabilities`; waveform generation control deferred to post-MVP).
- **Hardware abstraction & profiles:** Vendor-agnostic `IOscilloscope` HAL with auto-selected static device profiles (shipping only `config/profiles/ps5444d_mso.json` initially), intersected with live SDK queries on open. Live hardware profile selection is read-only; unknown hardware variants fall back to safe SDK-queried defaults with `profile_matched: false`. An always-buildable deterministic `MockDriver` supports `--profile <variant>` for offline development, benchmarks, and CI.
- **Shared reference documents (`$WS_ROOT/ws-docs/`):** The PicoScope 5000A Series Programmer's Guide PDF is tracked by reference in `$WS_ROOT/ws-docs/` (recorded as pending in `$WS_ROOT/ws-docs/TO_COLLECT.md` until added; never copied into this repository).

### 1.3 Safety, Operational & Network Guardrails
Because `scope-lab` operates unmodified off-the-shelf USB test instrumentation (`base_tech_spec.md` §13), operational, security, and data-integrity guardrails are enforced in the daemon:
- **Mandatory capture timeouts:** Every capture carries a bounded `timeout_ms` (default `5000` ms, hard ceiling `60000` ms) enforced by the hardware worker watchdog so an armed trigger cannot wedge the daemon or an agent session.
- **Memory & sample ceilings:** `max_samples_per_capture` (`4,000,000` default) is enforced before arming; all capture buffers are pre-allocated at startup in a fixed `SlabPool` with zero dynamic allocation on acquisition or decimation hot paths.
- **Probe attenuation clarity:** Each analog channel carries a user-declared probe attenuation (`1x`, `10x`, `100x`). Software scales reported volts accordingly, echoes the active attenuation in every capture metadata header, and displays a visible attenuation badge in the browser UI so a mismatched physical probe setting is immediately obvious.
- **Exclusive USB ownership & signal-safe shutdown:** Exactly one `HardwareWorker` thread touches the USB driver. OS signals (`SIGINT`/`SIGTERM`) only signal a portable platform wakeup primitive (`src/details/platform/`); shutdown drains cleanly on the worker thread and never calls `CloseUnit` inside a signal handler. Runtime `release_hardware` / `acquire_hardware` (`CloseUnit` / `OpenUnit`) enables clean handoff to PicoScope 7 without stopping the daemon.
- **Strict filesystem confinement:** Persisted captures write only inside the configured `data_dir` (`var/captures` default). Any HTTP/UDS request containing `/` or `..` in a capture identifier is rejected with `400 Bad Request`.
- **Fail-closed network binding (`local` default; hardened `lan`):** `transport.mode = "local"` binds strictly to `127.0.0.1:20700` + `0660` UDS with `Host`/`Origin` validation. `transport.mode = "lan"` **refuses to start** unless `SCOPED_API_TOKEN` (`Authorization: Bearer <token>`) is configured AND either native TLS (`boost::asio::ssl` / OpenSSL) is enabled or `behind_tls_proxy: true` is explicitly acknowledged, with optional `allowed_cidrs` filtering.

### 1.4 Explicit Exclusions (Out of Scope for MVP Phases 0–5)
- Continuous disk streaming (`start_stream` / `/log/start`), AWG waveform output control, `fft_spectrum`, `decode_i2c`, `decode_lin`, and additional non-5444D oscilloscope profiles (deferred to post-MVP backlog PRs).
- Outbound WSS relay server/client implementation (`transport.mode = "relay_client"`) — Day-1 seams (`ApiDispatcher`, `AuthMiddleware`, `node_id`) are built in Phase 2, while the relay client/hub itself is deferred to post-MVP hardening (Phase 6+).
- PicoScope 7 UI feature parity (only the Tier 1 MVP waveform, ruler, digital lane, protocol annotation, and agent-inspection UI is in scope).
- Multi-user accounts / RBAC / OAuth login (authentication is single operator Bearer token `SCOPED_API_TOKEN` when enabled in `lan` or optional `local` mode).
- Upfront extraction of new external `ws-base-libs` repositories (the 5 internal universal candidates remain cleanly decoupled CMake targets until explicitly approved for extraction).
- Custom MCU firmware or custom PCB hardware.

---

## 2. Accepted Stack (Mandatory Discussion Record)

Ratified from `docs/spec_selection.md` §4 in Round 1, completed with UI framework/styling in Round 2, and amended with OpenSSL TLS + `@tanstack/solid-virtual` (`base_tech_spec.md` §2):

| Concern | Accepted Choice | Alternatives Considered | Recorded Objections & Rationale |
|---|---|---|---|
| **Backend / Daemon / CLI** | C++23 + CMake 4.5.1 + Ninja 1.13.2 (`g++` 15.2.0 primary; `clang++` 21.1.8 `clang-tidy`/`clang-format` + CI cross-check) | Fixed by project requirements | Aligns with `cpp23_tech_spec.md` and `$WS_ROOT/ws-workspaces/cpp23-web`. |
| **Server / Transport & TLS** | Embedded **Boost.Asio + Boost.Beast 1.90.0** + **OpenSSL** (`boost::asio::ssl`) directly inside `scoped` (UDS + loopback HTTP/WS + optional LAN HTTPS/WSS or explicit `behind_tls_proxy: true`) | (B) Mandatory external reverse proxy (Caddy); (C) alternative C++ HTTP/WS library | Zero external proxy required for `local`, SSH reverse tunnels, or native-TLS `lan` while still permitting `behind_tls_proxy: true` opt-in; both `libboost-dev` and `libssl-dev` are preinstalled in `cpp23-web`. |
| **Browser UI Language & Build** | **TypeScript 5.9.3** (strict ESM) + **Vite 8.4** + **`uPlot` 1.6** + **`pnpm` 12.25** + **Node 24 LTS** + **Biome 2.6** + **Vitest 5.1** + **Playwright 1.65** (aligned with `lift-lab` versions) | (B) Plain JS/HTML/CSS with no build step | Closes the language-spec layer, enables typed binary WS parsing and schema-generated wire types, reuses `ws-error-typescript` and `cpp23-web`, and aligns toolchain versions with `lift-lab`. |
| **Browser UI Framework, State & Virtualization** | **SolidJS** + **`@solidjs/router`** + **Tailwind CSS v4** (CSS custom-property tokens) + **`@tanstack/solid-virtual`** wrapping imperative `uPlot` + HTML5 Canvas digital lanes | (B) React 19 + TanStack Router/Zustand (`lift-lab`); (C) Framework-free TS; (D) `@tanstack/solid-query`; CSS Modules | SolidJS fine-grained reactivity avoids vdom overhead in a 30–60 FPS stream console; `@tanstack/solid-virtual` cleanly virtualizes 1,000-row activity logs & 10,000-row decode tables; TanStack Query is intentionally skipped because `scope-lab` uses a single WebSocket-first projection registry (`web_ui_tech_spec.md` §8.5) rather than a REST SWR cache. |
| **Containerization / Workspace** | **Hybrid:** `$WS_ROOT/ws-workspaces/cpp23-web` for all offline C++23 builds, ASan/UBSan/TSan, benchmarks, UI builds, and Playwright E2E; **host-native** `/opt/picoscope` (`libps5000a` + udev + `RPATH`) for Phase 4 physical hardware | (B) Pure host-native; (C) Custom USB-passthrough container extending `cpp23-web` | Keeps offline CI and local builds reproducible without premature PicoSDK container coupling before hardware bring-up. |
| **Port Management** | **`portmap`** (`justyourcasualbotbot/ops-toolkit`) via `scripts/portmap.sh` with persistent claims: `scope-lab-api` = `127.0.0.1:20700`, `scope-lab-dev-ui` = `127.0.0.1:20710` | (B) Reserve `8080`; (C) Leave unassigned | Prevents host port collisions across multi-project agent sessions; enforced by `scripts/portmap.sh` lifecycle contract (`docs/services.md`). |

---

## 3. System Architecture & Decomposition

### 3.1 High-Level Topology & Multi-Mode Dual Communication
`scoped` is a single C++23 process composed of **five Stage-1 in-process systems** wired through `ws-bus-cpp23`, wrapped by the four-artifact C++23 App layer (`include/user/user_api.h`, generated `user_types.h`, `src/app/app_api.cpp`, `app/main.cpp`). `scope-cli` is a thin standalone C++23 client under `cli/`. The browser client under `ui/` is strictly an external client of `TransportSystem`'s API projection.

```text
┌────────────────────────────────────┐   ┌──────────────────────────────────────┐
│ scope-cli (local OR remote server) │   │ Browser UI (ui/ -> ui/dist/)         │
│ --unix / --url / cli.json profiles │   │ SolidJS + Tailwind v4 + uPlot        │
│ Priority 1: Local / SSH -R tunnel  │   │ Priority 1: Local / SSH -L/-R tunnel │
│ Priority 2: Direct LAN (HTTPS+tok) │   │ Priority 2: LAN HTTPS (mem token +   │
│ Priority 3: Future Relay Hub       │   │             ws-ticket)               │
└─────────────────┬──────────────────┘   └──────────────────┬───────────────────┘
                  └────────────────────┬────────────────────┘
                                       ▼
┌───────────────────────────────────────────────────────────────────────────────┐
│ scoped — ALWAYS ON USB SCOPE HOST (app/main.cpp -> user_api.h -> app_api)     │
│                                                                               │
│  ┌─────────────────────────────────────────────────────────────────────────┐  │
│  │ TransportSystem: Listeners (UDS / HTTP / HTTPS) ─► AuthMiddleware       │  │
│  │                  ─► Transport-Agnostic ApiDispatcher (HTTP + WS fanout) │  │
│  │                  (Future Priority 3: Outbound WSS RelayClient plugs in) │  │
│  └───────────────────────────────────┬─────────────────────────────────────┘  │
│                                      ▼                                        │
│  ┌─────────────────────────────────────────────────────────────────────────┐  │
│  │                        ws-bus-cpp23 (In-Process)                        │  │
│  └───┬────────────────┬──────────────────┬─────────────────┬───────────────┘  │
│      ▼                ▼                  ▼                 ▼                  │
│ ┌─────────┐    ┌────────────┐     ┌──────────────┐   ┌──────────┐             │
│ │ config  │    │  hardware  │     │ acquisition  │   │ analysis │             │
│ │ System  │    │  System    │     │   System     │   │  System  │             │
│ │         │    │ [PROTECTED]│     │ [PROTECTED]  │   │          │             │
│ │3-tier + │    │IOscillosc. │     │SlabPool (64B)│   │2-level   │             │
│ │ui.json  │    │DeviceProf. │     │CaptureStore  │   │PluginReg │             │
│ │hot-diff │    │Mock / Pico │     │SIMD Decimator│   │Tier 1 &  │             │
│ │         │    │HW Worker   │     │Digital RLE   │   │Tier 1.5  │             │
│ │         │    │LeaseLock   │     │LogicSource   │   │plugins   │             │
│ │         │    │            │     │request_id    │   │          │             │
│ └─────────┘    └────────────┘     └──────────────┘   └──────────┘             │
│                                                                               │
│  Portable OS Shims: src/details/platform/ (Linux impl: signal/eventfd, UDS)   │
└───────────────────────────────────────────────────────────────────────────────┘
```

- **Zero-copy hot path:** Because `hardware`, `acquisition`, and `analysis` are Stage-1 in-process systems, `AcquisitionSystem` passes a pre-allocated, 64-byte-aligned `SlabHandle` inside `ExecuteBlockCapture` to `HardwareSystem` and passes read-only slab views (`CaptureViewRef`) to `AnalysisSystem`. Zero dynamic allocations occur on acquisition, decimation, or analysis hot paths.
- **Protected core ownership:** `CODEOWNERS` protects `include/system/systems/hardware/`, `src/systems/hardware/`, `src/details/systems/hardware/`, `include/system/systems/acquisition/`, `src/systems/acquisition/`, and `src/details/systems/acquisition/`.
- **Four Day-1 architectural seams (built in Phase 2):**
  1. **Transport-agnostic `ApiDispatcher`:** Decouples all `/api/v1/*` request routing and `/ws/stream` fan-out from socket listeners so UDS, SSH-forwarded TCP/UDS, LAN HTTPS, and a future outbound WSS relay feed the exact same dispatcher with zero endpoint duplication.
  2. **Pluggable `AuthMiddleware` & `node_id`:** Configurable `node_id` returned in `/api/v1/status` and `/api/v1/capabilities`; Bearer token middleware (`SCOPED_API_TOKEN`, off by default on `0660` UDS, optional on `local` HTTP/WS, mandatory on `lan`), single-use 30 s `POST /api/v1/auth/ws-ticket` for browser WebSockets, and optional `allowed_cidrs` peer filtering.
  3. **Link-drop & retry resilience:** Optional `request_id` on `POST /api/v1/capture` backed by a bounded idempotency cache in `AcquisitionSystem` (re-attaching or returning the cached result on flaky-link retry instead of re-arming hardware), WS ping/pong heartbeats + browser auto-reconnect/re-snapshot, and strict watchdog + `manual_lock_idle_timeout_s` + `ws_disconnect_grace_s` cleanup.
  4. **Portable OS shim layer (`src/details/platform/`):** Isolates Linux-specific primitives (signal/`eventfd` wakeup, UDS `0660` permissions, runtime dir resolution) under `src/details/platform/linux/` so `src/systems/` and `src/plugins/` remain portable C++23 for potential future non-Linux field hosts (e.g., macOS).

### 3.2 User-Selectable Transport Modes (`transport.mode`)

| Priority & Mode | Phase | Binding & Security Posture | Primary Workflow |
|---|---|---|---|
| **1 — `local`** *(default)* | Phase 2 (Day 1) | `127.0.0.1:20700` + `0660` UDS (`/run/scoped/scoped.sock`); `Host`/`Origin` validation; Bearer auth optional on HTTP/WS, off on UDS | Local machine OR **scope host SSHs into remote agent server** via reverse TCP (`ssh -R 127.0.0.1:20700:127.0.0.1:20700 user@server`) or reverse UDS (`ssh -o StreamLocalBindUnlink=yes -R /tmp/scoped.sock:/run/scoped/scoped.sock user@server`). Browser accesses UI via `ssh -L` or reverse tunnel. |
| **2 — `lan`** | Phase 2 seams; Phase 3 full browser + TLS verification | Configurable LAN/VPN bind address (e.g., `0.0.0.0:20700` or interface IP). **Refuses to start** unless `SCOPED_API_TOKEN` is set **AND** either native OpenSSL TLS (`tls_cert_path` + `tls_key_path`) is enabled or `behind_tls_proxy: true` is explicitly acknowledged. Supports `allowed_cidrs` + `Host`/`Origin` allowlists. | Scope host and agent server/browser share a local router subnet or WireGuard/Tailscale mesh VPN (`192.168.1.0/24`, `100.64.0.0/10`). |
| **3 — `relay_client`** | Post-MVP (Phase 6+, seam only in Phases 0–5) | Outbound `wss://` (port 443) with mTLS/Bearer auth to a thin remote hub, registering `node_id` and multiplexing `/api/v1/*` and `/ws/stream` directly into `ApiDispatcher`. | NAT/firewall-proof field-to-cloud deployments where SSH tunnels and VPNs are unavailable. |

### 3.3 System Specifications

#### 3.3.1 `config` (`ConfigSystem`)
- **Responsibility:** Owns the three-tier configuration hierarchy (`config/app.config.json`, `config/systems/*.json`, `config/user.config.json`) via `ws-config-cpp23`, plus file-watching for `config/ui.json`. Computes leaf-level diffs on reload and publishes `ConfigChanged` events; never interprets or validates domain semantics.
- **Public types (`include/system/systems/config/config_types.h`):** `ConfigFieldDiff`, `ConfigReloadRequested`, `ConfigChanged`, `ConfigRejected`, `ConfigRequiresRestart`, `UiConfigSnapshot`, `ConfigError` (aliased from `ws-config-cpp23`).
- **Commands accepted:** `ReloadConfig`, `GetUiConfig`.
- **Events published:** `ConfigLoaded`, `ConfigChanged`, `ConfigRejected`, `UiConfigUpdated`.
- **Config (`config/systems/config.json`):** `watch_enabled` (`true`, hot-swappable), `watch_poll_ms` (`500`, hot-swappable), `ui_config_path` (`"config/ui.json"`, `requires_restart: true`). No user overrides.

#### 3.3.2 `hardware` (`HardwareSystem` — Protected)
- **Responsibility:** Owns exclusive oscilloscope access behind `IOscilloscope`, device profile loading (`config/profiles/ps5444d_mso.json`) intersected with live SDK capability queries, the single-owner `std::stop_token` `HardwareWorker` thread with watchdog aborts, Observe/Manual `LeaseLock` arbitration, and runtime USB `release_hardware`/`acquire_hardware` handoff.
- **Drivers:**
  - `MockDriver` (always built): deterministic mixed-signal generator (sine/square/PWM/ADC rails + synthetic 16-pin GPIO/SPI/UART/CAN bit patterns), supports `--profile <variant>` (default `"5444DMSO"`), fault injection (trigger timeout, clipping, disconnect).
  - `PicoDriver` (opt-in `-DSCOPED_DRIVER_PICO=ON`, Phase 4): wraps `libps5000a` (`/opt/picoscope`), enforces read-only auto-profile selection, handles unknown variants with `profile_matched: false`.
- **Control arbitration (`LeaseLock`):**
  - Default **`Observe`**: browser hardware controls read-only; agent captures cleanly pause live preview, execute block capture, and resume preview.
  - **`Manual`**: browser holds exclusive write lease; agent mutating commands fail fast with `HardwareErrorCode::ManualLockActive` (`409 Conflict`).
  - Automatic expiry after `manual_lock_idle_timeout_s` (`300` s) of inactivity or `ws_disconnect_grace_s` (`15` s) after lock-holding browser WS disconnect, plus explicit admin release (`lock release-admin`).
- **Public types (`include/system/systems/hardware/hardware_types.h`):** `ChannelId`, `DigitalPortId`, `ProbeAttenuation` (`X1`, `X10`, `X100`), `TriggerConfig`, `ChannelConfig`, `AcquisitionConfig`, `DeviceCapabilities`, `HardwareState` (`Disconnected`, `Released`, `Idle`, `Previewing`, `Capturing`, `Error`), `ControlMode` (`Observe`, `Manual`), `LeaseStatus`, `HardwareStatusSnapshot`, `HardwareErrorCode`, `HardwareError`.
- **Commands accepted:** `GetHardwareStatus`, `GetCapabilities`, `ValidateHardwareConfig`, `ApplyHardwareConfig`, `ExecuteBlockCapture`, `ExecutePreviewCapture`, `AbortCapture`, `AcquireLease`, `ReleaseLease`, `ForceReleaseLease`, `ReleaseHardware`, `AcquireHardware`.
- **Events published:** `HardwareStatusChanged`, `CapabilitiesUpdated`, `HardwareConfigApplied`, `BlockCaptureCompleted`, `BlockCaptureFailed`, `LeaseChanged`, `HardwareReleased`, `HardwareAcquired`.
- **Config (`config/systems/hardware.json`):** `driver` (`"mock"` | `"pico"`, `user_override: true`, `requires_restart: true`), `mock_profile` (`"5444DMSO"`, `user_override: true`, `requires_restart: true`), `mock_motion` (`false`, `user_override: true`, `requires_restart: true`), `profiles_dir` (`"config/profiles"`, `requires_restart: true`), `capture_timeout_default_ms` (`5000`, `user_override: true`, hot-swappable), `capture_timeout_max_ms` (`60000`, hot-swappable), `manual_lock_idle_timeout_s` (`300`, `user_override: true`, hot-swappable), `ws_disconnect_grace_s` (`15`, hot-swappable).

#### 3.3.3 `acquisition` (`AcquisitionSystem` — Protected)
- **Responsibility:** Owns all high-throughput sample memory, decimation, compression, viewport slicing, capture idempotency, and persistence:
  - **`SlabPool`:** Pre-allocated, 64-byte-aligned mixed-signal SoA (`int16_t` analog + `int16_t` digital `PORT0`/`PORT1`). Strictly isolated **2 ping-pong preview slabs** + **8 capture ring slabs** (`4,000,000` samples default ≈ 48 MB/slab × 10 ≈ **480 MB**; CI config `262,144` × `2 + 4` ≈ **19 MB**).
  - **Raw storage + metadata:** Native `int16_t` counts + `ChannelScale` + `SampleMetadata`.
  - **Analog SIMD decimator + fused stats:** Single-pass `int16_t` min/max envelope decimation fusing `min_v`, `max_v`, `mean_v`, and `clipped`.
  - **Digital compressor:** RLE transition lists (`[timestamp_ns, bitmask]`) for agents; per-bin `(low_mask, high_mask, toggle_mask)` envelopes for browser streaming.
  - **Viewport re-decimation & slicing:** Arbitrary `[t_start_ns, t_end_ns]` re-decimation from RAM or `mmap`ed disk captures. Honest min/max downsampling for `slice`; publishes `AgentInspectionRecorded`.
  - **Idempotent capture deduplication:** Bounded TTL cache (`64` entries / `300` s TTL) keyed by optional caller-supplied `request_id` on `RequestCapture` so flaky SSH/LAN/WAN retries attach to an in-flight capture or return the cached `CaptureSummary` instead of double-arming hardware.
  - **`CaptureStore`:** RAM-first ring buffer + async background persistence queue writing `<capture_id>.bin` + `<capture_id>.json` inside confined `data_dir` (`var/captures`). Supports safe streaming read for `GET /api/v1/captures/<id>/raw`.
  - **`LogicSource`:** Zero-copy unified digital view over hardware `D0..D15` pins or analog/math channel + software Schmitt threshold `(v_low, v_high)`.
- **Public types (`include/system/systems/acquisition/acquisition_types.h`):** `CaptureId`, `SlabHandle`, `ChannelScale`, `SampleMetadata`, `AnalogStats`, `AnalogEnvelopeBin`, `DigitalEnvelopeBin`, `DigitalTransition`, `CaptureSummary`, `EnvelopePayload`, `SliceRequest`, `SliceResult`, `LogicSourceSpec`, `AgentInspectionEvent`, `AcquisitionErrorCode`, `AcquisitionError`.
- **Commands accepted:** `RequestCapture` (inline config override for that capture only, optional `expected_config_revision`, optional `request_id`), `CancelQueuedCapture` (withdraws a capture that has not started), `CancelCapture` (cancels a queued or running capture by `request_id`), `GetCaptureEnvelope`, `GetCaptureSlice`, `ListCaptures`, `GetCaptureMetadata`, `OpenCaptureRawStream`, `CapturePreviewFrame`, `StartPreviewStream`, `StopPreviewStream`.
- **Events published:** `CaptureReady`, `CapturePersisted`, `CaptureFailed`, `PreviewEnvelopeReady`, `AgentInspectionRecorded`.
- **Config (`config/systems/acquisition.json`):** `max_samples_per_capture` (`4000000`, `user_override: true`, `requires_restart: true`), `preview_slab_count` (`2`, `requires_restart: true`), `capture_ring_slabs` (`8`, `requires_restart: true`), `data_dir` (`"var/captures"`, `user_override: true`, `requires_restart: true`), `persist_captures` (`true`, `user_override: true`, hot-swappable), `capture_storage_limit_mb` (`10240`, `user_override: true`, hot-swappable; the oldest persisted captures are deleted beyond it, `0` = unlimited), `preview_target_fps` (`30`, `user_override: true`, hot-swappable), `default_envelope_bins` (`1200`, hot-swappable), `request_id_cache_size` (`64`, `requires_restart: true`), `request_id_ttl_s` (`300`, hot-swappable).

#### 3.3.4 `analysis` (`AnalysisSystem`)
- **Responsibility:** Owns the two-level opt-in `PluginRegistry` (CMake `option(SCOPED_PLUGIN_<NAME>)` + `configure_file()` generated `register_builtin_plugins()` + runtime `enabled_plugins`), reusable on-demand `float` scratch arena, and pure-function stateless interfaces (`IMeasurementPlugin`, `IMathPlugin`, `IDecoderPlugin`).
- **Tier 1 plugins (Phase 1):** `basic_voltage`, `timing_edges` (including 2-ch `delta_t_ns`), `gpio_events`.
- **Tier 1.5 plugins (Phase 5):** `diff_channel`, `decode_uart`, `decode_spi`, `decode_can`.
- **Public types (`include/system/systems/analysis/analysis_types.h`):** `PluginKind`, `PluginDescriptor`, `AnalyzeRequest`, `MeasurementResult`, `DecodedPacket`, `AnalyzeResult`, `AnalysisErrorCode`, `AnalysisError`.
- **Commands accepted:** `ListPlugins`, `RunAnalysis`.
- **Events published:** `AnalysisCompleted`, `AnalysisFailed`.
- **Config (`config/systems/analysis.json`):** `enabled_plugins` (`user_override: true`, hot-swappable), `max_decoded_frames_per_call` (`10000`, `user_override: true`, hot-swappable).

#### 3.3.5 `transport` (`TransportSystem`)
- **Responsibility:** Single external touchpoint of `scoped`. Houses the transport-agnostic `ApiDispatcher`, pluggable `AuthMiddleware` (Bearer token + 30 s single-use `ws-ticket` + `allowed_cidrs` + `Host`/`Origin` validation), and Boost.Asio + Boost.Beast listeners:
  - HTTP/HTTPS REST `/api/v1/*` + `/api/v1/ui-config` + static `ui/dist/` serving (SPA fallback to `index.html`).
  - WebSocket `/ws/stream` carrying JSON events + binary `int16_t` envelopes, 1-slot drop-oldest preview mailbox per client, and WS ping/pong heartbeats (`ws_heartbeat_interval_s = 15`, `ws_heartbeat_timeout_s = 30`).
  - Local `0660` UDS speaking the identical `/api/v1/*` framing into `ApiDispatcher`.
  - Configurable `node_id` surfaced in `/api/v1/status` and `/api/v1/capabilities`.
  - Mandatory `scripts/portmap.sh` lifecycle integration (`docs/services.md`).
- **Public types (`include/system/systems/transport/transport_types.h`):** `TransportMode` (`Local`, `Lan`, `RelayClient`), `TransportEndpointInfo`, `ClientConnectionSummary`, `TransportErrorCode`, `TransportError`.
- **Events published:** `TransportStarted`, `TransportClientDisconnected`.
- **Config (`config/systems/transport.json`):**
  - `node_id` (default hostname, `user_override: true`, `requires_restart: true`)
  - `mode` (`"local"` | `"lan"` | `"relay_client"`, default `"local"`, `user_override: true`, `requires_restart: true`)
  - `bind_host` (`"127.0.0.1"`, `user_override: true`, `requires_restart: true`)
  - `http_port` (`20700`, `user_override: true`, `requires_restart: true`)
  - `uds_path` (`"/run/scoped/scoped.sock"`, `user_override: true`, `requires_restart: true`), `uds_mode` (`"0660"`, `requires_restart: true`)
  - `tls_enabled` (`false`, `user_override: true`, `requires_restart: true`), `tls_cert_path` (`""`, `user_override: true`, `requires_restart: true`), `tls_key_path` (`""`, `user_override: true`, `requires_restart: true`), `behind_tls_proxy` (`false`, `user_override: true`, `requires_restart: true`)
  - `auth_token_env` (`"SCOPED_API_TOKEN"`, `requires_restart: true`), `ws_ticket_ttl_s` (`30`, hot-swappable)
  - `allowed_cidrs` (`[]` in `local`; optional CIDRs e.g. `["192.168.1.0/24","100.64.0.0/10"]` in `lan`, `user_override: true`, hot-swappable)
  - `allowed_origins` (`["http://127.0.0.1:20700","http://localhost:20700","http://127.0.0.1:20710","http://localhost:20710"]`, `user_override: true`, hot-swappable)
  - `ws_heartbeat_interval_s` (`15`, hot-swappable), `ws_heartbeat_timeout_s` (`30`, hot-swappable)
  - `ui_dist_dir` (`"ui/dist"`, `user_override: true`, `requires_restart: true`), `max_request_body_bytes` (`1048576`, hot-swappable)

### 3.4 Per-System Deployment, Concurrency, Serialization & Bus Specifics
Answers `system_architecture_spec.md` §2.5, §5.7, and §5.8:

| System | Target Stage | Concurrency / Threading | Inbound Queue Depth | Overflow Policy | Priority | Bus Payload Serialization |
|---|---|---|---|---|---|---|
| `config` | Stage 1 (in-process) | Dedicated low-rate watcher timer on `config` worker | 32 | Drop-oldest | Low | JSON-safe owning structs |
| `hardware` | Stage 1 (in-process) | Single-owner `std::stop_token` `HardwareWorker` thread + watchdog timer | 64 | Reject-new (`HardwareErrorCode::QueueFull`) | High | Stage-1 zero-copy `SlabHandle` allowed; status/config JSON-safe |
| `acquisition` | Stage 1 (in-process) | `acquisition` worker + 1 async background `CaptureStore` persistence thread | 64 (commands); 1-slot preview handoff | Commands: reject-new; Preview: drop-oldest | High | Stage-1 zero-copy `SlabHandle` / `CaptureViewRef`; summaries/envelopes JSON-safe or binary |
| `analysis` | Stage 1 (in-process) | Dedicated `analysis` worker thread | 32 | Reject-new (`AnalysisErrorCode::QueueFull`) | Normal | Stage-1 `CaptureViewRef` input; JSON-safe owning output |
| `transport` | Stage 1 (in-process) | Single-threaded Boost.Asio `io_context` event loop | 128 (control events); 1-slot preview mailbox per WS client | Control: drop-oldest + degraded health; Preview mailbox: drop-oldest | Normal | Strictly JSON-safe owning structs + binary `int16_t` WS frame header |

---

## 4. Runtime Guardrails, Configuration & Services Contract

### 4.1 Default Ceilings, Timeouts & Paths

| Parameter | Default (Production) | CI / Sanitizer Test Config | Notes |
|---|---|---|---|
| `max_samples_per_capture` | `4,000,000` (4 MS, ~48 MB/slab) | `262,144` (256 kS, ~3.1 MB/slab) | Hard cap enforced pre-arm |
| `preview_slab_count` + `capture_ring_slabs` | `2 + 8` (~480 MB pre-allocated) | `2 + 4` (~19 MB pre-allocated) | Strictly isolated pools; 64B-aligned SoA |
| `capture_timeout_default_ms` | `5000` ms | `2000` ms | Applied when caller omits `timeout_ms` |
| `capture_timeout_max_ms` | `60000` ms | `10000` ms | Requests above max rejected (`400`) |
| `manual_lock_idle_timeout_s` | `300` s | `5` s | Auto-reverts `Manual` -> `Observe` |
| `ws_disconnect_grace_s` | `15` s | `2` s | Grace window on lock-holder WS drop |
| `ws_heartbeat_interval_s` / `timeout_s` | `15` s / `30` s | `2` s / `5` s | Detects half-open SSH/LAN links cleanly |
| `data_dir` | `var/captures` | `tmp/test_captures` | Overridable via config or `SCOPED_DATA_DIR`; `/` & `..` rejected |
| Default UDS path | `/run/scoped/scoped.sock` (`0660`) | `$XDG_RUNTIME_DIR/scoped/scoped.sock` or `/tmp/scoped-<uid>/scoped.sock` | Automatic fallback when `/run/scoped` is not writable |

### 4.2 Three-Tier Configuration Files
- **Tier 0:** Compiled defaults inside each system's config parser.
- **Tier 1:** `config/app.config.json`, `config/systems/{config,hardware,acquisition,analysis,transport}.json`, `config/profiles/ps5444d_mso.json`, and `config/ui.json`.
- **Tier 2:** `config/user.config.json` (whitelisted `user_override: true` fields only; non-whitelisted fields fail loud and abort startup or reject hot-reload).

### 4.3 `portmap` Lifecycle Contract (`docs/services.md`)
- Wrapper installed at `scripts/portmap.sh` (never vendoring `portmap.py`).
- Persistent claims: `scope-lab-api` (`127.0.0.1:20700`) and `scope-lab-dev-ui` (`127.0.0.1:20710`).
- Startup claims before bind (`./scripts/portmap.sh claim --app <app> --port <N> --pid $$ --no-prompt`); collision (exit `1`/`2`) is fatal; missing `portmap` (exit `3`) warns loudly on stderr and continues; clean/error shutdown releases (`./scripts/portmap.sh release --app <app>`).
- Automated tests exercising `portmap.sh` isolate `$PORTMAP_HOME` inside `mktemp -d`.

---

## 5. Error-Code Catalog

Realizes `system_architecture_spec.md` §6.3 and `web_ui_tech_spec.md` §6.3. Every code lives in its owning system's `<name>_types.h` (or base lib) alongside its `Error<Code>` alias and is projected to the wire as `{ "code", "message", "source", "correlation_id", "severity" }`.

### 5.1 Lifecycle & App Errors (`AppErrorCode`, `SystemErrorCode`, `ConfigErrorCode`)

| Code Set & Value | HTTP | Severity | Meaning | Typical Recovery |
|---|---|---|---|---|
| `AppErrorCode::InvalidArgument` | — | Fatal | Unknown, repeated, or incomplete command-line flag | See `scoped --help` |
| `AppErrorCode::ConfigNotFound` | — | Fatal | `config/app.config.json` missing | Fix config path argument or restore default config |
| `AppErrorCode::ConfigInvalid` | — | Fatal | Top-level app config malformed | Fix JSON syntax/schema and restart `scoped` |
| `AppErrorCode::SystemInitFailed` | — | Fatal | One or more systems failed `initialize()` | Inspect `message`/`source` in startup log; fix offending system config |
| `AppErrorCode::SystemStartFailed` / `SystemStopFailed` | — | Fatal | A system failed `start()` or `stop()` (for example, port or socket in use) | Inspect the named system in `message` |
| `AppErrorCode::AlreadyRunning` / `NotRunning` | — | Fatal | Invalid app lifecycle transition | Programmer/caller lifecycle check |
| `SystemErrorCode::InitFailed` / `StartFailed` / `StopFailed` / `InvalidState` | — | Fatal | Universal `ISystem` lifecycle failure | Inspect `source` and system log |
| `ConfigErrorCode::*` *(aliased from `ws-config-cpp23`)* | — | Recoverable / Fatal | Missing file, schema mismatch, or non-whitelisted `user_override` field, at startup (fatal) or on hot reload (`config.rejected` event) | Fix offending field named in `message` |

### 5.2 `HardwareErrorCode` (`include/system/systems/hardware/hardware_types.h`)

| Code | HTTP | Severity | Meaning | Typical Recovery |
|---|---|---|---|---|
| `DeviceNotFound` | `503` | Degraded | No matching USB oscilloscope detected | Connect PicoScope 5444D MSO or run with `--driver mock` |
| `DeviceBusy` | `503` | Degraded | USB handle claimed by another process (e.g., PicoScope 7) | Close PicoScope 7, then call `/api/v1/hardware/acquire` |
| `HardwareReleased` | `409` | Degraded | Hardware intentionally released via `release_hardware` | Call `/api/v1/hardware/acquire` when ready |
| `DriverError` | `502` | Degraded | Underlying SDK (`libps5000a`) returned an unexpected error | Inspect SDK code in `message`; re-acquire hardware if persistent |
| `ManualLockActive` | `409` | Recoverable | Browser holds exclusive `Manual` write lease | Wait for user to switch to `Observe`, wait for idle timeout, or use admin release |
| `LeaseNotOwned` | `403` | Recoverable | Caller tried to release/renew a lease owned by another session | Refresh status snapshot; do not mutate foreign lease |
| `ConfigInvalid` | `400` | Recoverable | Requested channel/timebase/trigger exceeds hardware capabilities | Call `/api/v1/capabilities` or `config --check` (`?dry_run=true`) |
| `ConfigRevisionMismatch` | `409` | Recoverable | `expected_config_revision` does not match active revision | Re-read `/api/v1/config` and retry with updated revision |
| `CaptureTimeout` | `504` | Recoverable | Trigger did not fire within `timeout_ms`; watchdog aborted. Not `408`, which browsers answer by sending the request again | Check trigger source/threshold/auto-trigger or raise `timeout_ms` |
| `CaptureAborted` | `499` | Recoverable | Capture cancelled by shutdown, `release_hardware`, or caller cancel | Re-issue capture once hardware is idle |
| `ProfileLoadFailed` | `500` | Degraded | Profile JSON malformed or unreadable | Fix `config/profiles/*.json`; live hardware falls back with `profile_matched: false` |
| `QueueFull` | `503` | Recoverable | Hardware command queue saturated | Back off and retry with a fresh correlation id |

### 5.3 `AcquisitionErrorCode` (`include/system/systems/acquisition/acquisition_types.h`)

| Code | HTTP | Severity | Meaning | Typical Recovery |
|---|---|---|---|---|
| `SampleLimitExceeded` | `400` | Recoverable | Requested samples exceed `max_samples_per_capture` | Reduce duration or sample rate, or raise server ceiling |
| `TimeoutOutOfRange` | `400` | Recoverable | `timeout_ms` missing, `<= 0`, or `> capture_timeout_max_ms` | Supply `timeout_ms` within `(0, capture_timeout_max_ms]` |
| `NoFreeSlab` | `503` | Recoverable | All capture slabs currently pinned by in-flight operations | Retry shortly once pending analysis/persistence finishes |
| `CaptureNotFound` | `404` | Recoverable | `capture_id` not in RAM ring buffer or `data_dir` | Query recent captures or re-capture |
| `InvalidCaptureId` | `400` | Recoverable | `capture_id` contains disallowed characters (`/`, `..`, null) | Pass a valid daemon-issued capture id |
| `InvalidViewport` | `400` | Recoverable | `t_start_ns >= t_end_ns` or invalid `bins` count | Fix viewport bounds and retry |
| `InvalidChannel` | `400` | Recoverable | Referenced analog/digital channel is disabled or out of range | Check capture metadata for enabled channels |
| `PersistenceFailed` | `500` | Degraded | Disk write to `data_dir` failed (RAM copy remains valid) | Check disk space/permissions on `data_dir` |
| `QueueFull` | `503` | Recoverable | Acquisition queue saturated | Back off and retry |

### 5.4 `AnalysisErrorCode` (`include/system/systems/analysis/analysis_types.h`)

| Code | HTTP | Severity | Meaning | Typical Recovery |
|---|---|---|---|---|
| `PluginNotFound` | `404` | Recoverable | Requested plugin ID is not compiled into `scoped` | Query `/api/v1/capabilities` or rebuild with `-DSCOPED_PLUGIN_<NAME>=ON` |
| `PluginDisabled` | `403` | Recoverable | Plugin is compiled in but excluded by runtime `enabled_plugins` | Enable plugin in `config/systems/analysis.json` |
| `InvalidPluginParams` | `400` | Recoverable | Plugin parameters missing or invalid | Fix parameter object per plugin schema in `/api/v1/capabilities` |
| `MissingInputChannel` | `400` | Recoverable | Required analog/digital channel absent from target capture | Re-capture with required channels enabled |
| `PluginExecutionFailed` | `500` | Recoverable | Plugin returned an internal computation failure | Inspect `message`/`source`; verify capture validity |
| `QueueFull` | `503` | Recoverable | Analysis worker queue saturated | Back off and retry |

### 5.5 `TransportErrorCode` (`include/system/systems/transport/transport_types.h`)

| Code | HTTP | Severity | Meaning | Typical Recovery |
|---|---|---|---|---|
| `PortmapCollision` | — | Fatal | Requested port owned by another active `portmap` entry | Stop conflicting service or change port in `config/user.config.json` |
| `InvalidTransportConfig` | — | Fatal | `lan` mode configured without `SCOPED_API_TOKEN`, or without TLS/`behind_tls_proxy: true`, or invalid CIDR/cert path | Configure `SCOPED_API_TOKEN` + TLS (or `behind_tls_proxy: true`) and restart |
| `UnsupportedTransportMode` | — | Fatal | `relay_client` selected before post-MVP relay implementation exists | Set `transport.mode` to `"local"` or `"lan"` |
| `BindFailed` | — | Fatal | Failed to bind HTTP/HTTPS listener or UDS path | Check permissions/existing socket and restart |
| `Unauthorized` | `401` | Recoverable | Missing or invalid `Authorization: Bearer` token | Set `SCOPED_TOKEN` / `--token` or enter operator token in browser UI |
| `InvalidWsTicket` | `401` | Recoverable | Missing, expired, or already-consumed `/ws/stream` upgrade ticket | Request a fresh ticket via `POST /api/v1/auth/ws-ticket` and reconnect |
| `ForbiddenCidr` | `403` | Recoverable | Peer IP is outside configured `allowed_cidrs` (only on a connection opened before the list changed; new ones are closed at once) | Connect from an allowed LAN/VPN subnet or update `allowed_cidrs` |
| `ForbiddenOrigin` | `403` | Recoverable | Non-allowed `Host` or `Origin` header rejected | Access via configured loopback/LAN origin |
| `BadRequest` | `400` / `405` | Recoverable | Malformed JSON body, missing query param, or body too large (`400`); HTTP method not allowed for the route (`405`) | Fix request payload per `docs/api_projection.md` |
| `RequestTimeout` | `504` | Recoverable | Backend system did not respond within HTTP request deadline | Retry with fresh correlation id (or same `request_id` for capture) |
| `NotFound` | `404` | Recoverable | Unknown API route | Check `docs/api_projection.md` |

---

## 6. Library Decisions & Inventory

### 6.1 Reused `ws-base-libs` (Verified in `$WS_ROOT` & Live `ws-base-libs` Org)

| Library | Pin | Language | Consumed By | Purpose |
|---|---|---|---|---|
| `ws-error-cpp23` | `v0.2.0` | C++23 | All C++23 systems, app, CLI, plugins | `Error<Code>`, `Result<T, Code>` over `std::expected` |
| `ws-config-cpp23` | `v0.2.0` | C++23 | `ConfigSystem` & system config parsers | Three-tier JSON config loader, whitelist enforcement, field-level hot diff |
| `ws-bus-cpp23` | `v0.2.0` | C++23 | App + all 5 systems | Typed in-process pub/sub, directed commands, correlation IDs, `RingBuffer` |
| `ws-error-typescript` | `v0.1.0` | TypeScript | `ui/` | Strict-ESM `Result<T, E>`, `WsError`, exhaustive error-display map |

### 6.2 Internal Universal Candidates (Decoupled, No New External Repos Upfront)
Built as clean internal targets inside `scope-lab`; extracted to `ws-base-libs` only on explicit lead sign-off (after re-running `$WS_ROOT` + `gh repo list ws-base-libs`):
1. 64-byte-aligned fixed-slab arena (`SlabPool`).
2. SIMD-friendly `int16_t` min/max decimator + fused stats + digital RLE/envelope compressor.
3. Single-owner `std::stop_token` hardware worker with watchdog deadlines & 1-slot drop-oldest preview mailbox.
4. CMake `configure_file()`-generated opt-in `PluginRegistry`.
5. Transport-agnostic `ApiDispatcher` + `AuthMiddleware` (Bearer/WS-ticket/CIDR) + Boost.Asio/Beast HTTP/HTTPS/WS/UDS scaffold (future `ws-http-cpp23` candidate across `lift-lab`, `ignis`, `scope-lab`).

### 6.3 Third-Party Library Catalog

| Library | Version / Pin | Scope | Acquisition | Purpose |
|---|---|---|---|---|
| Boost (Asio, Beast, System) | `1.90.0` | Backend / CLI | `system_packages` (`cpp23-web` / host) | HTTP/WS + UDS transport, TLS stream & async timers |
| OpenSSL (`OpenSSL::SSL`, `OpenSSL::Crypto`) | Host / `cpp23-web` (`libssl-dev`) | Backend / CLI | `system_packages` | Native TLS for `lan` mode HTTPS/WSS + constant-time token compare + CSPRNG `ws-ticket` generation |
| `nlohmann_json` | `3.11.3` | Backend / CLI | `system_packages` / `deps.json` | JSON serialization & schema fixtures |
| `Catch2` | `3.7.1` | C++ tests / benchmarks | `system_packages` / `deps.json` | Unit, integration, and `BENCHMARK` suites |
| `libps5000a` | Host `/opt/picoscope` | Phase 4 `PicoDriver` (opt-in) | `search_paths` (`/opt/picoscope`) + `SYSTEM` includes + `RPATH` | PicoScope 5444D MSO USB driver |
| `uplot` | `1.6.32` *(aligned with `lift-lab`)* | Browser UI | `pnpm` lockfile | High-FPS 2D canvas analog waveform plotting |
| `solid-js` + `@solidjs/router` | Exact pinned in `ui/package.json` | Browser UI | `pnpm` lockfile | Fine-grained reactive UI views & path routing |
| `@tanstack/solid-virtual` | Exact pinned in `ui/package.json` | Browser UI | `pnpm` lockfile | Headless scroll virtualization for 1,000-row Agent Activity Log & 10,000-row Protocol Decode table |
| `tailwindcss` + `@tailwindcss/vite` | `4.3.5` *(aligned with `lift-lab`)* | Browser UI | `pnpm` lockfile | Utility styling backed by CSS custom-property tokens |
| `json-schema-to-typescript` | Exact pinned (dev) | UI codegen | `pnpm` lockfile | Generates `ui/src/types/generated/` from `schemas/` |
| `typescript`, `vite`, `vitest`, `@biomejs/biome`, `@playwright/test` | `5.9.3`, `8.4.0`, `5.1.2`, `2.6.9`, `1.65.1` *(aligned with `lift-lab`)* | UI build/lint/test | `pnpm` lockfile | Typecheck, bundler/dev proxy, formatter/linter, L1–L3 tests |

### 6.4 Library Constraints & Branch-Ref Registers
- **Constraints:** No mandatory external reverse proxy (`behind_tls_proxy: true` is opt-in only); no vendoring of `deps.json` libraries into `src/` or committed `third_party/`; never vendor `portmap.py`; all vendor/PicoSDK headers included via `SYSTEM` so `-Wall -Wextra -Wpedantic -Werror` stays clean; zero dynamic allocation on acquisition/decimation hot paths.
- **Branch-ref register:** Empty (all `ws-base-libs` entries are pinned to release tags; zero unmerged forks).

---

## 7. Toolchain Answers & Canonical Command Set

### 7.1 C++23 Toolchain Answers (`cpp23_tech_spec.md` §14 D1–D9)

| ID | Decision | Accepted Value |
|---|---|---|
| D1 | CMake presets (`CMakePresets.json`) | `debug`, `minimal` (core + `MockDriver`, zero plugins), `dev-asan` (ASan+UBSan), `dev-tsan` (TSan, strictly separate from ASan), `clang-tidy` (Clang 21 analysis), `bench-release` (`-O3 -flto -DNDEBUG` + `tests/bench/`), `pico-release` (`-DSCOPED_DRIVER_PICO=ON`) |
| D2 | Build directories | `build/<preset>/` (gitignored) |
| D3 | Task scripts | `scripts/build.sh`, `scripts/test.sh`, `scripts/lint.sh`, `scripts/bench.sh`, `scripts/clean.sh`, `scripts/portmap.sh` (auto-delegating into `$WS_ROOT/ws-workspaces/cpp23-web/run.sh` when run on host for offline presets) |
| D4 | Docker | Hybrid (`$WS_ROOT/ws-workspaces/cpp23-web` for offline builds/tests/UI; host-native `/opt/picoscope` for Phase 4 hardware) |
| D5 | Compiler pin | GCC `15.2.0` (`libstdc++`) primary + Clang `21.1.8` (`clang-tidy`, `clang-format`, CI cross-check) |
| D6 | README surface | Full canonical command set verbatim |
| D7 | `user_types.h` generation | Build-time generated via `cmake/generate_user_types.cmake` into `build/<preset>/generated/include/user/user_types.h` |
| D8 | Internal modules | Plain headers (`.h`) everywhere |
| D9 | Warning policy | `-Wall -Wextra -Wpedantic -Werror` on all project targets (`SYSTEM` for third-party & PicoSDK) |

### 7.2 TypeScript Toolchain Answers (`typescript_tech_spec.md` §14 D1–D12)

| ID | Decision | Accepted Value |
|---|---|---|
| D1 | Package manager & pins | `pnpm` `12.25.1`, committed `ui/pnpm-lock.yaml`, CI `--frozen-lockfile`, exact version pins (no `^`/`~`) |
| D2 | Task automation scripts | `scripts/generate_ui.sh`, `scripts/build_ui.sh`, `scripts/test_ui.sh`, `scripts/lint_ui.sh`, `scripts/dev_ui.sh` |
| D3 | Toolchain pins | TypeScript `5.9.3` + Node `24` LTS (matching `cpp23-web` & `lift-lab`); bundler resolution, extensionless relative specifiers |
| D4 | Build & dev tooling | Vite `8.4.0` + `tsc --noEmit`; content-hashed `ui/dist/` and dev proxy (`127.0.0.1:20710` → `127.0.0.1:20700`) |
| D5 | Test tooling & e2e | Vitest `5.1.2` (L1 contract + L2 view tests) + Playwright `1.65.1` (L3 E2E smoke against live `scoped`) |
| D6 | Quality tooling | Biome `2.6.9` (format + lint + layer import restrictions) + `tsc --noEmit` |
| D7 | `user_types.ts` generation | **N/A** (backend/CLI are C++23; `user_types.h` is generated by CMake per C++23 D7) |
| D8 | Wire-type generator pin | Pinned `json-schema-to-typescript` run by `scripts/generate_ui.sh` from `schemas/*.schema.json` into `ui/src/types/generated/` |
| D9 | UI framework | SolidJS (`web_ui_tech_spec.md` D2) |
| D10 | Browser support matrix | Evergreen Chromium + Firefox (current & previous major) |
| D11 | Strictness extras | Baseline `tsconfig.base.json` + `noUnusedLocals`, `noUnusedParameters`, `noPropertyAccessFromIndexSignature` |
| D12 | README surface | Full canonical command set verbatim |

### 7.3 Canonical Command Set

```text
# C++23 daemon, CLI & benchmarks (offline presets auto-delegate into cpp23-web)
scripts/build.sh <preset>           # debug | minimal | dev-asan | dev-tsan | clang-tidy | bench-release | pico-release
scripts/test.sh <preset>            # CTest / Catch2 suites for <preset>
scripts/lint.sh                     # clang-format --dry-run --Werror + clang-tidy preset
scripts/bench.sh                    # builds bench-release and runs tests/bench/
scripts/clean.sh [preset]           # removes build/<preset>/ (or all build/)
scripts/portmap.sh <claim|release|list|get|check> ...

# Browser UI (delegates into cpp23-web when run on host)
scripts/generate_ui.sh              # schemas/*.schema.json -> ui/src/types/generated/
scripts/lint_ui.sh                  # Biome check (format, lint, import rules) + tsc --noEmit
scripts/test_ui.sh [e2e]            # Vitest (L1–L2); with `e2e`, runs Playwright L3 smoke
scripts/build_ui.sh                 # generate_ui + tsc --noEmit + Vite build -> ui/dist/
scripts/dev_ui.sh                   # portmap claim 20710 + Vite dev server proxied to 127.0.0.1:20700
```

### 7.4 Canonical Project Directory Layout

```text
scope-lab/
├── docs/                           # Doc 1–7 planning artefacts + api_projection.md + services.md + spec_selection.md
│   ├── user/                       # Deliverable human guides (getting-started/, operation/, plugins/)
│   └── agent/                      # Deliverable AI agent guides (operation/, plugins/)
├── include/
│   ├── user/                       # ★ USER CONTRACT — user_api.h (only authored header app/main.cpp includes)
│   └── system/                     # ★ INTERNAL — isystem.h, systems/<name>/{<name>_types.h,<name>_system.h}
├── src/
│   ├── app/                        # Hidden App implementation (app_api.cpp)
│   ├── systems/                    # 5 systems: config, hardware, acquisition, analysis, transport
│   ├── details/
│   │   ├── platform/               # Portable OS seam (platform.h + linux/ signal/eventfd, UDS 0660, runtime dir)
│   │   └── systems/                # Private internals per system (drivers, SlabPool, decimator, ApiDispatcher, AuthMiddleware)
│   └── plugins/                    # Opt-in stateless plugins (Tier 1 & Tier 1.5)
├── app/                            # User entry point for `scoped` (~15 lines, includes only <user_api.h>)
├── cli/                            # Thin `scope-cli` client executable (UDS / HTTP / HTTPS / cli.json profiles)
├── ui/                             # Browser SPA (SolidJS + Tailwind v4 + uPlot + @tanstack/solid-virtual)
│   ├── src/{shell,views,state,client,types,ui-kit}/
│   ├── public/
│   ├── dist/                       # Gitignored build output served by TransportSystem
│   └── tests/                      # Vitest (contract + view) & Playwright E2E
├── config/
│   ├── app.config.json
│   ├── user.config.json
│   ├── ui.json                     # UI Tier-1 runtime config (watched by ConfigSystem, served at /api/v1/ui-config)
│   ├── systems/{config,hardware,acquisition,analysis,transport}.json
│   └── profiles/ps5444d_mso.json
├── schemas/                        # JSON Schemas: deps.schema.json + REST/WS wire schemas
├── tests/                          # Catch2 unit, integration, fixtures (.bin/.json), and tests/bench/
├── cmake/                          # Dependencies.cmake, generate_user_types.cmake, generate_plugin_registry.cmake
├── scripts/                        # Canonical command wrappers + portmap.sh
├── .agents/skills/                 # Repo-local skills: scope-ops/ (+ references/), scope-plugin-author/
├── var/captures/                   # Gitignored default runtime `data_dir`
├── tmp/                            # Gitignored agent handoffs (tmp/handoff/) & scratchpads (tmp/scratchpad/)
├── deps.json
├── CMakeLists.txt
├── CMakePresets.json
├── CODEOWNERS
├── AGENTS.md
└── README.md
```

---

## 8. CLI (`scope-cli`), Repo-Local Skills & Documentation Deliverables

### 8.1 `scope-cli` Behavior Contract
- **Connection resolution (highest to lowest precedence):**
  1. Explicit CLI flags: `--unix <path>`, `--url <http://...|https://...>`, or `--profile <name>`; `--token <tok>` or `--token-file <path>`; `--ca-cert <file>`.
  2. Environment variables: `SCOPED_UNIX`, `SCOPED_URL`, `SCOPED_TOKEN`.
  3. The `default_profile` from `~/.config/scoped/cli.json` (each profile holds `unix` or `url`, optional `token_env` — never encouraging plaintext secrets in shared files — and optional `tls_ca_cert`).
  4. Default local UDS fallback chain: `/run/scoped/scoped.sock` → `$XDG_RUNTIME_DIR/scoped/scoped.sock` → `/tmp/scoped-<uid>/scoped.sock`.
- **Output & exit codes:** Compact single-line JSON on stdout by default (`--pretty` optional). Exit `0` on success, `1` when the request failed, `2` for bad arguments or connection settings, `3` when the daemon is unreachable or the connection was lost. Errors are `{code, message, source, correlation_id, severity}` JSON on stderr, the fields of `ApiError`; a `capture` whose reply was lost adds its `request_id`.
- **Subcommands:**
  - `scope-cli status` → `GET /api/v1/status` — prints `node_id`, daemon health, hardware state, active profile (`profile_matched`), active `config_revision`, control mode (`Observe`/`Manual`), lock holder/expiry, and active `transport.mode`.
  - `scope-cli capabilities` → `GET /api/v1/capabilities` — prints `node_id`, supported analog/digital channels, FlexRes bits, voltage ranges, sample rates, AWG presence, compiled & enabled plugins + parameter schemas.
  - `scope-cli config [--check] [--file <json> | --set k=v ...] [--expect-rev R] [--holder-id ID]` → `GET`/`PUT /api/v1/config` (`?dry_run=true` on `--check`) — validates or applies hardware configuration, returning active `config_revision` or structured `ConfigInvalid` / `ManualLockActive` error.
  - `scope-cli capture [--timeout-ms N] [--samples N] [--config <json> | --set k=v ...] [--expect-rev R] [--request-id ID] [--holder-id ID] [--no-persist]` → `POST /api/v1/capture` — arms and executes a single mixed-signal capture with idempotent `request_id` retry support; returns `capture_id`, `SampleMetadata`, fused analog stats (`min_v`, `max_v`, `mean_v`, `clipped`), and digital transition summary.
  - `scope-cli cancel <request_id> [--holder-id ID]` → `POST /api/v1/capture/cancel` — stops a queued or running capture.
  - `scope-cli captures [<capture_id>]` → `GET /api/v1/captures[/<id>]` — lists captures, or shows one.
  - `scope-cli analyze <capture_id> --plugin <id> [--params <json>] [--from-ns T0 --to-ns T1]` → `POST /api/v1/analyze` — runs a stateless compiled & enabled plugin on `<capture_id>` and returns structured measurements or decoded protocol packets.
  - `scope-cli slice <capture_id> --from-ns T0 --to-ns T1 [--bins N] [--channels ...] [--transitions]` → `GET /api/v1/captures/<id>/envelope?source=agent` — returns honest min/max downsampled analog bins and digital masks, plus digital RLE transitions with `--transitions`; triggers `AgentInspectionRecorded` on `/ws/stream` so the browser highlights the inspected region.
  - `scope-cli export <capture_id> --out <dir>` → streams `<capture_id>.bin` + `<capture_id>.json` via `GET /api/v1/captures/<id>/raw` (confined to `data_dir`, auth-checked) and writes them locally on the CLI machine — works identically locally, over SSH reverse tunnels, and over LAN without exposing server-side write paths.
  - `scope-cli lock status | release-admin [--reason TEXT]` → `GET /api/v1/lock` / `POST /api/v1/lock/force-release` (allowed on UDS — note that `ssh -R` socket forwarding delegates UDS privilege to the SSH peer — or authenticated with `SCOPED_API_TOKEN`).
  - `scope-cli hardware release | acquire [--reason TEXT]` → `POST /api/v1/hardware/release` / `POST /api/v1/hardware/acquire` — hands USB ownership cleanly to/from PicoScope 7.

### 8.2 Repo-Local Agent Artifacts
- `AGENTS.md` — concise operating rules, protected-core boundaries, canonical scripts, and skill/doc pointers.
- `CODEOWNERS` — requires explicit lead review on `hardware` and `acquisition` public/impl/details paths.
- `.agents/skills/scope-ops/SKILL.md` (+ `references/cli-spec.md`, `references/ssh-tunnels.md` with ready-to-use `~/.ssh/config` `RemoteForward` on `20700` & UDS, `ServerAliveInterval`, `ExitOnForwardFailure`).
- `.agents/skills/scope-plugin-author/SKILL.md` — plugin authoring contract, CMake registration, golden-fixture tests, and mandatory user + agent doc creation checklist.

### 8.3 User & Agent Documentation Deliverables (`docs/user/` & `docs/agent/`)
Per `base_tech_spec.md` §1, product documentation is a **deliverable exercised at Gate 4** (explaining how to install, configure, extend, and operate `scope-lab` — separate from planning docs). Organized into two clear audience roots with grouped subdirectories:

```text
docs/
├── user/                           # Clear, task-oriented guides for human engineers
│   ├── getting-started/
│   │   ├── overview.md             # What scope-lab does, architecture at a glance, typical workflows
│   │   ├── installation.md         # Installing scoped & scope-cli, systemd service, ~/.config/scoped/cli.json
│   │   ├── hardware-picoscope.md   # /opt/picoscope (libps5000a), udev rules, PicoScope 7 USB handoff
│   │   └── remote-access.md        # SSH reverse tunnels (TCP 20700 & UDS), ~/.ssh/config, LAN HTTPS/TLS & allowed_cidrs
│   ├── operation/
│   │   ├── web-ui-guide.md         # Traces, D0-D15 lanes, rulers, Full Detail/Agent View, Observe/Manual, LAN token sign-in
│   │   ├── cli-guide.md            # Every scope-cli command, examples, slicing & remote export
│   │   └── troubleshooting.md      # Common errors, USB busy, lock timeouts, probe attenuation & clipping
│   └── plugins/
│       ├── overview.md             # Enabling plugins at build & runtime + guide to authoring a new plugin
│       └── <plugin_name>.md        # One dedicated user guide per plugin (wiring/setup, params, reading results)
└── agent/                          # Concise, token-efficient guides for AI coding agents
    ├── operation/
    │   ├── workflow.md             # Low-token capture/measure/slice loop, revision checks, request_id retries, Manual lock rules
    │   └── remote-connections.md   # SCOPED_UNIX / SCOPED_URL / SCOPED_TOKEN, SSH reverse-tunnel setup, LAN Bearer usage
    └── plugins/
        ├── authoring-guide.md      # Stateless C++23 plugin contract, CMake option wiring, golden fixtures, doc checklist
        └── <plugin_name>.md        # One dedicated agent reference per plugin (exact JSON params, CLI invocation, output schema)
```

- **Mandatory per-plugin documentation rule:** Every plugin (Tier 1: `basic_voltage`, `timing_edges`, `gpio_events`; Tier 1.5: `diff_channel`, `decode_uart`, `decode_spi`, `decode_can`; and every future plugin PR) **must** deliver both `docs/user/plugins/<plugin_name>.md` and `docs/agent/plugins/<plugin_name>.md` in the same stage/PR.

### 8.4 Packaging & End-User Distribution (No Docker Required)
- **Strict dev-vs-user boundary:** Docker (`$WS_ROOT/ws-workspaces/cpp23-web`), Node.js, `pnpm`, CMake, `$WS_ROOT/ws-libs/`, and `portmap` are **strictly developer/CI tools**. End users and end-user AI agents require **zero Docker, zero compiler, zero Node.js, and zero `portmap`** at runtime.
- **Self-contained GitHub Release tarball (`scope-lab-vX.Y.Z-linux-x86_64.tar.gz`):** Produced by `scripts/package_release.sh` starting at `v0.1.0` (Phase 2), adding prebuilt static `ui/dist/` at `v0.2.0` (Phase 3) and optional `PicoDriver` host binary at `v0.3.0` (Phase 4):
  - `bin/scoped`, `bin/scope-cli` (+ `bin/scope` symlink)
  - `share/scope-lab/ui/` (prebuilt static browser UI assets)
  - `share/scope-lab/config/` (default three-tier configs + `ps5444d_mso.json`)
  - `share/scope-lab/99-picoscope.rules` & `share/scope-lab/scoped.service` (optional systemd unit)
  - `share/scope-lab/skills/scope-ops/` (drop-in skill folder for end-user AI agents)
  - `install.sh` supporting `--user` (`~/.local`), `--system` (`/usr/local`), and `--cli-only` (remote agent server installing only `scope-cli` + `scope-ops` skill)
- **Installed runtime lookup order (`scoped`):** Default config & UI asset search order: explicit `--config` → `./config/app.config.json` (repo checkout) → `~/.local/share/scope-lab/config/app.config.json` → `/usr/local/share/scope-lab/config/app.config.json` (and matching `ui/` path), so installed users can run `scoped` from any working directory.
- **Graceful `portmap` absence:** When `portmap` is not installed on an end user's machine, `scoped` binds `127.0.0.1:20700` directly without failing or requiring `ops-toolkit`.

---

## 9. UI (Browser)

Realizes `web_ui_tech_spec.md` §16.3.

### 9.1 Scope & Users
- **Users:** Embedded firmware engineer inspecting live/captured mixed-signal traces and supervising AI agent inspections.
- **Access & network:** Localhost (`http://127.0.0.1:20700`), SSH forward (`ssh -L 20700:127.0.0.1:20700` or reverse tunnel `ssh -R`), or Direct LAN / VPN HTTPS (`https://<scope-host>:20700` in `lan` mode). Dev HMR runs on `127.0.0.1:20710` proxying `/api/*` and `/ws/*` to `127.0.0.1:20700`.

### 9.2 Decision Catalog Answers (`web_ui_tech_spec.md` D1–D22)

| ID | Topic | Accepted Decision |
|---|---|---|
| D1 | UI language | TypeScript `5.9.3` (strict ESM) |
| D2 | Component framework | **SolidJS** (imperative canvas mount for `uPlot` + D0–D15 digital canvas; thin `ui-kit/` wrapper reads Tailwind CSS custom-property tokens for Canvas drawing, applying `lift-lab`'s lesson) |
| D3 | State approach | Dedicated server-state projection layer (`ui/src/state/`) backed by Solid stores + component-local view state (no TanStack Query — avoids dual cache against WS projection registry) |
| D4 | Build tooling | Vite `8.4.0` (dev proxy `20710 -> 20700` + content-hashed static build in `ui/dist/`) |
| D5 | Package manager | `pnpm` `12.25.1` with committed `ui/pnpm-lock.yaml` and exact version pins |
| D6 | Quality tooling | Biome `2.6.9` + `tsc --noEmit` via canonical `scripts/lint_ui.sh` |
| D7 | Event delivery channel | WebSocket `/ws/stream` (JSON events + binary `int16_t` envelopes + ping/pong heartbeats); HTTP `/api/v1/*` for commands & snapshots |
| D8 | State sync pattern | Snapshot-then-stream (fetch `/api/v1/status`, `/api/v1/capabilities`, `/api/v1/config`, `/api/v1/ui-config` on load & reconnect, then apply `/ws/stream`) |
| D9 | Auth & token storage | **Conditional auth:** None in `local` mode default. When Bearer auth is enabled (`lan` mode or optional `local` token): operator enters `SCOPED_API_TOKEN` into an in-memory session prompt (**memory only**, never `localStorage`); HTTP requests send `Authorization: Bearer <token>`, and `/ws/stream` upgrades using a single-use 30 s opaque ticket from `POST /api/v1/auth/ws-ticket` (so long-lived tokens never appear in URLs or storage). `401` surfaces a clean re-auth prompt with zero blank screens. |
| D10 | API projection location | Machine-readable JSON Schemas under `schemas/` + `docs/api_projection.md` maintained under the same-change rule |
| D11 | Client & type consumption | Generated readonly TS types in `ui/src/types/generated/` (`json-schema-to-typescript` via `scripts/generate_ui.sh`) + thin typed client in `ui/src/client/` guarded by Vitest golden-JSON contract tests |
| D12 | Routing style | Path-based routes via `@solidjs/router` (`/`, `/captures/:id`, shell `not-found` and `fatal-error`; `TransportSystem` serves `index.html` fallback) |
| D13 | Optimistic update policy | **Pessimistic by default** for hardware/config/lock commands (tracked in pending table by correlation id); local view state (rulers, zoom/pan, Agent View toggle) updates immediately |
| D14 | Performance budget tier | **Standard** (`< 100 ms` interaction, `< 2 s` first meaningful render, render-cadence coalescing up to 60 Hz, `@tanstack/solid-virtual` virtualization for Agent Activity Log & Protocol Decode table) |
| D15 | Styling approach | **Tailwind CSS v4** (`4.3.5`) consuming CSS custom-property design tokens |
| D16 | Theming scope | **Dark-first** with **Light + Dark** token swap (Tier 1 default in `config/ui.json`, Tier 2 user preference in `localStorage`) |
| D17 | Accessibility target | **WCAG 2.2 AA** (full keyboard navigation, visible focus, 4.5:1 text / 3:1 UI contrast, reduced-motion support, `320px` CSS reflow per WCAG 1.4.10, single-pointer/keyboard drag & zoom alternatives per WCAG 2.5.7) |
| D18 | i18n scope | Out of scope (single-locale English) |
| D19 | Test tooling, browsers & viewport matrix | Vitest `5.1.2` (L1 contract + L2 view/container-extreme/Tier-2-clamping tests) + Playwright `1.65.1` (L3 E2E smoke + D22 Viewport Min/Max & Transition Matrix against `scoped --driver mock`); evergreen Chromium + Firefox (current + previous major); visual comparison via structured L3 bounding-box/overflow assertions + `docs/ui-blueprints/<screen-slug>/` Gate-4 visual audit |
| D20 | Serving model | Embedded `TransportSystem` serves `ui/dist/` directly on `:20700` (HTTP in `local`, HTTPS or behind opt-in TLS proxy in `lan`) |
| D21 | Source maps | Public source maps (private operator tool) |
| D22 | Supported display classes & input posture | **Class 2** (`1280–1599px` landscape) `Primary`; **Class 1** (`>=1600px`, cap `2560px`), **Class 3a** (`900–1279px` landscape), **Class 3b** (`640–899px` any or `900–1440px` portrait incl. `1080×1920`), **Class 4** (`360–639px` mobile portrait — observe/triage & capture-inspection parity, `320px` WCAG 1.4.10 reflow), and **Class 5** (`<=500px` short-height landscape) `Supported`. `shell/` owns viewport-class macro layout and continuous cross-class transitions (side rail ↔ overlay drawer ↔ `85dvh` bottom sheet); `views/` & `ui-kit/` adapt via `@container` + design tokens; Tier-2 layout/density prefs clamp safely per class (`>=44×44px` tap targets, `>=16px` inputs). Visual reference blueprints locked under `docs/ui-blueprints/<screen-slug>/` via `/ui-design-blueprint` ahead of Phase 3 & Phase 5 UI screens. The approved [`scope-workspace` blueprint](ui-blueprints/scope-workspace/scope-workspace-ui-blueprint.md) defines the layout per class for Phase 3. |
| — | Assumed defaults | **None** — all D1–D22 explicitly decided |

### 9.3 Contract Binding, Wire Framing & `config/ui.json` Home
- **API projection:** Owned in `schemas/*.schema.json` + `docs/api_projection.md` (created in Phase 0, updated under the same-change rule).
- **Binary WS framing (`/ws/stream`):** Compact little-endian fixed header (`magic`, `version`, `frame_kind`, `capture_id_hash`, `analog_mask`, `digital_mask`, `bin_count`, `t_start_ns`, `t_end_ns`, per-channel scale factors) followed by packed `int16_t` min/max analog pairs and `uint16_t` digital `(low_mask, high_mask, toggle_mask)` envelopes — decoded directly into `TypedArray` views. Text WS frames carry the standard JSON event envelope (`type`, `source`, `timestamp`, `correlation_id`, `payload`).
- **`config/ui.json` home (`web_ui_tech_spec.md` §14.1):** Served by `TransportSystem` at `GET /api/v1/ui-config`; watched by `ConfigSystem`, publishing `ConfigChanged` over `ws-bus-cpp23` -> bridged onto `/ws/stream`. Tier 2 user preferences (`theme`, `default_view_mode`, `ruler_units`, `activity_log_collapsed`) persist in `localStorage`; unknown Tier 2 keys reject loudly, unknown Tier 1 keys surface a visible degraded-config banner.

### 9.4 Routes & Per-View Behavior Contracts

1. **`/` — Live Oscilloscope Workspace:**
   - **Analog + Digital Viewport:** Synchronized `uPlot` analog traces (scaled to volts with visible probe-attenuation badge) stacked above synchronized D0–D15 digital logic lanes. Zoom/pan triggers debounced `AbortController`-cancellable `GET /api/v1/captures/<id>/envelope` re-decimation when paused on a capture.
   - **Full Detail / Agent View Toggle & Ghost Overlay:** Local toggle switches between full-resolution envelope and agent bin view; `AgentInspectionRecorded` events render a highlighted ghost overlay bounding `[t_start_ns, t_end_ns]` and inspected channels.
   - **Rulers:** Two draggable Time cursors (`T1`, `T2`, `Δt`, `1/Δt`) and two Voltage cursors (`V1`, `V2`, `ΔV`) in local view state.
   - **Capabilities-Driven Control Rail:** Dynamically renders controls supported by `/api/v1/capabilities`. Disabled/read-only in `Observe` mode; editing in `Manual` submits `PUT /api/v1/config` pessimistically.
   - **Header Controls (`node_id`, Arbitration, USB Handoff):** Displays `node_id` & transport mode pill; `Observe / Manual` switch sends `POST /api/v1/lock` (pessimistic; shows countdown & holder); `Release USB` / `Acquire USB` sends `/api/v1/hardware/release` or `/acquire`.
   - **Agent Activity Log:** `@tanstack/solid-virtual` bounded drop-oldest ring buffer (`1000` entries) with one-click focus onto the inspected capture/viewport.
   - **Protocol Annotations (Phase 5):** Time-aligned decoded SPI/UART/CAN overlays + searchable `@tanstack/solid-virtual` decode table.
   - **Four-state contract:** Explicit `loading`, `empty`, `error`, and `data` states.
2. **`/captures/:id` — Persisted Capture Inspector:**
   - Deep-linkable capture inspection with rulers, server-side zoom re-decimation, on-demand `POST /api/v1/analyze`, protocol decode table, raw download link (`GET /api/v1/captures/:id/raw`), and `404 CaptureNotFound` recovery link back to `/`.
3. **Shell Always-On States & Routes:**
   - Persistent degraded banner on WS disconnect (`Stale data — reconnecting...`, driven by ping/pong heartbeats; auto-reconnect re-snapshots via D8).
   - Auth-required overlay/route when `401 Unauthorized` occurs in `lan`/token mode (in-memory token entry → re-snapshot + `ws-ticket` reconnect).
   - Dedicated `not-found` and `fatal-error` routes with copyable correlation/detail disclosure.

---

## 10. Sandbox Decision

Per `system_architecture_spec.md` §18, a separate `ws-sandboxes` repository is **skipped**. `scoped --driver mock --profile 5444DMSO` paired with the real browser UI (plus Vitest mock-transport fixtures) already provides a zero-hardware, deterministic visual harness for demos, development, and Gate-4 testing.

---

## 11. Phased-Plan Table

Seeds `docs/project_plan.md` (`system_architecture_spec.md` §16.2). Phases execute strictly sequentially; each closes on all four gates (Build → Unit Tests → Integration → Gate-4 User Test) and a `phase/<N>` git tag.

| Phase | Name | Scope & Primary Deliverables | Depends On | Phase Gate (Gate-4 User-Testable Outcome) |
|---|---|---|---|---|
| **Phase 0** | Bootstrap & Repo Scaffold | `$WS_ROOT` sync check; `deps.json` + `schemas/deps.schema.json`; `CMakeLists.txt` + `CMakePresets.json` (7 presets); `cmake/Dependencies.cmake`, `generate_user_types.cmake`, `generate_plugin_registry.cmake`; `scripts/*` (including `portmap.sh` & `*_ui.sh`); `config/` defaults + `ps5444d_mso.json`; `schemas/` + `docs/api_projection.md` skeleton; `ui/` pnpm/Vite/Solid/Tailwind/`@tanstack/solid-virtual`/Biome scaffold; `docs/user/` & `docs/agent/` directory skeletons; `CODEOWNERS`, `AGENTS.md`, CI workflow | Docs 1–5 accepted | Clean configure/build/lint across `debug`, `minimal`, and `ui/` inside `cpp23-web`; `scripts/portmap.sh list` verifies persistent claims `20700` & `20710` |
| **Phase 1** | Protected Core Engine (`MockDriver`) | `ConfigSystem`; `HardwareSystem` (`IOscilloscope`, `DeviceProfile` + `ps5444d_mso.json`, `MockDriver`, `HardwareWorker` + watchdog, `LeaseLock`); `AcquisitionSystem` (64B `SlabPool`, isolated preview/capture slabs, `CaptureStore` RAM + `var/captures` persistence, `request_id` idempotency cache, SIMD `int16_t` decimator + fused stats, digital RLE/envelope, `LogicSource`); `AnalysisSystem` (2-level `PluginRegistry` + Tier 1 plugins: `basic_voltage`, `timing_edges`, `gpio_events`); Catch2 unit/integration tests + `tests/bench/`; Tier-1 plugin user & agent guides (`docs/user/plugins/`, `docs/agent/plugins/`) | Phase 0 | `scripts/test.sh debug`, `dev-asan`, `dev-tsan`, `minimal`, and `scripts/bench.sh` all pass with zero warnings/sanitizer hits and zero hot-path allocations; Tier-1 plugin docs reviewed |
| **Phase 2** | Transport Seams, App Wiring, CLI, Skills & Ops Docs | `src/details/platform/` portable Linux OS shims; `TransportSystem` (transport-agnostic `ApiDispatcher`, pluggable `AuthMiddleware` with Bearer + `ws-ticket` + `allowed_cidrs` + `lan` startup guardrail, `node_id`, Boost.Asio/Beast loopback HTTP/WS + WS ping/pong + 1-slot preview mailbox + `0660` UDS + `/api/v1/captures/<id>/raw` + `portmap.sh`); C++23 4-artifact App (`scoped`); `scope-cli` (`--unix`/`--url`/`--token`/`--profile`, `SCOPED_*`, `~/.config/scoped/cli.json`, all subcommands); `.agents/skills/scope-ops/` (+ `references/ssh-tunnels.md`) & `.agents/skills/scope-plugin-author/`; user & agent install/CLI/remote guides (`docs/user/getting-started/`, `docs/user/operation/cli-guide.md`, `docs/agent/operation/`) | Phase 1 | User runs `scoped --driver mock`, verifies `scope-cli` end-to-end over local UDS, loopback HTTP, and SSH reverse-forwarded port/socket (`20700` & UDS), tests `request_id` retry idempotency, and validates `lan` guardrail refusal without token/TLS |
| **Phase 3** | Browser UI MVP & LAN/TLS Verification | Generated TS wire types (`scripts/generate_ui.sh`); 4-layer `ui/` (`types`, `client`, `state`, `views`, `shell`, `ui-kit`); `uPlot` analog traces + synchronized D0–D15 digital canvas; `Full Detail / Agent View` toggle & ghost overlay; 2 Time + 2 Voltage rulers; capabilities-driven controls; `Observe / Manual` switch; `Release USB`; `@tanstack/solid-virtual` Agent Activity Log; `/captures/:id` inspector; `config/ui.json` hot-reload; **full `lan` mode verification** (native OpenSSL TLS + `behind_tls_proxy: true`, browser in-memory Bearer token + `ws-ticket`, `allowed_cidrs`, WS reconnect); Vitest L1–L2 + Playwright L3 E2E; `docs/user/operation/web-ui-guide.md` & `troubleshooting.md` | Phase 2 | User opens `http://127.0.0.1:20700` (local/`ssh -L`) and `https://<host>:20700` (`lan` mode with token), views live `MockDriver` traces, toggles `Manual`/`Observe`, sees `scope-cli slice` ghost overlay in real time, and Playwright E2E passes |
| **Phase 4** | Hardware Bring-Up (`PicoDriver`) | Opt-in `SCOPED_DRIVER_PICO=ON` (`pico-release` preset) wrapping `/opt/picoscope` `libps5000a` with `SYSTEM` includes + `RPATH`; live 5444D MSO capability intersection & unknown-variant fallback; udev rule & host setup guide (`docs/user/getting-started/hardware-picoscope.md`); USB `release_hardware`/`acquire_hardware` handoff tested alongside PicoScope 7 | Phase 3 | User follows `docs/user/getting-started/hardware-picoscope.md`, runs host-native `scoped --driver pico` against physical PicoScope 5444D MSO, captures real analog + MSO digital signals via `scope-cli` & UI, and hands USB cleanly to/from PicoScope 7 |
| **Phase 5** | Tier 1.5 Protocol Plugins & UI Annotations | `diff_channel`, `decode_uart`, `decode_spi`, `decode_can` plugins over `LogicSource` (both MSO digital pins and analog/diff Schmitt thresholds) with committed golden `.bin`/`.json` fixtures; protocol frame overlays & searchable `@tanstack/solid-virtual` decode table in `ui/`; per-plugin user & agent guides (`docs/user/plugins/{diff_channel,decode_uart,decode_spi,decode_can}.md` & `docs/agent/plugins/...`) | Phase 4 | User runs UART, SPI, and CAN decodes via `scope-cli analyze` (golden fixtures + live captures), inspects time-aligned decoded protocol overlays & table in UI, and verifies all user & agent plugin guides |
