# scope-lab — Testing Specification

**Document:** Doc 3 (`docs/testing_spec.md`)
**Status:** Accepted (2026-12-11) · **Amended:** 2026-12-19 (aligned with `web_ui_tech_spec.md` §10.6 `D22` Multi-Display Contract, `D19` Viewport Min/Max & Transition Matrix, and §12 visual/transition verification)
**Date:** 2026-12-11
**Project / Repository:** `scope-lab` (`justyourcasualbotbot/scope-lab`)
**Governing Inputs:**
- Doc 1: `docs/base_tech_spec.md` (§9, §13), `docs/system_architecture_spec.md` (§6.4, §16.8), `docs/cpp23_tech_spec.md` (§3, §11), `docs/typescript_tech_spec.md` (§3, §7), `docs/web_ui_tech_spec.md` (§4, §7.3, §10.6, §11.3, §12, §14)
- Doc 2: `docs/project_understanding.md` (Accepted), `docs/services.md`

---

## 1. Testing Philosophy & Scope

Every verification in `scope-lab` is deterministic, reproducible inside `$WS_ROOT/ws-workspaces/cpp23-web`, and runnable 100% offline using `MockDriver` and committed golden fixtures (`tests/fixtures/`). Physical PicoScope 5444D MSO verification runs strictly host-native at Phase 4 Hardware-in-the-Loop (HIL) and Gate-4B checkpoints — never on hosted CI runners.

Verification follows three ordered pillars:
1. **Functionality & Security (First):** Mixed-signal acquisition correctness, bus contracts, `LeaseLock` arbitration, `request_id` retry idempotency, plugin accuracy, and `local`/`lan` auth/TLS/CIDR/confinement guardrails.
2. **Visuals, Usability & Documentation (Second):** High-FPS analog + D0–D15 canvas clarity, `Full Detail / Agent View` ghost overlay legibility, Light & Dark WCAG 2.2 AA contrast, zero layout clipping across all approved D22 orientation-aware display classes (min/max edges and dynamic cross-class transitions), coarse-pointer/narrow-viewport hygiene, and hands-on clarity of `docs/user/` and `docs/agent/` guides.
3. **Performance & Resource Budgets (Third):** `0` hot-path heap allocations, SIMD/RLE throughput floors, binary WS encode latency, UI frame cadence, and gzipped JS bundle ceilings.

Core rules:
- **Standalone system testability:** Each of the 5 C++23 systems (`config`, `hardware`, `acquisition`, `analysis`, `transport`) is unit-tested standalone against an in-process `ws-bus-cpp23` with peer systems simulated via synthetic commands/events. No unit test requires a second real system.
- **Canonical invocations only:** Every CI job, task brief, and Gate-4 checklist invokes the canonical `scripts/*` wrappers from `docs/project_understanding.md` §7.3 — never ad-hoc `cmake`, `ctest`, or `vite` commands.
- **Behavioral coverage over vanity percentages:** Coverage is verified by exercising every system contract, every error code in `docs/project_understanding.md` §5, every security guardrail, every UI Always-Tested invariant, and every plugin's golden + malformed inputs — not by chasing an arbitrary line-coverage percentage.

---

## 2. The Four-Gate Verification Model

Realizes `system_architecture_spec.md` §16.8 and `web_ui_tech_spec.md` §12.4. Every task, stage, and phase closes through four ordered gates; any failing gate halts progression immediately.

