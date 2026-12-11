# scope-lab — Spec Selection Record

**Date:** 2026-12-11
**Project name:** `scope-lab`
**Project root:** `~/Projects/tools/scope-lab` (new `tools/` category under `~/Projects/` for tools used by agents or users)
**GitHub repository (planned):** `justyourcasualbotbot/scope-lab` (not yet created on GitHub; creation block issued at Phase 7)
**Spec library scanned:** `~/Projects/tech-specs/` (8 specs enumerated; 0 non-spec files)
**Services & resources register:** [docs/services.md](services.md)

---

## 1. Project Summary & Input Brief (Self-Sufficient Seed for Doc 2)

`scope-lab` is a lean, deterministic, performance-first C++23 Linux daemon (`scoped` / `scope-labd`, binary naming finalized in Doc 2) that owns exclusive USB access to a mixed-signal oscilloscope, exposes a token-efficient CLI (`scope-cli`) and a loopback Unix-domain-socket + HTTP/WebSocket API for AI agents, and serves a lightweight browser UI over `ssh -L`.

- **Initial Target Hardware:** PicoScope 5444D MSO (`libps5000a`, `PICO_VARIANT_INFO` = `"5444DMSO"`): 4 analog channels (200 MHz, FlexRes 8/12/14/15/16-bit, 512 MS @ 8-bit / 256 MS @ >=12-bit), 16 MSO digital channels (`PORT0`: D0-D7, `PORT1`: D8-D15), and built-in AWG. Extensible via auto-selected device profiles (`config/profiles/ps5444d_mso.json` first) and a vendor-agnostic HAL (`IOscilloscope`), plus an always-buildable deterministic `MockDriver`.
- **Primary Signal Workload:** Embedded firmware bring-up and debugging — ADC/rails, Timers/PWM, 16-pin GPIO monitoring, SPI, UART, and CAN.
- **Core Architectural Principles:**
  - Protected Core Engine: pre-allocated, 64-byte-aligned mixed-signal SoA `SlabPool` (zero dynamic allocation on acquisition/decimation hot paths; strict isolation between 2 ping-pong live-preview slabs and a persisted capture ring buffer), raw `int16_t` ingestion with on-demand float materialization, SIMD-friendly `int16_t` min/max envelope decimator with fused single-pass stats, digital RLE/envelope compression, viewport-aware server-side re-decimation, unified `LogicSource` view across digital pins and thresholded analog/math channels, single-owner `std::stop_token` hardware worker with watchdog timeouts and signal-safe shutdown, Observe vs. Manual control arbitration lease, USB release/acquire handoff for PicoScope 7, and hard backend safety guardrails (mandatory `timeout_ms`, hard `max_samples_per_capture`, RAM-first + restricted `data_dir` persistence).
  - Two-Level Opt-In Plugin Registry: CMake compile-time exclusion (`option(SCOPED_PLUGIN_...)` + `configure_file()` generated registration, avoiding static-init linker drops) + runtime config filtering; pure-function stateless interfaces (`IMeasurementPlugin`, `IMathPlugin`, `IDecoderPlugin`).
  - Planned Plugin Tiers: Tier 1 (`basic_voltage`, `timing_edges`, `gpio_events`), Tier 1.5 (`diff_channel`, `decode_uart`, `decode_spi`, `decode_can`), Tier 2+ on demand (`fft_spectrum`, `i2c`, `lin`, continuous disk streaming, AWG, additional scope profiles via PR).
  - Control Planes: Loopback HTTP REST + binary `int16_t` WebSocket stream (`127.0.0.1`, Host/Origin checks, 1-slot drop-oldest mailbox for preview frames) + `0660` Unix domain socket (default for `scope-cli`); honest min/max downsampling on `slice` with `agent_inspection` broadcasts.
  - Browser UI: Minimal high-FPS Canvas (`uPlot`) analog traces + synchronized D0-D15 digital logic lanes + decoded protocol annotations + `Full Detail / Agent View` toggle & ghost overlay + Time/Voltage rulers + capabilities-driven dynamic controls + `Observe / Manual` switch + `Release USB` + Agent Activity Log.
  - Quality & Agent Workflow: `-Wall -Wextra -Wpedantic -Werror` (`SYSTEM` includes for vendor/PicoSDK headers), CMake presets (`minimal`, `dev-asan`, `dev-tsan` separate from ASan, `bench-release`), 100% offline CI using `MockDriver` + committed `.bin`/`.json` fixtures, plus repo-local skills (`scope-ops`, `scope-plugin-author`) and `CODEOWNERS` protecting core/HAL.
  - Initial Milestone Roadmap (input for Doc 5): Milestone 1 (Core skeleton + mixed-signal engine + `MockDriver` + Tier-1 plugins + UDS/HTTP + CLI + skills + ASan/TSan/bench), Milestone 2 (`PicoDriver` on real 5444D MSO hardware), Milestone 2.5 (SPI/UART/CAN/diff pack), Milestone 3 (Browser UI + binary WS streaming + Agent View), Milestone 4+ (on-demand extensions & profiles via PR).