| Gate | C++23 / Core / CLI Check | Browser UI (`ui/`) Check | Owner |
|---|---|---|---|
| **Gate 1 — Build & Static Quality** | `scripts/lint.sh` (`clang-format` + `clang-tidy`); `scripts/build.sh debug` and `scripts/build.sh minimal` pass under `-Wall -Wextra -Wpedantic -Werror` with zero warnings. | `scripts/generate_ui.sh` (clean diff); `scripts/lint_ui.sh` (Biome format, lint, import-boundary rules + `tsc --noEmit`); `scripts/build_ui.sh` emits content-hashed `ui/dist/` within bundle budget (`<= 250 KB` gzipped). | Sub-agent *(self-verify)* + Main agent *(review)* |
| **Gate 2 — Unit, Contract, View & Sanitizers** | `scripts/test.sh debug`, `scripts/test.sh minimal`, `scripts/test.sh dev-asan` (ASan+UBSan), `scripts/test.sh dev-tsan` (TSan, separate) — standalone system tests, plugin golden-fixture tests, zero-alloc hot-path check, mandatory security & deterministic fuzz corpus. | `scripts/test_ui.sh` — Vitest L1 Contract tests (mocked transport, binary WS decoder, golden C++ fixtures, auth/`ws-ticket`) and L2 View/A11y tests (all 4 states, error-display fallback, keyboard paths, container-extreme `@container` layout checks, and viewport-safe Tier-2 pref clamping). | Sub-agent *(self-verify)* |
| **Gate 3 — Integration, E2E, Cross-Compile & Benchmarks** | Real `scoped --driver mock` + `scope-cli` integration suite (UDS, loopback HTTP, reverse-SSH-equivalent socket/port, LAN HTTPS/TLS + Bearer + CIDR, isolated `portmap`); Clang 21 cross-compile + test pass; `scripts/bench.sh` (`bench-release` throughput & WS encode budgets). | `scripts/test_ui.sh e2e` — Playwright L3 smoke + **D22 Viewport Min/Max & Transition Matrix (§4.2.1)** against real `scoped --driver mock` on evergreen Chromium + Firefox across every route (`/` and `/captures/:id`, `local` & `lan` HTTPS/token modes, Light/Dark visual-reference alignment against `docs/ui-blueprints/`, min/max edge overflow/clipping assertions, dynamic cross-class resize/orientation transitions, and interaction/render latency checks). | Main agent *(or designated verifier)* |
| **Gate 3.5 — External Review *(Optional, Pre-Gate 4)*** | Governed by project-local skill `.agents/skills/external-code-review/`. Inside the Pre-4A Pause, main agent determines whether review is recommended for this stage, selects applicable lenses (`code-concurrency`, `security-threat-model`, `test-gap-spec-drift`, `cold-reader-docs`, `phase-gate-holistic`), tells the lead whether to open a **NEW** or **reuse** the current stage's AI Studio thread, and supports 3 lead overrides: `ai-studio` (push `dev` + emit handover prompt → lead pastes results → dedicated **Review-Triage Sub-Agent** filters nitpicks/hallucinations into `Accept`/`Defer`/`Reject`), `fallback` (if AI Studio hits limits: dispatch a read-only **Local Review Sub-Agent** with the same rubric), or `skip` (log reason in `docs/worklog.md`). Main agent stays free from line-by-line review triage. | Same Gate 3.5 flow for UI stages (contract drift, `ws-ticket`/token handling, Light/Dark & a11y gaps, D22 multi-display & `shell/` vs. `@container` boundary drift, cold-reader audit of `docs/user/operation/web-ui-guide.md`). | **Lead (AI Studio run + override) + Review-Triage / Local-Review Sub-Agent** |
| **Gate 4 — User Testing *(Every Stage)*** | **Pre-4A Pause:** Main agent reports Gates 1–3 summary to the lead, proposes Gate 3.5 mode + AI Studio thread guidance, states whether physical hardware is required (and if so, gives exact bench wiring/USB/PicoSDK setup instructions), and **stops for lead go-ahead (token + Gate 3.5 + hardware-ready check)** before launching Gate 4A.<br>**4A (Sub-Agent First Pass):** Gate-4 Testing Sub-Agent executes `tests/stage_<phase>_<stage>_user_test.md` first (throwaway cold-consumer sandbox under `tmp/sandbox/` for backend/core-only stages, live `scoped`/`scope-cli` on `MockDriver`, or host-native automated `PicoDriver` checks once lead confirms bench setup).<br>**4B (Lead Final Sign-Off):** Lead runs/confirms `tests/stage_<phase>_<stage>_user_test.md` (including all `[Human / Gate 4B]` physical bench actions such as probe-switch changes, PicoScope 7 handoff, and USB unplug/replug in Phase 4) and signs off stage/phase closure. | **Pre-4A Pause:** Same lead go-ahead (token + Gate 3.5 + hardware-ready check when applicable) before launching Gate 4A.<br>**4A:** Gate-4 Testing Sub-Agent exercises the stage's UI across all approved D22 classes (explicitly spot-checking each screen's **min and max** bounds against `docs/ui-blueprints/` design references and sweeping live **continuous resize & orientation-flip transitions**), Light/Dark visuals, `Full Detail / Agent View`, `Observe/Manual`, LAN token flow, and `docs/user/operation/web-ui-guide.md`.<br>**4B:** Lead performs final hands-on confirmation across approved D22 classes (min/max visual fidelity + dynamic transition feel) before the next stage begins. | **Sub-Agent (4A, after lead go-ahead + HW setup) → Lead (4B, final blocking gate per stage)** |

---

## 3. Test Suites & Directory Organization

```text
tests/
├── unit/                           # Catch2 standalone system & component unit tests
│   ├── config/                     # Three-tier config, whitelist fail-loud, hot-diff, ui.json watch
│   ├── hardware/                   # IOscilloscope, DeviceProfile intersection/fallback, MockDriver, HardwareWorker watchdog, LeaseLock
│   ├── acquisition/                # SlabPool alignment/isolation, zero-alloc check, SIMD decimator, fused stats, digital RLE/envelope, LogicSource, request_id cache, CaptureStore
│   ├── analysis/                   # 2-level PluginRegistry, float scratch arena, Tier 1 & Tier 1.5 plugin unit + golden tests
│   └── transport/                  # ApiDispatcher, AuthMiddleware, ws-ticket, CIDR filter, Host/Origin, binary WS framing, platform shims
├── security/                       # Mandatory security & deterministic parser fuzz/property corpus (Catch2, run under ASan+UBSan)
├── integration/                    # Real `scoped --driver mock` + `scope-cli` end-to-end (UDS, HTTP, LAN TLS, portmap isolation)
├── bench/                          # Catch2 BENCHMARK targets (built only under `bench-release`)
├── fixtures/                       # Committed deterministic `.bin` + `.json` captures (ADC/PWM/GPIO/UART/SPI/CAN + golden JSON/binary wire payloads)
├── hil/
│   └── phase4_hil_test.md          # Host-native PicoScope 5444D MSO hardware-in-the-loop checklist
└── stage_<phase>_<stage>_user_test.md  # Self-contained per-stage Gate-4 checklists

ui/tests/
├── contract/                       # L1 Vitest: transport client, binary WS decoder, projection registry, pending table, reconnect, auth/ws-ticket against golden C++ fixtures
├── views/                          # L2 Vitest: 4-state rendering, error-display map + fallback, rulers, Agent View toggle, keyboard/a11y, container-extreme layout & Tier-2 clamping
└── e2e/                            # L3 Playwright: real `scoped --driver mock` happy + failure flows (local & LAN token/TLS, Light/Dark) + D22 Viewport Min/Max & Transition Matrix (§4.2.1) on Chromium + Firefox
```

---

## 4. Mandatory Always-Tested Invariants

### 4.1 C++23 Core, Systems & Layer Invariants
1. **Zero hot-path heap allocations:** Scoped global `operator new` counter asserts exactly `0` allocations during `SlabPool` acquire/release, `MockDriver` block fill into a `SlabHandle`, SIMD `int16_t` min/max decimation + fused stats, and digital RLE/envelope compression.
2. **Alignment & slab isolation:** Every `SlabPool` channel buffer is verified 64-byte aligned (`reinterpret_cast<uintptr_t>(ptr) % 64 == 0`); preview traffic never evicts or overwrites capture ring-buffer slabs.
3. **Compile-time isolation & `minimal` build:**
   - `app/main.cpp` compiles seeing only `include/user/` and generated `user_types.h` (enforced by CMake include-path scoping).
   - `minimal` preset compiles and passes with all `SCOPED_PLUGIN_*` options `OFF` and `SCOPED_DRIVER_PICO=OFF`, proving zero hard links to optional plugins or PicoSDK.
4. **Worker lifecycle & signal safety:** `HardwareWorker` cancels an armed capture within the configured `timeout_ms` watchdog and drains cleanly on `std::stop_token` without invoking driver teardown inside a signal handler.
5. **Control arbitration (`LeaseLock`):**
   - `Manual` mode rejects agent mutating commands with `HardwareErrorCode::ManualLockActive` (`409`).
   - Idle timeout (`manual_lock_idle_timeout_s`) and WS disconnect grace (`ws_disconnect_grace_s`) automatically revert `Manual` -> `Observe`.
6. **Three-tier config fail-loud:** Any non-whitelisted field in `config/user.config.json` fails startup (and rejects hot-reload leaving running values untouched) with `ConfigRejected` naming the offending field path; `requires_restart: true` changes escalate via `ConfigRequiresRestart` instead of half-applying.
7. **Idempotent capture retry & revision safety:** Repeating `POST /api/v1/capture` with an identical `request_id` returns the in-flight/cached `CaptureSummary` without re-arming hardware; mismatched `expected_config_revision` fails cleanly with `409 ConfigRevisionMismatch`.
8. **Error-code catalog completeness:** Every error code listed in `docs/project_understanding.md` §5 (`HardwareErrorCode`, `AcquisitionErrorCode`, `AnalysisErrorCode`, `TransportErrorCode`, plus lifecycle/config errors) has at least one automated test triggering it and asserting its HTTP status, wire `code`, non-empty `message`/`source`, and `correlation_id`.

### 4.2 Browser UI Always-Tested List (`web_ui_tech_spec.md` §12.3)
1. **Unknown error code fallback & narrow-viewport resilience:** An unrecognized wire error code renders the generic fallback presentation plus a copyable detail disclosure (`code`, `message`, `source`, `correlation_id`); shell-level degraded banners wrap cleanly on narrow (`360px`) and short-height (`<=500px`) viewports without pushing workspace content off-screen, and error disclosures scroll internally without clipping the copyable `correlation_id` (`§11.3`).
2. **Disconnect -> stale -> reconnect -> re-snapshot:** Dropping `/ws/stream` immediately surfaces the persistent shell degraded banner; reconnecting fetches fresh snapshots (`/api/v1/status`, `/api/v1/capabilities`, `/api/v1/config`) and restores a consistent view.
3. **Four-state contract on every view:** `/` and `/captures/:id` have L2 Vitest tests rendering `loading`, `empty`, `error`, and `data` from contract fixtures — never a blank screen.
4. **Config fail-loud & viewport-safe Tier-2 clamping (`config/ui.json`, `§14`):** Unknown/invalid Tier 1 key renders a visible degraded-config indicator and falls back to the default; writing an unknown Tier 2 user preference rejects and surfaces a visible error; geometry/density Tier-2 preferences (`activity_log_collapsed`, splitter widths, density) clamp safely per display class so saved desktop geometry never breaks narrow splits or drops tap targets below `44×44px`.
5. **Command timeout -> terminal -> retry:** Timed-out commands transition to a terminal error state with an inline Retry affordance that issues a fresh `correlation_id`; late responses arriving after timeout are logged and dropped (never applied).
6. **Conditional `lan` auth lifecycle (D9):** `401 Unauthorized` opens the in-memory token prompt (verified never written to `localStorage` or session URLs); submitting a valid token exchanges it via `POST /api/v1/auth/ws-ticket` and reconnects `/ws/stream`.
7. **Layer import & reflow ownership enforcement (`§4` rule 8):** Biome lint + contract test verify `views/` never imports `client/`, `client/` never imports `state/` or `views/`, `types/` imports nothing, and `ui-kit/` imports `types/` only; `shell/` owns viewport-class macro layout and cross-class transitions while `views/` and `ui-kit/` adapt via `@container` and design tokens (never scattered viewport media queries or UA sniffing).
8. **Min & max edge fidelity per screen and display class (`§10.6`, `§12.3`):** Both `/` and `/captures/:id` (and Phase 5 protocol overlays + decode table) render with zero unintended horizontal overflow (`scrollWidth <= clientWidth`), no clipped/occluded primary controls, and visual alignment against `docs/ui-blueprints/<screen-slug>/` at **both** the min and max edges of every approved D22 class (§4.2.1); reusable views and `ui-kit/` components pass L2 container-extreme layout checks.
9. **Dynamic cross-class transitions (`§7.3`, `§10.6`, `§12.3`):** Programmatically resizing and rotating across adjacent approved D22 boundaries (`1 ↔ 2 ↔ 3a ↔ 3b ↔ 4` and landscape ↔ portrait) while `/` or `/captures/:id` is active (with active rulers/zoom, open auth modal, or control rail/drawer open) preserves route context, active ruler/zoom state, open overlay content, and keyboard focus with zero boundary dead-zone errors or layout flicker.
10. **Narrow-viewport overlay & touch reachability (`§10.6`, `§12.3`):** Control drawers, bottom sheets, and auth modals remain reachable, focus-trapped, scrollable (`overscroll-behavior: contain`), and dismissible at `360px` width; coarse-pointer views enforce `100dvh`, `env(safe-area-inset-*)`, `scrollbar-gutter: stable`, `scroll-padding`, `>=44×44px` tap targets (`>=8px` spacing), `>=16px` form inputs, zero hover-only actions/tooltips, single-pointer + keyboard alternatives for ruler dragging and zoom/pan (WCAG 2.5.7), and reflow to `320px` CSS width (WCAG 1.4.10). Touch gestures are automated in Chromium only, because Playwright cannot send them to Firefox; Firefox is checked by hand at Gate 4.