---

## 2. Selected Spec Set (Assembled Layer by Layer)

All 5 specs were confirmed by the lead. Companion closure is satisfied upward: `web_ui_tech_spec.md` -> `system_architecture_spec.md` -> (`cpp23_tech_spec.md`, `typescript_tech_spec.md`) -> `base_tech_spec.md`.

| Layer | Spec | Strength | Spec summary says (verbatim) | Prompt / lead signal | Role in set |
|---|---|---|---|---|---|
| **base** | `base_tech_spec.md` | mandated | `"This document holds the **shared ideas** — the rules, processes, and principles every tech spec in this family carries regardless of language, toolchain, or stack."` | *(mandated in every set)* | Shared process, principles, contracts, planning, workflow |
| **language** | `cpp23_tech_spec.md` | language | `"It applies to every project written in C++23 (with CMake as its build system)."` | `"C++23 Linux daemon"`, `"Language & Standard: C++23, CMake"` | C++23/CMake realization of the base (standards, naming, error form, `deps.json`, build/test mechanics) |
| **language** | `typescript_tech_spec.md` | language | `"It applies to every project written in TypeScript — browser-side and Node-side code alike."` | Lead confirmed Option A: TypeScript (strict ESM + Vite + uPlot) for the browser UI | TypeScript strict-ESM realization of the base for the browser UI |
| **architecture** | `system_architecture_spec.md` | direct | `"It applies to process-based software — host-side services, desktop tools, CLIs, and networked backends."` | `"C++23 Linux daemon ... exposes a token-efficient CLI + loopback Unix-socket/HTTP/WebSocket API"` | Governs everything behind the transport surface (layers, contracts, concurrency, deployment) |
| **architecture (companion)** | `web_ui_tech_spec.md` | direct | `"It is a **companion document**: it applies only when a project includes a browser-based UI, and it is designed to be read alongside the architecture spec, never instead of it."` | `"serves a lightweight cross-OS browser UI tunneled over ssh -L"` | Browser UI layers, transport binding, and API projection seam (parent: `system_architecture_spec.md`) |

### Created Specs This Session
- **None.** Every required spec (base, both languages, and both architecture/companion specs) already existed in the spec library.

### Staged Files in `docs/` (Phase 6 — Copied, Never Moved)
- `docs/base_tech_spec.md`
- `docs/cpp23_tech_spec.md`
- `docs/typescript_tech_spec.md`
- `docs/system_architecture_spec.md`
- `docs/web_ui_tech_spec.md`

---

## 3. Near-Miss Register (Rejected Specs)

| Spec | Why not selected | Would apply if |
|---|---|---|
| `embedded_system_spec.md` | `"when a project contains no embedded firmware, this document is ignored in its entirety."` `scope-lab` is host-side Linux software that debugs embedded targets over an oscilloscope; it contains no MCU/SoC firmware. | Project adds custom MCU firmware (e.g., an on-board signal-generator or trigger-adapter MCU). |
| `embedded_c_tech_spec.md` | `"When a project contains no C firmware, this document is ignored in its entirety."` No C firmware is in scope. | C firmware is added to the project. |
| `hardware_tech_spec.md` | `"When a project's hardware is entirely pre-built and requires no design artifacts (an off-the-shelf board used as-is), this document is ignored in its entirety."` Uses an off-the-shelf PicoScope 5444D MSO over USB. | Project designs custom probe breakouts, attenuators, analog front-ends, or protection PCBs. |