#### 4.2.1 Viewport Min/Max & Transition Matrix (`web_ui_tech_spec.md` D22 & D19)
*(Active D22 profile for `scope-lab`, paired with `docs/ui-blueprints/<screen-slug>/` visual references authored ahead of Phase 3/5 UI screens.)*

| Display Class (D22) | Status | Viewport Rule | Min Edge (`W×H`) | Max Edge (`W×H`) | Visual & Reflow Contract |
|---|---|---|---|---|---|
| **1. Ultrawide / Large Desktop** | `Supported` | `width >= 1600px` | `1600×900` | `2560×1080` *(ultrawide cap)* | Waveform canvas scales cleanly up to cap while control rail/headers keep bounded widths & `45–75ch` text measures |
| **2. Standard Desktop Landscape** | `Primary` | `1280–1599px` & landscape (`W >= H`) | `1280×720` | `1599×900` | Full multi-pane oscilloscope shell (header + analog/digital canvas + persistent control rail + collapsible activity log) |
| **3a. Split-Screen / Tablet Landscape** | `Supported` | `900–1279px` & landscape (`W >= H`) | `900×640` | `1279×800` | Horizontal-first: keep waveform canvas wide; convert persistent control rail to slide-over drawer |
| **3b. Tight Split / Portrait Tablet / Vertical Monitor** | `Supported` | `640–899px` (any) OR `900–1440px` portrait (`H > W`) | `640×900` | `899×900` & `1080×1920` | Vertical-first stack (captures 50% 1080p splits `960×1080` & vertical monitors): waveform stack above tabbed control/log panel, zero horizontal scroll |
| **4. Mobile Web Portrait** | `Supported` | `360–639px` | `360×800` | `639×900` | Observe/triage & capture-inspection parity: single-column flow, `85dvh` bottom sheets for controls/log/decode rows, `>=44×44px` touch targets, `>=16px` inputs, single-pointer/keyboard ruler nudging *(heavy multi-channel config primary on `1–3a`)* |
| **5. Short-Height Landscape** | `Supported` | `max-height: 500px` | `800×480` | `1280×500` | Unstick secondary toolbars/filter strips so waveform viewport retains usable vertical height |

- **Transition sweep (L3):** Programmatically step `2560×1080 → 1600×900 → 1599×900 → 1280×720 → 1279×800 → 900×640 → 899×900 → 640×900 → 639×900 → 360×800`, plus landscape ↔ portrait (`1080×1920 ↔ 1920×1080`, `800×480 ↔ 480×800`) on `/` and `/captures/:id` with active rulers/overlay open, verifying zero horizontal overflow, zero dead-zone console/layout errors, and preserved route/ruler/overlay/focus state.
- **Visual-reference comparison method:** Automated L3 structured bounding-box/overflow/visibility assertions (`scrollWidth <= clientWidth`, primary controls/banners unclipped, `>=44px` coarse-pointer targets) paired with `docs/ui-blueprints/<screen-slug>/` visual comparison at Gate 4A/4B (optional Playwright visual baselines once screen blueprints lock).

### 4.3 Mandatory Security & Deterministic Fuzz Suite (CI)
Run on every push/PR under `debug` and `dev-asan` (ASan+UBSan):
- **Origin/Host validation:** Non-allowlisted `Host` or `Origin` headers rejected with `403 ForbiddenOrigin`.
- **LAN fail-closed guardrails:** Daemon startup in `transport.mode = "lan"` fails fatally (`InvalidTransportConfig`) when `SCOPED_API_TOKEN` is unset, or when both `tls_enabled` and `behind_tls_proxy` are `false`.
- **CIDR & Bearer auth:** Out-of-CIDR peers disconnected on accept, before TLS (`403 ForbiddenCidr` only on connections opened before the list changed); missing/wrong Bearer tokens rejected with `401 Unauthorized` (constant-time compare); expired or replayed `/ws/stream` tickets rejected with `401 InvalidWsTicket`.
- **Path confinement:** `capture_id` values containing `../`, `/`, `\`, or NUL bytes rejected with `400 InvalidCaptureId` on envelope, analyze, and `/raw` endpoints.
- **Body size limit:** Requests exceeding `max_request_body_bytes` rejected cleanly without exhausting memory.
- **Deterministic parser fuzz/property corpus:** Malformed JSON command/config envelopes, truncated/corrupted binary `int16_t` WS frames, and noisy/corrupted UART/SPI/CAN bitstreams run under ASan+UBSan with zero crashes, leaks, or undefined behavior.

---

## 5. Performance, Memory & Resource Budgets

Realizes `base_tech_spec.md` §13 and `web_ui_tech_spec.md` D14 (Standard tier). Benchmarks execute via `scripts/bench.sh` (`bench-release`: `-O3 -flto -DNDEBUG`).

| Metric | Product Target | CI Enforcement Floor / Ceiling | Verified At |
|---|---|---|---|
| Hot-path heap allocations (`SlabPool`, SIMD decimator, fused stats, digital RLE/envelope) | `0` allocs | **Hard fail:** `> 0` allocs | Gate 2 (Catch2 `operator new` counter) |
| Analog SIMD `int16_t` decimator + fused stats throughput (4 MS buffer, single thread) | `>= 400 MS/s` (`<= 10 ms`) | **CI fail floor:** `< 200 MS/s` | Gate 3 (`scripts/bench.sh`) |
| Digital RLE + envelope compressor throughput (4 MS 16-bit stream) | `>= 400 MS/s` (`<= 10 ms`) | **CI fail floor:** `< 200 MS/s` | Gate 3 (`scripts/bench.sh`) |
| Binary WS frame encode (4 analog + 16 digital, 1,200 bins) | `<= 5 ms` | **CI fail ceiling:** `> 10 ms` | Gate 3 (`scripts/bench.sh`) |
| UI interaction latency (ruler drag, toggle, control click) | `< 100 ms` | `< 100 ms` | Gate 3 (Playwright E2E) |
| UI first meaningful render | `< 2 s` | `< 2 s` | Gate 3 (Playwright E2E) |
| UI stream frame work (30–60 Hz binary WS + virtualized log/table) | `<= 16.6 ms` / frame | Render-cadence coalescing verified | Gate 2 & Gate 3 |
| UI initial gzipped JS bundle (`ui/dist/`) | `<= 250 KB` | **CI fail ceiling:** `> 250 KB` | Gate 1 (`scripts/build_ui.sh` size check) |

---

## 6. Timeouts, Timeout Triage, Determinism & Isolation

### 6.1 Per-Test Timeouts & Realism Rule
Time is a mandatory test dimension (`base_tech_spec.md` §13): every test that can block, wait on I/O, or spin carries an explicit timeout.

| Tier / Scope | Default Timeout (`debug` / normal) | Sanitizer / E2E Ceiling |
|---|---|---|
| C++23 Unit & Security/Fuzz Tests (CTest) | `30 s` | `60 s` (`dev-asan` / `dev-tsan`) |
| C++23 Integration Tests (CTest) | `60 s` | `60 s` |
| Vitest Unit / Contract / View (per test) | `10 s` | — |
| Playwright E2E, full suite (Chromium + Firefox, one after the other) / per test | `480 s` suite / `30 s` test | `1200 s` suite in hosted CI, whose machines are slower. A stuck test ends after its `30 s` |

**Timeout Triage & Realism Rule:** Whenever any test hits its timeout:
1. **Diagnose hang vs. legitimate work first:** Inspect whether the test deadlocked, leaked a socket/timer, or hit an algorithmic regression vs. deterministic work exceeding the limit under the active preset/runner.
2. **Verify timer realism:** Check whether the timeout is realistic for that workload/environment (e.g., `dev-tsan` instrumentation overhead, Playwright cold browser launch, or large fixture decimation).
3. **Act explicitly:** Fix hangs and regressions first; if the work is genuinely heavier and deterministic, add a **documented per-test or per-preset timeout override** with its rationale rather than blindly raising global timeouts or masking flakes with silent retries.

### 6.2 Determinism & Parallel-Safe Isolation
- **Deterministic clocks & scaled CI config:** C++ watchdog, lease idle, WS disconnect grace, and WS ping/pong timers accept an injectable clock interface in unit tests and use scaled CI config values in integration tests (`262,144` samples × `2 + 4` slabs ≈ 19 MB; `capture_timeout_default_ms = 2000`, `max = 10000`; `manual_lock_idle_timeout_s = 5`; `ws_disconnect_grace_s = 2`; `ws_heartbeat_interval_s = 2` / `timeout = 5`). Vitest L1–L2 tests use `vi.useFakeTimers()`.
- **Resource isolation:** HTTP/WS unit and integration tests bind ephemeral port `0` (`127.0.0.1:0`) and read back the OS-assigned port. Every test touching `data_dir`, UDS sockets, or `scripts/portmap.sh` uses a disposable `mktemp -d` directory and sets `PORTMAP_HOME=<tmpdir>` so host `~/.portmap/registry.json` and `var/captures` are never polluted.
- **Sanitizer separation:** `dev-asan` (ASan + UBSan) and `dev-tsan` (TSan) are strictly separate CMake presets and separate CI jobs — never combined.

---

## 7. CI Pipeline & Trigger Matrix

Hosted CI (`.github/workflows/ci.yml`) and local developer parity (`scripts/ci.sh` running inside `$WS_ROOT/ws-workspaces/cpp23-web`) execute the exact same canonical commands:

| Trigger | Jobs Executed | Gates Covered |
|---|---|---|
| **Every push & PR (Fast Gate)** | `scripts/lint.sh`, `scripts/build.sh debug`, `scripts/build.sh minimal`, `scripts/test.sh debug` (unit + security), `scripts/test.sh minimal`, `scripts/test.sh dev-asan`, `scripts/test.sh dev-tsan`, `scripts/generate_ui.sh` (clean-diff check), `scripts/lint_ui.sh`, `scripts/build_ui.sh` (incl. `<= 250 KB` bundle check), `scripts/test_ui.sh` (Vitest L1–L2) | Gates 1 & 2 |
| **PR to `main`, stage-gate & nightly (Deep Gate)** | All Fast Gate jobs **plus**: C++ integration suite (`scoped --driver mock` + `scope-cli` UDS/HTTP/LAN-TLS), `scripts/test_ui.sh e2e` (Playwright Chromium + Firefox, Light/Dark visuals, D22 Viewport Min/Max & Transition Matrix across `/` & `/captures/:id`, and latency budgets), Clang 21 cross-compile + test pass, `scripts/bench.sh` (`bench-release` throughput & WS encode budgets) | Gate 3 |
| **Host-native manual (Phase 4 & hardware releases)** | `scripts/build.sh pico-release`, `tests/hil/phase4_hil_test.md` against physical PicoScope 5444D MSO (never run on GitHub-hosted CI) | Gate 4B HIL |

**On-demand coverage:** `gcovr` (C++) and `pnpm --dir ui test:unit -- --coverage` (UI) may be run locally during review; there is no hard global line-coverage % gate in CI.

---

## 8. Golden Fixtures & Plugin Testing Discipline

- **Committed golden fixtures (`tests/fixtures/`):**
  - Compact synthetic & captured `.bin` + `.json` pairs covering: DC/sine/clipped analog rails (`basic_voltage`), PWM & dual-channel phase shift (`timing_edges`), 16-pin GPIO bursts (`gpio_events`), differential signal (`diff_channel`), UART 115200 8N1 with framing error (`decode_uart`), SPI Mode 0/3 multi-byte transactions (`decode_spi`), and CAN 2.0A/B frames with bit-stuffing & CRC checks (`decode_can`).
  - Golden REST & binary WS wire fixtures generated by C++ tests and asserted by Vitest L1 contract tests so backend/frontend wire drift fails Gate 2 immediately.
- **Every plugin test suite must cover:** (1) nominal golden fixture match within documented tolerance, (2) boundary/empty/short-buffer input, (3) clipped/noisy/malformed signal handling returning structured results or typed `AnalysisError`, and (4) runtime disabled (`PluginDisabled`) + invalid params (`InvalidPluginParams`) checks.

---

## 9. Gate-4 User-Testing Mechanics, Agent-First Handshake & HIL

### 9.1 Per-Stage Gate-4 Execution & Two-Stage Handshake (Pre-4A Pause → 4A → 4B)
- **Per-Stage Execution Rule:** Gate 4 runs at the end of **every stage** — never deferred to the end of a phase — so defects and documentation gaps are caught and fixed immediately before subsequent stages compound on them.
- **Checklist Location:** One self-contained checklist per stage at `tests/stage_<phase>_<stage>_user_test.md` (e.g., `tests/stage_0_1_user_test.md`, `tests/stage_2_2_user_test.md`, `tests/stage_3_2_user_test.md`).
- **Precondition:** Gates 1–3 must all pass cleanly for that stage before initiating Gate 4.
- **Two-Stage Gate-4 Handshake (Every Stage — with Optional Gate 3.5 External Review):**
  1. **Token, Gate 3.5 & Hardware-Setup Pause (Pre-4A — Mandatory Stop):** Immediately after Gates 1–3 pass for a stage, the main agent **stops**, reports a concise **Gates 1–3 findings summary** to the lead, states explicitly that **Stage `<phase>.<stage>` is ready for Gate 3.5 / Gate-4 testing**, proposes the stage-appropriate **Gate 3.5 review mode & AI Studio thread instruction** (`.agents/skills/external-code-review/`: recommended lenses + *"Open a NEW AI Studio thread"* vs. *"Reuse Stage `<phase>.<stage>` thread"* + `ai-studio` / `fallback` / `skip` options), and declares **`Hardware required: None (MockDriver / offline)`** or **`Hardware required: YES`** with the exact **Hardware Pre-Flight Setup Checklist** below.
  2. **Gate 3.5 — Optional External Review & Dedicated Triage Sub-Agent (Before Gate 4A):**
     - **`ai-studio`:** Version-Control Sub-Agent ensures `dev` is pushed; main agent emits the copy-paste handover prompt (naming branch `dev`, commit range, lenses, and strict output schema). When the lead pastes AI Studio's response back, the main agent saves it to `tmp/handoff/gate3_5_stage_<phase>_<stage>_raw.md` and dispatches a dedicated read-only **Review-Triage Sub-Agent** (keeping the main agent free from nitpicking) to verify every finding against actual files and accepted docs into `tmp/handoff/gate3_5_stage_<phase>_<stage>_triage.md` (`ACCEPT` / `DEFER` / `REJECT` with `file:line` evidence). Accepted `BLOCKER`/`MAJOR` fixes execute as targeted tasks through Gates 1–3 before Gate 4A starts.
     - **`fallback` (AI Studio rate-limit / unavailable override):** Main agent dispatches a read-only **Local Review Sub-Agent** applying the exact same lenses and triage schema directly into `tmp/handoff/gate3_5_stage_<phase>_<stage>_triage.md`.
     - **`skip`:** Recorded in `docs/worklog.md` as `Gate 3.5: Skipped (<reason>)` and execution proceeds directly to Gate 4A.
  3. **Gate 4A — Testing Sub-Agent First Pass:** Upon lead go-ahead (confirming token readiness, Gate 3.5 closure/skip, AND physical bench readiness on hardware stages), a dedicated **Gate-4 Testing Sub-Agent** runs all non-physical steps of `tests/stage_<phase>_<stage>_user_test.md` end-to-end as the first line of user-level verification and writes its report to `tmp/handoff/gate4_stage_<phase>_<stage>.md`. On hardware stages, its very first step verifies USB presence & capabilities (`"5444DMSO"`, `profile_matched: true`) and **immediately stops and escalates** if the device is missing, `DeviceBusy`, or reading an unexpected/floating/clipped signal (never retrying blindly or altering hardware settings outside the checklist). Any defect or doc friction discovered is fixed and re-verified through Gates 1–3 before handing off to Gate 4B.
  4. **Gate 4B — Lead Verification & Sign-Off:** Once Gate 4A passes cleanly, the main agent presents Gate 4A's report (plus runnable sandbox/app commands) alongside `tests/stage_<phase>_<stage>_user_test.md` to the **lead** for final hands-on verification — including every step tagged **`[Human / Gate 4B]`** (physical probe switch changes, USB unplug/replug, opening desktop PicoScope 7). A stage gate closes (and the next stage may start) only on explicit lead confirmation, recorded in `docs/worklog.md`. On the final stage of a phase, closing Gate 4B also closes the **Phase Gate** (`phase/<N>` tag).

### 9.1.1 Mandatory Hardware Pre-Flight Setup Protocol (Before Gate-4A Handoff on Hardware Stages)
Whenever a stage exercises physical hardware (Phase 4 `PicoDriver` bring-up, Phase 5 live-hardware protocol decode, or any hardware-regression stage), the main agent **must** present this tailored setup block during the **Pre-4A Pause** and wait for lead confirmation before launching the Gate-4A Testing Sub-Agent:
1. **Host & SDK readiness:** Confirm host-native execution (outside `cpp23-web`), `/opt/picoscope/lib/libps5000a.so` present, and udev permissions active (`lsusb | grep -i 0ce9` shows the PicoScope 5444D MSO).
2. **Exclusive USB clearance:** Confirm PicoScope 7 (and any previous `scoped` instance) is closed so the USB handle is free for Gate 4A.
3. **Physical probe & MSO wiring (stage-specific):** List the exact channels, probe attenuation switch positions (`1x` vs `10x`), ground clip connections, and test signal sources required for the stage (e.g., probe-cal / AWG / target MCU UART-SPI-CAN pins on `Ch A–D` and `PORT0`/`PORT1` `D0–D15`).
4. **Electrical safety sanity check:** Confirm test signal voltages stay within PicoScope 5444D MSO input limits (`±20 V` max measurement range / probe rating; `0–5 V` / logic-threshold safe range on MSO digital inputs) and common ground is verified before power-on.
5. **Explicit `[Human / Gate 4B]` boundary:** Clearly identify which checklist items Gate 4A will run automatically once wired vs. which physical-intervention steps (`1x`/`10x` switch flip, PicoScope 7 handoff, physical USB unplug/replug) are deferred to Gate 4B.

### 9.2 No Gate-3 Redundancy — Cold-Consumer Sandbox & Live Product Rules
Gate 4 validates **how the deliverable works for a real user, operator, or agent** — never merely re-running automated CI/unit/build suites that Gates 1–3 already verified:
- **Strict No Gate-3 Redundancy Rule:** Starting from Stage `1.2` onward, `tests/stage_<phase>_<stage>_user_test.md` checklists **must NOT** repeat `scripts/ci.sh deep`, `scripts/ci.sh fast`, or automated build/unit/sanitizer commands already proven in Gates 1–3. Gate 4 assumes Gates 1–3 are green and focuses exclusively on **hands-on interactive exploration, real-wire socket/network verification, multi-actor contention, visual/UX/accessibility walkthroughs, and deliverable documentation execution**.
- **For Backend / Core-Only Stages (`Stages 1.2–1.3` — before `scoped`/`scope-cli` or `ui/` exist):** Gate 4A dispatches the Gate-4 Testing Sub-Agent as a **cold consumer** given **only** the stage's public headers/contracts and its `docs/user/` + `docs/agent/` guides — with **zero internal project context** — to:
  1. Build and run a small **throwaway sandbox** under gitignored `tmp/sandbox/stage_<phase>_<stage>/` that MUST provide both a scripted **`--demo`** mode (deterministic end-to-end verification for Gate 4A) and an **`--interactive`** mode (menu/REPL for hands-on Gate 4B exploration) allowing the reviewer to interactively drive mixed-signal captures, zoom/slice viewports, trigger faults (analog clipping, timeouts, `LeaseLock` contention), run Tier-1 plugins, and inspect exact formatted error payloads.
  2. Write a **Cold-Consumer Audit** inside `tmp/handoff/gate4_stage_<phase>_<stage>.md` recording any doc gaps, header/integration friction, or unclear error formatting encountered without reading internal code.
- **For CLI / UI / Product Stages (Phase 2 onward):** Gate 4A/4B executes the live `scoped`, `scope-cli`, and Browser UI end-to-end by **following `docs/user/` and `docs/agent/` guides verbatim** across real sockets/networks (`curl` + real WS binary `SCPF` frames, real `ssh -R` reverse tunnels, LAN HTTPS + Bearer/`ws-ticket`, isolated no-Docker tarball installs, multi-actor lock contention, slow-wire throttling, WCAG 2.2 AA keyboard walkthroughs, Light/Dark visual checks, `Full Detail / Agent View`, and per-plugin guides).

### 9.3 Self-Contained Checklist Format & Regression Carry-Forward
- **Copy-Pasteable Setup Block:** Every `tests/stage_<phase>_<stage>_user_test.md` MUST open with a **Prerequisites & Setup** block stating the working directory (project root), copy-paste commands exporting required environment variables with safe defaults (`export WS_ROOT="${WS_ROOT:-$HOME/ws}"`), and required daemon/tool checks (Docker, `portmap`, or host `/opt/picoscope` on hardware stages). Every numbered step uses only canonical `scripts/` or live deliverable commands (with `${VAR:-default}` fallbacks), explicit observable expected outcomes across **Interactive/Wire Behavior, Visuals/UX/Accessibility, and Deliverable Docs**, and `[ ]` checkboxes covering both happy and failure paths — **without duplicating Gate 3 `scripts/ci.sh` runs**.
- **Regression Carry-Forward:** Each stage's checklist verifies the new stage deliverables plus a compact hands-on regression section for prior stages in the same phase. Starting from Phase 2/3 onward, every phase's final stage carries forward the **Core Scope-Lab Smoke** (`scoped --driver mock` + `scope-cli capture/analyze/slice` + Browser UI live waveform & `Agent View` ghost overlay).

### 9.4 Phase 4 Host-Native Hardware-in-the-Loop (HIL — `tests/hil/phase4_hil_test.md`)
Executed host-native on the Linux machine connected to the physical PicoScope 5444D MSO (`/opt/picoscope` + udev rule + `pico-release`), strictly after completing the §9.1.1 Hardware Pre-Flight Setup Protocol:
1. **`[Gate 4A -> 4B]`** Follow `docs/user/getting-started/hardware-picoscope.md` verbatim; verify `/api/v1/capabilities` reports `"5444DMSO"`, `profile_matched: true`, 4 FlexRes channels, 16 MSO digital channels, and AWG presence.
2. **`[Gate 4A -> 4B]`** Capture the pre-wired probe-cal / function-generator signal at 8-bit, 12-bit, and 16-bit FlexRes and verify `basic_voltage` + `timing_edges` accuracy against expected values.
3. **`[Gate 4A -> 4B]`** Verify 16-pin MSO (`PORT0` D0–D7, `PORT1` D8–D15) loopback/GPIO capture and threshold switching.
4. **`[Human / Gate 4B]`** Physically toggle probe attenuation (`1x` vs `10x`), update channel config, and verify reported volts scale accurately and display the matching UI badge.
5. **`[Human / Gate 4B]`** Verify USB handoff: `scope-cli hardware release` → open desktop PicoScope 7 & capture → close PicoScope 7 → `scope-cli hardware acquire` → resume `scoped` capture without restarting the daemon.
6. **`[Human / Gate 4B]`** Verify clean recovery on physical USB unplug/replug (`DeviceNotFound` degraded state -> `acquire` recovery).
7. **`[Gate 4A -> 4B]`** **Unreachable-trigger watchdog abort on real hardware:** arm `Normal` trigger above the live signal amplitude, confirm `ps5000aStop` aborts cleanly at `timeout_ms` (`504 CaptureTimeout`), and confirm subsequent captures succeed without wedging the USB handle.
8. **`[Gate 4A -> 4B]`** **Real analog clipping/overrange:** set voltage range below the physical probe-cal/test signal amplitude and verify `clipped: true` in CLI stats and a visible clip indicator in the Browser UI.
9. **`[Human / Gate 4B]`** **Live USB preview + agent interleaving UX:** observe live physical traces in the Browser UI while issuing `scope-cli capture` and `scope-cli slice`, verifying smooth pause/resume and accurate ghost overlays on real signals.

### 9.5 Phase-Level Gate-4 Focus Matrix

| Phase | Per-Stage Checklists | Gate-4A / 4B Focus (Interactive, Real-Wire, UX & Deliverable Docs — No Gate-3 Duplication) |
|---|---|---|
| **Phase 0** | `tests/stage_0_<S>_user_test.md` | Clean `cpp23-web` scaffold, `scripts/portmap.sh list` (`20700`/`20710`), cold-consumer verification of `deps.json` & canonical scripts |
| **Phase 1** | `tests/stage_1_<S>_user_test.md` | Cold-consumer sandbox (`tmp/sandbox/`) with both **`--demo` and `--interactive`** modes (`Stages 1.2–1.3`): interactive mixed-signal captures, viewport zoom/slicing, clipping/timeout/lock fault injection, Tier-1 plugins, formatted errors, and Tier-1 `docs/user/plugins/` + `docs/agent/plugins/` |
| **Phase 2** | `tests/stage_2_<S>_user_test.md` | Live HTTP/HTTPS/UDS wire checks (`curl` + real WS binary `SCPF` frames, `ws-ticket` replay `401`, live `403 ForbiddenOrigin`/`ForbiddenCidr`), real `ssh -R` tunnel walkthrough (incl. mid-capture drop + `--request-id` recovery), `scope-cli export` `.bin`/`.json` inspection, isolated no-Docker tarball `--user` install outside repo, and `docs/user/getting-started/` + `docs/agent/operation/` |
| **Phase 3** | `tests/stage_3_<S>_user_test.md` | Hands-on Chromium & Firefox browser UX: kill/restart `scoped` stale-banner + auto re-snapshot, `401` in-memory token modal (DevTools zero-`localStorage` + `?ticket=` check), live `config/ui.json` hot-edit & degraded banner, `not-found` recovery, keyboard-only WCAG 2.2 AA & Light/Dark contrast, **D22 min/max visual-reference spot-checks (`docs/ui-blueprints/`) & live continuous resize/orientation-flip transitions across Classes `1, 2, 3a, 3b, 4, 5`** on `/` and `/captures/:id`, two-tab + `scope-cli` live lock contention & `ws_disconnect_grace_s` expiry, DevTools Slow 3G preview backpressure, ruler drag & keyboard/tap nudging + paused wheel-zoom/pan, error recovery + copyable `correlation_id`, and `docs/user/operation/web-ui-guide.md` + `troubleshooting.md` |
| **Phase 4** | `tests/stage_4_<S>_user_test.md` + `tests/hil/phase4_hil_test.md` | All 9 host-native physical PicoScope 5444D MSO HIL checks (incl. unreachable-trigger `ps5000aStop` watchdog abort, real analog clipping CLI+UI indicator, live USB preview + `scope-cli` ghost overlay interleaving, PicoScope 7 USB handoff, unplug/replug) and `docs/user/getting-started/hardware-picoscope.md` |
| **Phase 5** | `tests/stage_5_<S>_user_test.md` | Live & golden UART/SPI/CAN/`diff_channel` decodes, 10,000-packet virtualized decode table scroll/search/filter + click-to-jump canvas alignment, corrupted UART framing & CAN CRC error visuals in Dark & Light themes, **D22 min/max edge & continuous resize/orientation-flip checks on protocol overlays & decode table across Classes `1, 2, 3a, 3b, 4, 5`**, optional `[Human / Gate 4B — Optional Bench]` MCU/differential wiring, Tier-1.5 dual plugin docs, and Core Scope-Lab Smoke carry-forward |