---

## 4. Accepted Stack & Decisions

Settled during Phase 3b–4 (to be **ratified** in Doc 2's first round per `base_tech_spec.md` §2):

| Concern | Accepted choice | Alternatives considered | Recorded objections / notes |
|---|---|---|---|
| **Backend / Daemon / CLI** | C++23 + CMake + Ninja (`g++` 15.2 / `clang++` 21.1) | — (fixed by prompt) | Aligns with `cpp23_tech_spec.md` and `ws-workspaces/cpp23-web`. |
| **Server / Transport Stack** | Embedded C++23 **Boost.Asio + Boost.Beast** directly inside the daemon (serving loopback `127.0.0.1` HTTP/WS + static UI and `0660` Unix domain socket) | (B) Embedded HTTP/WS server behind external reverse proxy (e.g., Caddy); (C) other C++ server lib | Zero external proxy needed over `ssh -L`; Boost 1.90 header-only is already pinned in `cpp23-web` and proven in `lift-lab`. |
| **Browser UI Language & Stack** | **TypeScript** (strict ESM + Vite + `uPlot`, built as static assets served by the daemon) | (B) Plain JS/HTML/CSS with no build step | Avoids a language-spec gap, reuses `ws-error-typescript` and `cpp23-web` (Node 24 + `pnpm` + Playwright), and gives typed binary WS frame parsing. |
| **Containerization / Workspace** | **Hybrid:** reusable `$WS_ROOT/ws-workspaces/cpp23-web` for all offline C++23 builds, ASan/TSan/unit/bench tests, and UI builds/Playwright E2E; host-native (or thin USB-passthrough container in Milestone 2) for real PicoScope hardware (`-DSCOPED_DRIVER_PICO=ON` + `/opt/picoscope` + `/dev/bus/usb`) | (B) Pure host-native; (C) Project-local Dockerfile extending `cpp23-web` with PicoSDK | Keeps host clean and matches CI reproducibility for offline dev while avoiding premature PicoSDK container coupling before Milestone 2. |
| **Port Management** | **`portmap`** (`justyourcasualbotbot/ops-toolkit`) with persistent reservations: `scope-lab-api` -> `127.0.0.1:20700`, `scope-lab-dev-ui` -> `127.0.0.1:20710` | (B) Reserve `8080`; (C) Leave `TBD` | Reserved immediately at Phase 7; mandatory `scripts/portmap.sh` runtime contract recorded in `docs/services.md`. |

---

## 5. Existing Shared Repos Inventory (`$WS_ROOT` & GitHub Orgs)

Enumerated both local `$WS_ROOT/{ws-libs,ws-workspaces,ws-sandboxes}` and live GitHub orgs (`gh repo list ws-base-libs`, `ws-workspaces`, `ws-sandboxes`) on 2026-12-10 across both `<language>`-suffixed and legacy un-suffixed names.

### 5.1 Shared Repositories Audit

| Org / Repo | Cached in `$WS_ROOT`? | Capability | Verdict |
|---|---|---|---|
| `ws-base-libs/ws-error-cpp23` | Yes (`v0.2.0`) | Typed `Error<Code>` / `Result<T, Code>` over `std::expected` with optional context & source tracing | **Reuse** directly via `deps.json` across HAL, core, plugins, server, CLI |
| `ws-base-libs/ws-config-cpp23` | Yes (`v0.2.0`) | Three-tier JSON config loader, strict whitelist validation, hot-reload diffing | **Reuse** directly via `deps.json` for daemon config & profile validation |
| `ws-base-libs/ws-bus-cpp23` | Yes (`v0.2.0`) | Typed in-process pub/sub event bus, directed single-handler command dispatch, correlation IDs, bounded `RingBuffer` | **Reuse** directly via `deps.json` for control-plane commands/events (`agent_inspection`, lock/status broadcasts) |
| `ws-base-libs/ws-error-typescript` | Yes (`v0.1.0`) | Strict-ESM `Result<T, Code>`, `WsError`, exhaustive error-display map | **Reuse** directly via `deps.json` / UI `package.json` |
| `ws-base-libs/ws-error`, `ws-config`, `ws-eventbus` | No | Legacy un-suffixed C++23 repos | **Skip** — superseded by `-cpp23` variants above |
| `ws-base-libs/ws-error-embedded-c`, `ws-bus-embedded-c`, `ws-hal-stm32f7-embedded-c` | Yes | Embedded C17 / STM32F7 firmware libraries | **Not applicable** |
| `ws-workspaces/cpp23-web` | Yes | Ubuntu 26.04 container: GCC 15.2 (ASan/UBSan/TSan), Clang 21 + `clang-tidy`, CMake 4.5, Ninja, Boost 1.90 (Asio/Beast), `nlohmann_json`, `Catch2`, Node 24, `pnpm`, Playwright + Chromium/Firefox | **Reuse** for offline builds, ASan/TSan, benchmarks, UI builds & E2E |
| `ws-workspaces/stm32` | Yes | Containerized STM32 ARM cross-compile workspace | **Not applicable** |
| `ws-sandboxes/*` | Empty (`[]`) | None exist yet | **None** |

### 5.2 Universal Library Candidates vs. Project-Specific Code

No new external repositories are created at this stage. Candidates below start as clean, decoupled internal CMake targets inside `scope-lab` so they can be extracted to `ws-base-libs` later only on explicit lead approval (re-running the GitHub org + `$WS_ROOT` check before any mid-project base-lib creation):

- **Universal Library Candidates (keep decoupled internally for future extraction):**
  1. 64-byte-aligned fixed-slab arena / mixed-signal capture pool (`SlabPool`).
  2. SIMD-friendly `int16_t` min/max envelope decimator + fused single-pass stats + digital RLE/envelope compressor (future `ws-dsp-cpp23` candidate).
  3. Single-owner `std::stop_token` hardware/actor worker with watchdog deadlines & 1-slot drop-oldest preview mailbox (evaluate upstreaming into `ws-bus-cpp23` later if reused).
  4. CMake-generated opt-in `PluginRegistry` pattern.
  5. Loopback UDS + HTTP/WS server & CLI transport scaffolding over Boost.Asio/Boost.Beast (future `ws-http-cpp23` candidate across `lift-lab`, `ignis`, `scope-lab`).
- **Project-Specific Domain Code (`scope-lab`-only):** `IOscilloscope` HAL, `PicoDriver` (`libps5000a`), `MockDriver`, `DeviceProfile` definitions (`ps5444d_mso.json`), oscilloscope plugins (`basic_voltage`, `timing_edges`, `gpio_events`, `diff_channel`, `decode_uart`, `decode_spi`, `decode_can`), and the browser waveform UI.

---

## 6. Assumptions & Open Decisions for Doc 2

- **Binary & socket naming:** The project/repo is named `scope-lab`, while the initial design brief used daemon `scoped`, CLI `scope-cli`, and socket `/run/scoped/scoped.sock`. Doc 2 (`project_understanding.md`) should settle whether executables and runtime paths keep `scoped` / `scope-cli` or adopt `scope-labd` / `scope-lab` (or aliases).
- **Layout reconciliation:** Reconcile the draft layout from the initial design brief (`src/core`, `src/hal`, `web/`, `CMakePresets.json`) with `cpp23_tech_spec.md` §12 (`include/`, `src/`, `app/`, `deps.json`, `scripts/`) and `web_ui_tech_spec.md` (`ui/`, API projection seam) during Doc 2.
- **UI planning catalog (D1–D21):** `web_ui_tech_spec.md` §16 decision catalog (including API projection format, binary WS framing contract, state management, E2E test setup) is resolved in Doc 2's `## UI` section.
- **Milestone 2 hardware environment:** `/opt/picoscope` (`libps5000a`) is not yet installed on the host; settle host install vs. thin USB-passthrough container and PicoSDK reference docs in `$WS_ROOT/ws-docs/` before Milestone 2.
- **No changes proposed to existing library specs.**

---

## 7. Handoff

Spec selection and staging are complete. **Next step:** begin the doc-creation loop in `docs/base_tech_spec.md` §1–§2 (**the rest**), starting in a fresh context with **Doc 2 (`docs/project_understanding.md`)**, whose first round ratifies the accepted stack above, reconciles the design brief with the staged specs, and fills any `TBD` entries in [docs/services.md](services.md) (including the mandatory `scripts/portmap.sh` integration contract).
