# scope-lab — Execution Worklog

**Document:** Doc 7 (`docs/worklog.md`)
**Format:** Append-only execution audit trail. Every completed Task ID, Stage Gate, or Phase Gate appends a new `---`-separated section at the bottom. Earlier entries are never rewritten or deleted.

---

## Bootstrap — Planning Document Set (`2026-12-11`)

- **Scope:** Doc 1 spec-set assembly (`docs/spec_selection.md` + 5 staged specs) through Doc 5 acceptance and Doc 7 initialization.
- **Document Status Snapshot:**
  - Doc 1 (`docs/base_tech_spec.md`, `docs/cpp23_tech_spec.md`, `docs/typescript_tech_spec.md`, `docs/system_architecture_spec.md`, `docs/web_ui_tech_spec.md`): **Staged & Accepted**
  - Doc 2 (`docs/project_understanding.md` + `docs/services.md`): **Accepted** (`2026-12-11`; C++23 + Boost.Asio/Beast + OpenSSL + SolidJS + Tailwind v4 + `uPlot` + `@tanstack/solid-virtual`, 5 Stage-1 systems, Multi-Mode Dual Communication `local`/`lan`/`relay_client` seam, `portmap` persistent claims `20700`/`20710`, `docs/user/` + `docs/agent/` deliverables, mandatory dual per-plugin docs)
  - Doc 3 (`docs/testing_spec.md`): **Accepted** (`2026-12-11`; Four-Gate model, `0` hot-path alloc invariant, throughput/WS/UI budgets, Timeout Triage Rule, Pre-4A Token & Hardware-Setup Pause + Gate 4A/4B handshake, Phase 4 host-native HIL)
  - Doc 4 (`docs/git_workflow.md`): **Accepted** (`2026-12-11`; `main` + `dev` model, `CODEOWNERS` protected core, Version-Control Sub-Agent, lead-only repo creation)
  - Doc 5 (`docs/project_plan.md`): **Accepted** (`2026-12-11`; 6 phases `0–5`, 11 stages, 27 self-contained tasks with disjoint parallel surfaces)
  - Doc 6 (`docs/agent_workflow.md`): **Draft** *(awaiting lead confirm-mode acceptance)*
  - Doc 7 (`docs/worklog.md`): **Initialized** (`2026-12-11`)
- **Next Action:** Lead confirmation of Doc 6 (`docs/agent_workflow.md`), lead creation of GitHub repository `justyourcasualbotbot/scope-lab` (if not yet created), then begin **Phase 0 / Stage `0.1` / Task `0.1.1`**.

---

## Planning Closure & Local Review Skill (`2026-12-11`)

- **Doc 6 (`docs/agent_workflow.md`):** **Accepted** (`2026-12-11`), including optional **Gate 3.5 (External Review via AI Studio with `ai-studio` / `fallback` / `skip` overrides)** and the dedicated read-only **Review-Triage / Local-Review Sub-Agent** (keeping the Main Agent free from review noise).
- **Doc 3 (`docs/testing_spec.md`):** Updated with Gate 3.5 integration in §2 and §9.1.
- **Project-Local Experimental Skill:** Authored and validated `.agents/skills/external-code-review/` (`SKILL.md` + `references/{stage-matrix,handover-template,triage-rubric}.md`) following `create-skill` Phases 0–5 (project-local only; not published to global `~/skills/`).
- **All Planning Docs (Docs 1–7) Complete & Accepted.** Ready for lead creation of `justyourcasualbotbot/scope-lab` on GitHub and go-ahead to begin **Phase 0 / Stage `0.1` / Task `0.1.1`**.

---

## Task `0.1.1` — C++23 Build Tooling, `deps.json`, Codegen & Smoke Test (`2026-12-11`)

- **Scope:** Created `.gitignore`, `CODEOWNERS`, `AGENTS.md`, `deps.json`, `schemas/deps.schema.json`, `CMakeLists.txt`, `CMakePresets.json` (all 7 presets into `build/<preset>/`), `cmake/{warnings.cmake,Dependencies.cmake,generate_user_types.cmake,generate_plugin_registry.cmake}`, `include/system/isystem.h`, canonical `scripts/{_in_workspace.sh,portmap.sh,build.sh,test.sh,lint.sh,bench.sh,clean.sh}`, and `tests/unit/smoke_test.cpp`.
- **Verification (Gates 1–2):**
  - `scripts/build.sh debug && scripts/test.sh debug`: **PASS** (0 warnings, 4/4 Catch2 tests)
  - `scripts/build.sh minimal && scripts/test.sh minimal`: **PASS** (0 warnings, 4/4 Catch2 tests, plugins disabled)
  - `scripts/build.sh dev-asan && scripts/test.sh dev-asan`: **PASS** (0 warnings, 4/4 Catch2 tests under ASan+UBSan+LSan)
  - `scripts/build.sh dev-tsan && scripts/test.sh dev-tsan`: **PASS** (0 warnings, 4/4 Catch2 tests under TSan)
  - `scripts/lint.sh && scripts/test.sh clang-tidy`: **PASS** (`deps.json` + host-path hygiene, `clang-format --dry-run --Werror`, Clang 21.1.8 + `clang-tidy --warnings-as-errors=*`, 4/4 tests)
  - `scripts/bench.sh bench-release`: **PASS** (0 warnings, `-O3 -flto=auto -DNDEBUG`)
  - Isolated `PORTMAP_HOME` check on `scripts/portmap.sh`: **PASS** (`portmap 1.2.0`, host registry untouched)
- **Handoff:** `tmp/handoff/0.1.1.md`

---

## Task `0.1.1` Contract Alignment Pass (`2026-12-11`)

- **Scope:** Aligned `include/system/isystem.h` (`namespace ws::systems`, exact `SystemErrorCode`, `Health`, `HealthStatus`, `ISystem::initialize/start/stop/name/version/health` per `cpp23_tech_spec.md` §7), `CMakeLists.txt` & `CMakePresets.json` (7 exact MVP plugins `BASIC_VOLTAGE`, `TIMING_EDGES`, `GPIO_EVENTS`, `DIFF_CHANNEL`, `DECODE_UART`, `DECODE_SPI`, `DECODE_CAN`; removed `FFT`/`MEASUREMENTS`/`PROTOCOL_DECODERS`; all 7 `OFF` in `minimal`), `cmake/generate_user_types.cmake` (verbatim guard-preserving concatenation from `include/system/` + self-containment checks under user-only include root per `cpp23_tech_spec.md` §8.5), `tests/unit/smoke_test.cpp`, and `AGENTS.md`.
- **Verification (Gates 1–2):** `debug`, `minimal` (`0` plugins), `dev-asan`, `dev-tsan`, `scripts/lint.sh`, and `clang-tidy` all **PASS** (0 warnings, 4/4 Catch2 tests each).
- **Handoff:** `tmp/handoff/0.1.1.md`

---

## Task `0.1.2` — Default Configs, `ps5444d_mso.json` Profile, Wire Schemas & `api_projection.md` (`2026-12-11`)

- **Scope:** Created three-tier config files (`config/app.config.json`, `config/user.config.json`, `config/ui.json`, `config/ci.config.json`, `config/systems/{config,hardware,acquisition,analysis,transport}.json`), `config/profiles/ps5444d_mso.json`, Draft-07 wire schemas (`schemas/{common,api,ws_events}.schema.json` — 105 definitions, 0 dangling `$ref`s), and `docs/api_projection.md` v0.1.
- **Verification:** Strict JSON duplicate-key parse, `ws-config-cpp23` field/whitelist/bounds checks, Draft-07 schema reachability check, and zero host absolute paths inside `cpp23-web`: **PASS**.
- **Handoff:** `tmp/handoff/0.1.2.md`

---

## Task `0.1.3` — Browser UI Scaffold (`ui/`) & Canonical `scripts/*_ui.sh` Wrappers (`2026-12-11`)

- **Scope:** Created `ui/` SolidJS `1.9.20` + `@solidjs/router` `1.0.3` + `@tanstack/solid-virtual` `3.13.59` + `uplot` `1.6.32` + Tailwind CSS `4.3.5` + TypeScript `5.9.3` + Vite `8.4.0` + Biome `2.6.9` + Vitest `5.1.2` + Playwright `1.65.1` + `json-schema-to-typescript` `16.0.0` + `ws-error-typescript` `v0.1.0` (`pnpm@12.25.1` exact pins & lockfile), generated deterministic wire types (`ui/src/types/generated/`), and authored `scripts/{generate_ui,lint_ui,test_ui,build_ui,dev_ui}.sh`.
- **Verification:** `scripts/generate_ui.sh` (double-run SHA-256 identical), `scripts/lint_ui.sh` (incl. negative 4-layer Biome import boundary checks + `tsc --noEmit`), `scripts/build_ui.sh` (`4.44 KB` gzipped initial JS <= `250 KB` budget), `scripts/test_ui.sh` (4/4 Vitest + Playwright 1.65.1 `/opt/pw-browsers`), and `scripts/dev_ui.sh` isolated `PORTMAP_HOME` collision/claim/release: **PASS**.
- **Handoff:** `tmp/handoff/0.1.3.md`

---

## Task `0.1.4` — Tiered CI, `scripts/ci.sh`, Doc Indexes, `README.md` & Stage 0.1 Gate-4 Checklist (`2026-12-11`)

- **Scope:** Created tiered GitHub Actions CI (`.github/workflows/ci.yml`: 5 Fast Gate jobs + 3 Deep Gate jobs inside `ghcr.io/ws-workspaces/cpp23-web:latest`, invoking only canonical `scripts/*` wrappers), executable local CI parity runner (`scripts/ci.sh` supporting `fast` and `deep` modes with single-container delegation and isolated `PORTMAP_HOME` verification), zero-dead-link deliverable doc indexes (`docs/user/README.md`, `docs/agent/README.md`), `README.md` with verbatim canonical command set and `portmap` reservations (`20700`/`20710`), and self-contained Gate-4 checklist `tests/stage_0_1_user_test.md` (with Cold-Consumer Sandbox under `tmp/sandbox/stage_0_1/` and happy/failure checkboxes).
- **Verification (Gates 1–2 + local Gate 3 parity):**
  - YAML parse + canonical-only check (`.github/workflows/ci.yml`, 8 jobs) + path hygiene + relative link check: **PASS**
  - Consecutive `scripts/generate_ui.sh` zero-diff SHA-256 check: **PASS**
  - `scripts/ci.sh fast`: **PASS** (`3s`, all 11 Fast Gate steps green)
  - `scripts/ci.sh deep`: **PASS** (`3s` cached / `6s` first `bench-release`, host isolated `PORTMAP_HOME` collision refusal exit `1` + Clang 21 4/4 tests + `bench-release` + guarded integration/E2E checks)
  - Cold-Consumer Sandbox dry-run (`tmp/sandbox/stage_0_1/`, cleaned up): **PASS** (`debug` 7 plugins, `minimal` 0 plugins, user-root `<isystem.h>` isolation refusal)
- **Handoff:** `tmp/handoff/0.1.4.md`

---

## Stage `0.1` — Gate 3.5 External Review (`2026-12-11`)

- **Gate 3.5:** Skipped (`low-risk / Stage 0.1 bootstrap scaffold`, lead-approved at Pre-4A Pause). Proceeding to Gate 4A Testing Sub-Agent (`tests/stage_0_1_user_test.md`).


---

## Stage `0.1` — Doc Polish (AI Studio Cold-Reader Findings) (`2026-12-11`)

- **Scope:** Addressed all 5 newcomer onboarding & cold-reader findings by splitting contributor/workspace bootstrap into `docs/dev/README.md` (`Docker`, `$WS_ROOT`, `ws-workspaces/cpp23-web`, `ws-base-libs`, `portmap >= 1.2.0`, optional `/opt/picoscope`, CMake presets, CI parity, and planning/architecture docs index), refactoring root `README.md` to an end-user-first entry point (Project Status banner, 3-audience Documentation Map, Quick Start + honest Phase 2/3/4 runtime guide, `portmap 1.2+` canonical command set, zero internal process jargon), and cleaning `docs/user/README.md` & `docs/agent/README.md` (`Planned — coming soon`, zero internal Phase/Stage/Gate jargon, zero broken links).
- **Verification:** Relative Markdown link audit (43/43 links valid across 4 doc files), zero host absolute paths, zero forbidden jargon, and `scripts/ci.sh fast` (`3s`, all 11 steps green): **PASS**.
- **Handoff:** `tmp/handoff/0.1.4-docs.md`

---

## Stage `0.1` — End-User Packaging Decision & README Quick-Start Split (`2026-12-11`)

- **Scope:** Recorded the standalone no-Docker end-user packaging model in Doc 2 (`docs/project_understanding.md` §8.4) & Doc 5 (`docs/project_plan.md` Task `2.2.3`) and updated root `README.md` to split **End-User Quick Start (No Docker Required)** (GitHub Release tarballs `scope-lab-vX.Y.Z-linux-x86_64.tar.gz` starting at `v0.1.0` / Phase 2 with `./install.sh [--user|--system|--cli-only]`, `skills/scope-ops/`, `99-picoscope.rules`, `scoped.service`, Phase 0 not-yet-published note, and 3-line install preview) from **Developer Quick Start (Building From Source — Requires Docker Workspace)** (linking `docs/dev/README.md`, Phase 0 build/verify commands, and verbatim Canonical Command Set).
- **Verification:** `README.md` relative link check (8/8 valid), zero host absolute paths, zero internal process jargon in `README.md`, and `scripts/ci.sh fast`: **PASS**.

---

## Stage `0.1` & Phase 0 — Gate Closure (`2026-12-11`)

- **Gate 1 (Build & Static Quality):** PASS (`scripts/lint.sh`, `build.sh debug`, `build.sh minimal`, `generate_ui.sh`, `lint_ui.sh`, `build_ui.sh` `4.44 KB` / `250 KB` gzipped JS)
- **Gate 2 (Unit, Contract & Sanitizers):** PASS (`test.sh` `debug`/`minimal`/`dev-asan`/`dev-tsan` 4/4 each, `test_ui.sh` 4/4, 13 JSON configs + 3 Draft-07 wire schemas 105/105 defs)
- **Gate 3 (Deep Parity & Portmap):** PASS (`scripts/ci.sh deep`, Clang 21 4/4, `bench-release`, persistent `portmap` claims `20700` & `20710` intact, isolated `PORTMAP_HOME` collision refusal exit `1`)
- **Gate 3.5 (External Review):** Skipped for Stage `0.1` scaffold; lead ran an optional AI Studio cold-reader pass on READMEs -> applied `docs/dev/README.md` split, no-Docker end-user packaging model, and End-User vs Developer Quick Start polish (`ef2b188`, `773c710`).
- **Gate 4A (Testing Sub-Agent Cold-Consumer Sandbox):** PASS (`24/24` checklist + `4/4` extended sandbox probes, `0` blockers; report `tmp/handoff/gate4_stage_0_1.md`, sandbox `tmp/sandbox/stage_0_1/`).
- **Gate 4B (Lead Sign-Off):** **SIGNED OFF** (`2026-12-11`).
- **Phase 0 Closure Action:** Opening Phase 0 PR (`dev -> main`); annotated tag `phase/0` will be created on `main` immediately upon lead merge.


---

## Task `1.1.1` — `ConfigSystem` (`ws-sys-config`) (`2026-12-11`)

- **Scope:** Implemented `ConfigSystem` (`ws::systems::ISystem`) wrapping `ws-config-cpp23` and `ws-bus-cpp23`: self-contained `include/system/systems/config/config_types.h` (registered in `SCOPED_USER_TYPE_HEADERS` for `user_types.h`), `include/system/systems/config/config_system.h`, private `src/details/systems/config/file_watcher.h` (`std::jthread`/`std::stop_token` polling watcher with FNV-1a content fingerprint and deterministic `poll_once()`/`trigger_poll()`), `src/systems/config/{config_system.cpp,CMakeLists.txt}`, root `CMakeLists.txt` wiring, and Catch2 unit suite `tests/unit/config/config_system_test.cpp` (three-tier manifest + `extract_system_overrides`, fail-loud whitelist enforcement, leaf-level hot diffs, `requires_restart` escalation, malformed-JSON retention, `GetUiConfig`/`UiConfigUpdated`, and TSan concurrency).
- **Verification (Gates 1–2):**
  - `scripts/build.sh debug && scripts/test.sh debug`: **PASS** (0 warnings, 12/12 tests)
  - `scripts/build.sh minimal && scripts/test.sh minimal`: **PASS** (0 warnings, 12/12 tests)
  - `scripts/build.sh dev-asan && scripts/test.sh dev-asan`: **PASS** (0 warnings, 12/12 tests)
  - `scripts/build.sh dev-tsan && scripts/test.sh dev-tsan`: **PASS** (0 warnings, 12/12 tests)
  - `scripts/lint.sh && scripts/test.sh clang-tidy`: **PASS** (`deps.json` + host-path hygiene, `clang-format`, Clang 21 + `clang-tidy --warnings-as-errors=*`, 12/12 tests)
- **Handoff:** `tmp/handoff/1.1.1.md`


---

## Task `1.1.2` — `HardwareSystem` Public Types, `IOscilloscope`, `DeviceProfile` & `MockDriver` (`2026-12-16`)

- **Scope:** Implemented protected hardware HAL & profile foundations (`ws-sys-hardware` / `ws::sys::hardware`): self-contained `include/system/systems/hardware/hardware_types.h` (registered in `SCOPED_USER_TYPE_HEADERS` for verbatim `user_types.h` concatenation; all 12 `HardwareErrorCode` values, wire enums, DTOs, fixed-capacity zero-alloc `CapturedBlockMetadata`, and hardware bus commands/events), `include/system/systems/hardware/hardware_system.h` (Pimpl + injectable `ClockNowFn` / `DriverFactoryFn` hooks), `src/details/systems/hardware/ioscilloscope.h`, `src/details/systems/hardware/device_profile.{h,cpp}` (`ps5444d_mso.json` loader, capability intersection, unknown-variant fallback with `profile_matched: false`, and FlexRes config validation), `src/details/systems/hardware/mock_driver.{h,cpp}` (deterministic mixed-signal analog A–D + 16-bit MSO `PORT0`/`PORT1` synthesis with `0` capture-path heap allocations and thread-safe fault injection), `src/systems/hardware/CMakeLists.txt`, root `CMakeLists.txt` wiring, and Catch2 suite `tests/unit/hardware/mock_driver_profile_test.cpp`.
- **Verification (Gates 1–2):**
  - `scripts/build.sh debug && scripts/test.sh debug`: **PASS** (0 warnings, 18/18 tests)
  - `scripts/build.sh minimal && scripts/test.sh minimal`: **PASS** (0 warnings, 18/18 tests)
  - `scripts/build.sh dev-asan && scripts/test.sh dev-asan`: **PASS** (0 warnings, 18/18 tests, ASan+UBSan+LSan)
  - `scripts/build.sh dev-tsan && scripts/test.sh dev-tsan`: **PASS** (0 warnings, 18/18 tests, TSan)
  - `scripts/lint.sh && scripts/test.sh clang-tidy`: **PASS** (`deps.json` + host-path hygiene, `clang-format --dry-run --Werror`, Clang 21 + `clang-tidy --warnings-as-errors=*`, 18/18 tests)
- **Handoff:** `tmp/handoff/1.1.2.md`


---

## Task `1.1.3` — `HardwareWorker` + Watchdog, `LeaseLock`, `HardwareSystem` Bus Wiring & Stage `1.1` Integration (`2026-12-16`)

- **Scope:** Completed protected `HardwareSystem` (`ws-sys-hardware`) and Stage `1.1` integration: implemented thread-safe `LeaseLock` (`src/details/systems/hardware/lease_lock.{h,cpp}` with injectable `ClockNowFn`, `Observe`/`Manual` arbitration, `manual_lock_idle_timeout_s` and `ws_disconnect_grace_s` expiry, and `ForceReleaseLease`), single-owner `HardwareWorker` (`src/details/systems/hardware/hardware_worker.{h,cpp}` with bounded command queue/`QueueFull`, dedicated watchdog thread firing `abort_capture()` -> `CaptureTimeout`, zero-copy `ExecuteBlockCapture`, preview pause/resume, and `ReleaseHardware`/`AcquireHardware` handoff), `HardwareSystem` (`src/systems/hardware/hardware_system.cpp` with `ws-config-cpp23` loading, `ConfigChanged` hot-reload via `<systems/config/config_types.h>` only, and dual `hardware.control`/`hardware.work` `ws::Bus` endpoints), Catch2 unit suite (`tests/unit/hardware/hardware_system_test.cpp` covering all 12 `HardwareErrorCode` values, injectable-clock lease/watchdog determinism, preview pause/resume, and TSan concurrent bus stress), Stage `1.1` Gate 3 integration test (`tests/integration/stage_1_1_config_hardware_test.cpp` labeled `integration`), and Gate-4 user-testing checklist (`tests/stage_1_1_user_test.md` with Cold-Consumer Sandbox).
- **Verification (Gates 1–3):**
  - `scripts/lint.sh`: **PASS** (`deps.json` + host-path hygiene, `clang-format --dry-run --Werror`, Clang 21 + `clang-tidy --warnings-as-errors=*`)
  - `scripts/ci.sh fast`: **PASS** (0 warnings; `debug` 24/24, `minimal` 24/24, `dev-asan` 24/24, `dev-tsan` 24/24, UI codegen/lint/build `4.44 KB` / Vitest 4/4)
  - `scripts/ci.sh deep`: **PASS** (0 warnings; Clang 21 `clang-tidy` 24/24, `bench-release`, Stage `1.1` integration `-L integration` 1/1, isolated `PORTMAP_HOME` check)
  - Cold-Consumer Sandbox dry-run (`tests/stage_1_1_user_test.md` Sections 1 & 3): **PASS**
- **Handoff:** `tmp/handoff/1.1.3.md`


---

## Stage `1.1` — Gate 3.5 External Review Fixes (`2026-12-17`)

- **Scope:** Resolved all 9 verified `ACCEPT` findings (7 `MAJOR`, 2 `MINOR`) from `tmp/handoff/gate3_5_stage_1_1_triage.md`:
  - **#1 & #8 (`hardware_worker.{h,cpp}`):** Enforced strict `queue_mutex_ -> watchdog_mutex_` lock ordering; serialized all `driver_->abort_capture()` and `driver_->close()` calls under `watchdog_mutex_` (invoking `abort_capture()` only while `active_capture_stop_ != nullptr`); added `pending_release_requests_` to abort freshly dequeued `BlockCaptureTask`s immediately with `CaptureAborted`.
  - **#2 (`hardware_worker.{h,cpp}`):** Serialized all `HardwareWorker::state_` mutations under `queue_mutex_` via `set_state_locked()` (dispatching `on_state_change` outside locks) and re-checked `preview_enabled_`/`released_`/`stopping_` at frame/task completion so `StopPreview` reliably restores `HardwareState::Idle`.
  - **#3 (`hardware_worker.{h,cpp}`, `hardware_system.cpp`):** Added per-capture `on_config_applied` callback so `ExecuteBlockCapture` with `config_override` immediately commits `active_config`, increments `config_revision`, and publishes `HardwareConfigApplied` upon `driver_->apply_config()` success—staying consistent even if capture subsequently fails.
  - **#4 (`config_system.cpp`, `hardware_system.cpp`):** Parsed `minimum`/`maximum`/`enum` constraints in `build_schema_from_fields_metadata()` for atomic hot-reload rejection + `ConfigRejected`; validated entire `HardwareSystem::handle_config_changed()` diff batches atomically (including `capture_timeout_default_ms <= capture_timeout_max_ms`) emitting `ConfigRejected`; published `ConfigRejected` from `HardwareSystem::initialize()` on startup config/override rejection.
  - **#5 (`hardware_worker.cpp`):** Validated configs against intersected `worker_capabilities_` before `driver_->apply_config()` in `open_and_configure_driver()`, `handle_apply_config_task()`, and `handle_block_capture_task()`.
  - **#6 (`CODEOWNERS`, `tests/stage_1_1_user_test.md`):** Fixed `CODEOWNERS` to protect all six exact `systems/{hardware,acquisition}/` paths from `docs/git_workflow.md` §2 and tightened `tests/stage_1_1_user_test.md` §3.2 to assert all three `systems/hardware/` entries explicitly.
  - **#7 & #9 (`hardware_system.{h,cpp}`, `hardware_worker.{h,cpp}`, unit tests):** Aligned `HardwareSystemOptions::max_queue_depth` default to `64` and wired it to `hardware.work` `queue_capacity` (`OverflowPolicy::Reject`); bounded `StartPreview::num_samples` against `min(mode->max_buffer_samples, 4'000'000)` and hardened `prepare_preview_buffers()` against over-allocation/`std::bad_alloc`; added 8 regression Catch2 test cases covering all 9 findings (24 -> 32 total C++ tests).
- **Verification (Gates 1–3):**
  - `scripts/lint.sh`: **PASS** (0 warnings; `deps.json` + host-path hygiene, `clang-format --dry-run --Werror`, Clang 21 + `clang-tidy --warnings-as-errors=*`)
  - `scripts/ci.sh fast`: **PASS** (0 warnings; `debug` 32/32, `minimal` 32/32, `dev-asan` 32/32, `dev-tsan` 32/32, UI codegen/lint/build `4.44 KB` / Vitest 4/4)
  - `scripts/ci.sh deep`: **PASS** (0 warnings; Clang 21 `clang-tidy` 32/32, `bench-release`, Stage `1.1` integration `-L integration` 1/1, isolated `PORTMAP_HOME` check)
- **Handoff:** `tmp/handoff/1.1.3-gate3_5-fixes.md`

---

## Stage `1.1` — Closed (`2026-12-17`)

- **Gate 3.5 (External AI Studio Review + Read-Only Review-Triage):**
  - Initial pass (`1495191..e099cd3`, lenses `code-concurrency`, `test-gap-spec-drift`): `ACCEPT=9 (BLOCKER=0, MAJOR=7, MINOR=2) | DEFER=0 | REJECT=0 | SPEC_GAP=0` (`tmp/handoff/gate3_5_stage_1_1_triage.md`).
  - All 9 findings fixed and committed (`2a2b4e1`); same-thread AI Studio re-check (`e099cd3..2a2b4e1`) returned **`NO FINDINGS`**.
- **Gate 4A (Cold-Consumer Sandbox — Testing Sub-Agent):** **PASS** (`8/8` verification blocks, `0` blockers, `5` non-blocking ergonomics notes; `scripts/ci.sh deep` `6.67 s`, `32/32` C++ tests across all 5 presets, `1/1` Stage `1.1` integration test, UI `4.44 KB` / `250 KB` gzipped, `4/4` Vitest, `~/.portmap/registry.json` SHA-256 unchanged; `tmp/handoff/gate4_stage_1_1.md`).
- **Gate 4B (Lead Sign-Off):** **Signed off** (`2026-12-17`).
- **Status:** Stage `1.1` (`ConfigSystem` & Protected `HardwareSystem`) **CLOSED** on `dev`. Ready for **Stage `1.2`** (`AcquisitionSystem`: 64B-aligned `SlabPool`, SIMD decimator + fused stats, digital RLE/envelope compressor, `CaptureStore`, `LogicSource` & throughput benchmarks).

---

## Planning Doc Tightening — Gate 4 Interactive, Real-Wire & UX Verification (`2026-12-17`)

- **Scope:** Tightened Gate-4 user-testing rules strictly forward from Stage `1.2`+ across `docs/testing_spec.md` (§9.2–§9.5) and `docs/project_plan.md` (Stages `1.2`–`5.2`); Stage `1.1` (`tests/stage_1_1_user_test.md`) left untouched since Stage `1.1` Gate 4A/4B is already signed off (`c3fdcc8`).
- **Key Updates:**
  - Enforced strict **No Gate-3 Redundancy** rule (`tests/stage_<phase>_<stage>_user_test.md` must not repeat `scripts/ci.sh deep` or build/unit suites already proven in Gates 1–3).
  - Required Phase 1 (`Stages 1.2–1.3`) cold-consumer sandboxes (`tmp/sandbox/stage_1_{2,3}/`) to support both scripted `--demo` and `--interactive` exploration.
  - Added Stage `2.1` live socket/wire (`curl` + real WS `SCPF` frames, `ws-ticket` replay `401`, live `403`), Stage `2.2` real `ssh -R` drop/recovery + `scope-cli export` + out-of-repo no-Docker tarball `--user` install, Stage `3.1` browser kill/restart stale-banner & DevTools zero-`localStorage`/`?ticket=`/`ui.json` live-edit checks, and Stage `3.2` Chromium+Firefox keyboard/WCAG 2.2 AA, two-tab + CLI lock contention, DevTools Slow 3G backpressure, ruler drag/wheel-zoom, and error recovery UX walkthroughs.
  - Expanded Phase 4 HIL (`docs/testing_spec.md` §9.4 & Stage `4.1`) from 6 to **9 checks** (adding #7 unreachable-trigger `ps5000aStop` watchdog abort, #8 real analog clipping CLI+UI indicator, and #9 live USB preview + `scope-cli capture`/`slice` ghost-overlay interleaving UX).
  - Expanded Stage `5.2` with 10,000-packet decode table scroll/search/filter + click-to-jump alignment, corrupted UART/CAN error visuals in Dark & Light themes, and a concrete `[Human / Gate 4B — Optional Bench]` MCU/differential (`diff_channel`) wiring section.



---

## Task `1.2.1` — `acquisition_types.h`, `acquisition_system.h`, 64B-Aligned `SlabPool` & Zero-Copy `LogicSource` (`2026-12-17`)

- **Scope:** Implemented protected `AcquisitionSystem` foundations (`ws-sys-acquisition` / `ws::sys::acquisition`): self-contained `include/system/systems/acquisition/acquisition_types.h` (registered in `SCOPED_USER_TYPE_HEADERS` for verbatim `user_types.h` concatenation; all 9 `AcquisitionErrorCode` values, strict `is_valid_capture_id`, wire DTOs, zero-alloc atomic-ref-counted `SlabHandle`, read-only `CaptureViewRef`, and all 7 bus requests with explicit `::Response` aliases + 5 events), `include/system/systems/acquisition/acquisition_system.h` (Pimpl `ISystem` declaration + `AcquisitionSystemSettings`/`AcquisitionSystemOptions`), 64-byte-aligned SoA `SlabPool` (`src/details/systems/acquisition/slab_pool.{h,cpp}` with isolated preview/capture pools, per-plane 64B stride padding, and `0` post-construction allocations), zero-copy `LogicSource` (`src/details/systems/acquisition/logic_source.{h,cpp}` supporting `PORT0`/`PORT1` `D0..D15` and software Schmitt-triggered `int16_t`/`float` channels with bit-exact precomputed `int32_t` thresholds and NaN immunity), `src/systems/acquisition/CMakeLists.txt`, root `CMakeLists.txt` wiring, and Catch2 unit suite `tests/unit/acquisition/slab_pool_logic_test.cpp`.
- **Verification (Gates 1–2):**
  - `scripts/build.sh debug && scripts/test.sh debug`: **PASS** (`0` warnings, `39/39` tests, `0` hot-path allocs verified)
  - `scripts/build.sh minimal && scripts/test.sh minimal`: **PASS** (`0` warnings, `39/39` tests)
  - `scripts/build.sh dev-asan && scripts/test.sh dev-asan`: **PASS** (`0` warnings, `39/39` tests, ASan+UBSan+LSan)
  - `scripts/build.sh dev-tsan && scripts/test.sh dev-tsan`: **PASS** (`0` warnings, `39/39` tests, TSan)
  - `scripts/lint.sh && scripts/test.sh clang-tidy`: **PASS** (`deps.json` + host-path hygiene, `clang-format --dry-run --Werror`, Clang 21 + `clang-tidy --warnings-as-errors=*`, `39/39` tests)
- **Handoff:** `tmp/handoff/1.2.1.md`


---

## Task `1.2.2` — SIMD Analog Min/Max Decimator with Fused Stats & Digital RLE / Envelope Compressor (`2026-12-17`)

- **Scope:** Implemented protected `AcquisitionSystem` decimation & digital compression kernels (`ws-sys-acquisition`): single-pass, zero-alloc, SIMD-friendly `analog_decimator.{h,cpp}` (`decimate_analog_minmax_with_stats`, raw-only `decimate_analog_raw_minmax_with_stats`, and `compute_analog_stats` using division-free overflow-safe `floor(b * N / B)` partitioning, 32,768-sample chunked `int32_t` -> `int64_t` sum accumulation, inverted-gain `min_v <= max_v` ordering, and clip detection), `digital_compressor.{h,cpp}` (`compress_digital_rle` combining `PORT0`/`PORT1` with 32-sample SIMD fast-skip and zero-alloc truncation tail counting; `decimate_digital_envelope` computing `(low_mask, high_mask, toggle_mask)` and fused per-port `DigitalPortSummary` in a single SIMD pass), `src/systems/acquisition/CMakeLists.txt` wiring, and Catch2 suite `tests/unit/acquisition/decimator_compressor_test.cpp` (6 test cases incl. 1-sample glitch preservation, `1x`/`10x`/`100x`/inverted-gain fused stats, RLE round-trip/truncation, digital envelope semantics, and `0`-alloc proofs on 64B-aligned `SlabPool` buffers).
- **Verification (Gates 1–2 + `bench-release` SIMD probe):**
  - `scripts/build.sh debug && scripts/test.sh debug`: **PASS** (`0` warnings, `45/45` tests, `0` hot-path allocs verified)
  - `scripts/build.sh minimal && scripts/test.sh minimal`: **PASS** (`0` warnings, `45/45` tests)
  - `scripts/build.sh dev-asan && scripts/test.sh dev-asan`: **PASS** (`0` warnings, `45/45` tests, ASan+UBSan+LSan)
  - `scripts/build.sh dev-tsan && scripts/test.sh dev-tsan`: **PASS** (`0` warnings, `45/45` tests, TSan)
  - `scripts/lint.sh && scripts/test.sh clang-tidy`: **PASS** (`deps.json` + host-path hygiene, `clang-format --dry-run --Werror`, Clang 21 + `clang-tidy --warnings-as-errors=*`, `45/45` tests)
  - `bench-release` (`-O3 -flto=auto`, 4 MS -> 1200 bins): analog `~10,574 MS/s`, digital envelope dual-port `~8,603 MS/s`, digital RLE dual-port `~4,326 MS/s` (all well above `400 MS/s` target).
- **Handoff:** `tmp/handoff/1.2.2.md`


---

## Task `1.2.3` — `CaptureStore` (RAM Ring, Async Atomic Persistence, Confined `mmap` Reload, Raw Streams) & `RequestIdCache` (`2026-12-17`)

- **Scope:** Implemented protected `AcquisitionSystem` persistence, storage, and request idempotency components (`ws-sys-acquisition`): bounded LRU + TTL `RequestIdCache` (`src/details/systems/acquisition/request_id_cache.h` with injectable `ClockNowFn`, concurrent in-flight `std::shared_future` deduplication, generation-checked RAII `OwnerGuard`, non-cached failures, hot `set_ttl_s()`, and shutdown `cancel_all()`), `CaptureStore` (`src/details/systems/acquisition/capture_store.{h,cpp}` with 64-byte naturally-aligned `SoaBinHeader` `soa_int16_le_v1` binary format, canonical `CaptureRawSidecar` JSON serialization/validation matching `schemas/api.schema.json`, strict `is_valid_capture_id` + `openat`/`O_NOFOLLOW`/`renameat` path confinement rejecting traversal and symlinks, bounded RAM ring with slab pinning during async `std::jthread` atomic `.bin.tmp`/`.json.tmp` persistence, graceful `PersistenceFailed` RAM degradation, read-only 64B-aligned `mmap` cold reload with RAII `munmap` owner, and chunked `Bin`/`Json` raw-stream reader supporting both disk and RAM-only fallback), `src/systems/acquisition/CMakeLists.txt` wiring, and isolated `mkdtemp` Catch2 suite `tests/unit/acquisition/capture_store_test.cpp` (6 test cases).
- **Verification (Gates 1–2):**
  - `scripts/build.sh debug && scripts/test.sh debug`: **PASS** (`0` warnings, `51/51` tests)
  - `scripts/build.sh minimal && scripts/test.sh minimal`: **PASS** (`0` warnings, `51/51` tests)
  - `scripts/build.sh dev-asan && scripts/test.sh dev-asan`: **PASS** (`0` warnings, `51/51` tests, ASan+UBSan+LSan)
  - `scripts/build.sh dev-tsan && scripts/test.sh dev-tsan`: **PASS** (`0` warnings, `51/51` tests, TSan)
  - `scripts/lint.sh && scripts/test.sh clang-tidy`: **PASS** (`deps.json` + host-path hygiene, `clang-format --dry-run --Werror`, Clang 21 + `clang-tidy --warnings-as-errors=*`, `51/51` tests)
- **Handoff:** `tmp/handoff/1.2.3.md`


---

## Task `1.2.4` — `AcquisitionSystem` Bus Wiring, Stage `1.2` Integration, `acquisition_bench` & Gate-4 Checklist (`2026-12-17`)

- **Scope:** Completed protected `AcquisitionSystem` (`ws-sys-acquisition`) and Stage `1.2` verification: implemented `src/systems/acquisition/acquisition_system.cpp` (`ws-config-cpp23` validation & whitelist enforcement with `ConfigRejected`, atomic `ConfigChanged` hot-reload, dual `acquisition.control` / `acquisition.work` `ws::Bus` endpoints, zero-copy `SlabHandle` -> `HardwareSystem::ExecuteBlockCapture` orchestration, `RequestIdCache` dedup, fused `AnalogStats`/`DigitalPortSummary`, viewport re-decimation + `AgentInspectionRecorded`, strict `SlabPool`-before-`CaptureStore` destruction order, and strict `*_types.h`-only system isolation), added backwards-compatible `AcquisitionSystem::flush_persistence()`, wired `src/systems/acquisition/CMakeLists.txt` and root `CMakeLists.txt` (`scope_lab_acquisition_system_test`, `scope_lab_stage_1_2_integration_test` labeled `integration`, and `acquisition_bench` under `build/<preset>/bench/`), authored unit (`tests/unit/acquisition/acquisition_system_test.cpp`), integration (`tests/integration/stage_1_2_hardware_acquisition_test.cpp`), benchmark (`tests/bench/acquisition_bench.cpp`), and Gate-4 user-testing checklist (`tests/stage_1_2_user_test.md` with no Gate-3 CI duplication and Cold-Consumer Sandbox supporting both `--demo` and `--interactive` modes).
- **Verification (Gates 1–3):**
  - `scripts/lint.sh`: **PASS** (`deps.json` + host-path hygiene, `clang-format --dry-run --Werror`, Clang 21 + `clang-tidy --warnings-as-errors=*`)
  - `scripts/ci.sh fast`: **PASS** (`0` warnings; `debug` `56/56`, `minimal` `56/56`, `dev-asan` `56/56`, `dev-tsan` `56/56`, UI codegen/lint/build `4.44 KB` / Vitest `4/4`)
  - `scripts/ci.sh deep`: **PASS** (`0` warnings; Clang 21 `clang-tidy` `56/56`, `scripts/bench.sh` `acquisition_bench` `0` hot-path allocs & `10,201.3 MS/s` analog / `9,322.6 MS/s` analog raw / `8,932.3 MS/s` digital envelope / `4,268.4 MS/s` digital RLE — all well above `200 MS/s` CI floor and `400 MS/s` target, `-L integration` `2/2` Stage `1.1` + Stage `1.2`, isolated `PORTMAP_HOME` check)
  - Cold-Consumer Sandbox dry-run (`tests/stage_1_2_user_test.md` `--demo` + piped `--interactive` + include-root + `CODEOWNERS`): **PASS** (`tmp/sandbox/stage_1_2/` cleaned up)
- **Handoff:** `tmp/handoff/1.2.4.md`


---

## Stage `1.2` Gate 3.5 Fixes — Review Items `#1–#8` (`2026-12-17`)

- **Scope:** Resolved all 8 Gate 3.5 review items across protected `hardware/` and `acquisition/` core (`ACCEPT #1–#6`, folded `DEFER #7`, lead-approved `SPEC_GAP #8` Option A):
  1. Preserved all 12 originating `HardwareErrorCode` values structurally across `RequestCapture` (`CaptureError` / `CaptureResult` / `wire_code()`) and `CaptureFailed` without message scraping, keeping `acquisition_types.h` strictly self-contained.
  2. Eliminated signed `int64_t` subtraction overflow UB in `resolve_sample_slice_bounds()` by casting operands to `double` before subtracting (verified under UBSan with `INT64_MIN`/`INT64_MAX`).
  3. Implemented non-destructive `CaptureStore::evict_oldest_unpinned_ram_entry()` (skipping `persist_pending` and `use_count() != 1U`) and folded safe `persist_pending` waits on `idle_cv_` into `get_capture_view()`/`open_raw_stream()` (`#7`).
  4. Decoupled `RequestCapture` admission (`CaptureSubmission` + inline `request_capture_sync()`) onto an internal bounded capture-execution `std::jthread` so concurrent duplicate `request_id`s hit `AttachInFlight` (including failing captures with 1 hardware call), `CachedHit`s return immediately (`< 50 ms`), and `QueueFull` enforces `max_queue_depth`.
  5. Added `AbortCapture` on `hardware.control` and updated `AcquisitionSystem::stop()` to abort in-flight hardware work and join workers in `< 1 s` before releasing slabs and tearing down `SlabPool`.
  6. Hardened `tests/bench/acquisition_bench.cpp` against `-O3 -flto=auto` DCE with `__asm__ volatile` barriers and full folding of stats, port summaries, bins, and RLE transitions.
  7. Wired zero-copy 2-slab preview handoff (`SlabPool::acquire_preview()` -> `HardwareSystem::ExecutePreviewCapture` on `hardware.preview` yielding to block captures/aborts/releases -> `AcquisitionSystem` 1-slot drop-oldest decimation mailbox -> `PreviewEnvelopeReady` via `CapturePreviewFrame` and `StartPreviewStream`/`StopPreviewStream`).
- **Verification (Gates 1–3):**
  - `scripts/lint.sh`: **PASS** (`deps.json` + host-path hygiene, `clang-format --dry-run --Werror`, Clang 21 + `clang-tidy --warnings-as-errors=*`)
  - `scripts/ci.sh fast` + rebuilt sanitizer presets: **PASS** (`0` warnings; `debug` `63/63`, `minimal` `63/63`, `dev-asan` `63/63`, `dev-tsan` `63/63`, UI codegen/lint/build/Vitest)
  - `scripts/ci.sh deep`: **PASS** (`0` warnings; Clang 21 `clang-tidy` `63/63`, DCE-hardened `acquisition_bench` `0` hot-path allocs & `10,518.4 MS/s` analog raw / `10,169.0 MS/s` analog / `8,699.4 MS/s` digital envelope / `3,969.3 MS/s` digital RLE, `-L integration` `3/3` Stage `1.1` + Stage `1.2`, isolated `PORTMAP_HOME` check)
  - Cold-Consumer Sandbox dry-run (`tests/stage_1_2_user_test.md` `--demo` + piped `--interactive`, structured `wire_code() == "ManualLockActive"`): **PASS** (`tmp/sandbox/stage_1_2/` cleaned up)
- **Handoff:** `tmp/handoff/1.2.4-gate3_5-fixes.md`


---

## Stage `1.2` Gate 4A Polish — Non-Blocking Audit Notes `#1–#4` (`2026-12-17`)

- **Scope:** Addressed all 4 non-blocking Cold-Consumer Audit notes from `tmp/handoff/gate4_stage_1_2.md`:
  1. **Clean `format_capture_error()` aligned with `ws::format_error`:** Preserved raw unprefixed `message`, `source`, and `context` when wrapping upstream `HardwareError` / `BusError` into `CaptureError` (`src/systems/acquisition/acquisition_system.cpp`, `include/system/systems/acquisition/acquisition_system.h`), and updated `format_capture_error()` (`include/system/systems/acquisition/acquisition_types.h`) to delegate to `ws::format_error` (`"<wire_code>: <message> [<source>]"` with `<wire_domain>` fallback and zero duplicated prefix). Verified non-duplication across all 12 `HardwareErrorCode` values in `tests/unit/acquisition/acquisition_system_test.cpp`.
  2. **`CaptureError::is_upstream_error()` & canonical wire-code contract:** Added `is_upstream_error()` on `CaptureError` and `CaptureFailed` and documented on `CaptureError`, `CaptureSubmission::wait_for()`, and `request_capture_sync()` that `wire_domain()`/`wire_code()` are canonical whenever `is_upstream_error()` is true and `error.code` should only be switched on when `!is_upstream_error()`.
  3. **Removed test-only hook from public `AcquisitionSystemOptions`:** Removed `on_preview_decimate_hook` from `include/system/systems/acquisition/acquisition_system.h` and replaced it with an internal-only seam (`src/details/systems/acquisition/preview_decimator_hook.h` + `ScopedPreviewDecimateHook`) used solely by `tests/unit/acquisition/acquisition_system_test.cpp` so the 1-slot drop-oldest preview decimation test remains 100% deterministic and TSan-clean with zero public-API test hooks.
  4. **Aligned `tests/stage_1_2_user_test.md` & refreshed Gate 4B sandbox:** Added `[8/8]` 2-slab `PreviewEnvelopeReady` pinned-capture isolation (`--demo` and interactive option `p`), added the negative `<isystem.h>` user-only include-root check in Section 2.1, updated expected `format_capture_error()` formatting, and rebuilt/re-verified `tmp/sandbox/stage_1_2/run_sandbox.sh` against the fresh `build/debug` archives.
- **Verification (Gates 1–3 & Gate 4B Sandbox):**
  - `scripts/ci.sh fast`: **PASS** (`0` warnings; `deps.json` + host-path hygiene, `clang-format`, Clang 21 + `clang-tidy`, `debug` `63/63`, `minimal` `63/63`, `dev-asan` `63/63`, `dev-tsan` `63/63`, UI codegen/lint/build `4.44 KB` / Vitest `4/4`)
  - `scripts/ci.sh deep`: **PASS** (`0` warnings; Clang 21 `clang-tidy` `63/63`, `acquisition_bench` `0` hot-path allocs & `10,176.8 MS/s` analog / `10,260.8 MS/s` analog raw / `8,912.4 MS/s` digital envelope / `4,024.8 MS/s` digital RLE, `-L integration` `3/3`, isolated `PORTMAP_HOME` check)
  - Refreshed Gate 4B Sandbox (`./tmp/sandbox/stage_1_2/run_sandbox.sh --demo` `[1/8]–[8/8]` + piped `--interactive` incl. `p` + Section 2.1/2.2 checks): **PASS** (`tmp/sandbox/stage_1_2/` preserved ready for Gate 4B lead sign-off)

---

## Stage `1.2` — Closed (`2026-12-17`)

- **Gate 3.5 (External AI Studio Review + Read-Only Review-Triage):**
  - Initial pass (`0033c72..3f3a8b7`, lenses `code-concurrency`, `test-gap-spec-drift`): `ACCEPT=6 (BLOCKER=0, MAJOR=5, MINOR=1) | DEFER=1 | REJECT=0 | SPEC_GAP=1` (`tmp/handoff/gate3_5_stage_1_2_triage.md`).
  - All 8 items resolved (including folded `#7` and Option A zero-copy 2-slab `PreviewEnvelopeReady` wiring `#8`, commit `764c034`); AI Studio re-check (`3f3a8b7..764c034`) returned **`NO FINDINGS`**.
- **Gate 4A (Cold-Consumer Sandbox — Testing Sub-Agent):** **PASS** (`9/9` checks, `0` blockers, zero Gate-3 CI duplication; `tmp/handoff/gate4_stage_1_2.md`). All 4 non-blocking audit notes polished (`246f12c`) and re-verified across `scripts/ci.sh deep` (`63/63` CTest, `3/3` integration, DCE-proof `acquisition_bench` `10.2 GS/s` analog / `8.9 GS/s` digital with `0` hot-path allocs) + refreshed `--demo`/`--interactive` sandbox.
- **Gate 4B (Lead Sign-Off):** **Signed off** (`2026-12-17`).
- **Status:** Stage `1.2` (Protected `AcquisitionSystem`) **CLOSED** on `dev`. Ready for **Stage `1.3`** (`AnalysisSystem`, two-level `PluginRegistry`, Tier-1 plugins `basic_voltage`/`timing_edges`/`gpio_events`, golden fixtures, and mandatory dual User & Agent plugin docs — final stage of Phase 1).


---

## Task `1.3.1` — `AnalysisSystem`, Stateless Plugin Interfaces, `FloatScratchArena` & Two-Level `PluginRegistry` (`2026-12-17`)

- **Scope:** Implemented `AnalysisSystem` (`ws-sys-analysis` / `ws::sys::analysis`): self-contained `include/system/systems/analysis/analysis_types.h` (registered in `SCOPED_USER_TYPE_HEADERS` for verbatim `user_types.h` concatenation; all 6 `AnalysisErrorCode` values, structured `AnalyzeError`/`AnalyzeOutcome` preserving upstream `acquisition`/`bus` codes, `PluginKind`, `PluginDescriptor`, `DecodedPacket`, `MeasurementResult`, `MathChannelOutput`, `AnalyzeRequest`, `AnalyzeResult`, `ListPlugins`, `RunAnalysis`, `AnalysisCompleted`), stateless plugin contracts `include/system/systems/analysis/plugin_interfaces.h` (`IAnalysisPlugin`, `IMeasurementPlugin`, `IMathPlugin`, `IDecoderPlugin`, zero-alloc `PluginLogicSource`, `PluginExecutionContext`), Pimpl `include/system/systems/analysis/analysis_system.h` (with `run_analysis_sync()` helper and zero test-only hooks), 64-byte-aligned 4-slot `src/details/systems/analysis/float_scratch.h` (`FloatScratchArena`, `0` post-warmup allocs), thread-safe two-level `src/details/systems/analysis/plugin_registry.{h,cpp}` (`SCOPED_PLUGIN_ENABLED_<NAME>` + `SCOPED_PLUGIN_IMPL_<NAME>` compile-time gating + runtime `enabled_plugins` allowlist), `src/details/systems/analysis/plugin_context.cpp`, `src/systems/analysis/{analysis_system.cpp,CMakeLists.txt}`, root `CMakeLists.txt` wiring, and 7-case Catch2 suite `tests/unit/analysis/analysis_system_test.cpp`.
- **Verification (Gates 1–2):**
  - `scripts/build.sh debug && scripts/test.sh debug`: **PASS** (`0` warnings, `70/70` tests, `0` post-warmup arena & logic-source allocs verified)
  - `scripts/build.sh minimal && scripts/test.sh minimal`: **PASS** (`0` warnings, `70/70` tests, `ws::kEnabledPluginCount == 0U` & `PluginNotFound` verified)
  - `scripts/build.sh dev-asan && scripts/test.sh dev-asan`: **PASS** (`0` warnings, `70/70` tests, ASan+UBSan+LSan incl. `INT64_MIN`/`INT64_MAX` viewport clamp)
  - `scripts/build.sh dev-tsan && scripts/test.sh dev-tsan`: **PASS** (`0` warnings, `70/70` tests, TSan concurrent `ListPlugins`/`RunAnalysis`/`ConfigChanged` stress)
  - `scripts/lint.sh && scripts/test.sh clang-tidy`: **PASS** (`deps.json` + host-path hygiene, `clang-format --dry-run --Werror`, Clang 21 + `clang-tidy --warnings-as-errors=*`, `70/70` tests)
- **Handoff:** `tmp/handoff/1.3.1.md`


---

## Task `1.3.2` — Tier-1 Plugins (`basic_voltage`, `timing_edges`, `gpio_events`), Golden Fixtures & Phase 1 4-System Integration (`2026-12-18`)

- **Scope:** Implemented all three stateless Tier-1 `IMeasurementPlugin` implementations (`src/plugins/{basic_voltage,timing_edges,gpio_events}.cpp`) wired strictly behind `SCOPED_ENABLE_PLUGINS` + `SCOPED_PLUGIN_<NAME>` in `src/plugins/CMakeLists.txt` (zero static-init registration; `0` compiled plugins in `minimal`), committed three compact deterministic `soa_int16_le_v1` + `CaptureRawSidecar` golden fixtures (`tests/fixtures/{analog_sine_clipped,pwm_dual_ch,gpio_burst}.{bin,json}` loadable directly via `CaptureStore` 64B-aligned `mmap`), authored the Tier-1 plugin unit suite (`tests/unit/analysis/tier1_plugins_test.cpp`), and implemented the full Phase 1 4-system integration test (`tests/integration/stage_1_3_phase1_pipeline_test.cpp` wiring `ConfigSystem` + `HardwareSystem` [`MockDriver`] + `AcquisitionSystem` + `AnalysisSystem` over RAM, evicted cold `mmap`, `ConfigSystem::poll_watched_files()` hot-reload disable/restore, and reverse-order teardown).
- **Verification (Gates 1–3):**
  - `scripts/ci.sh fast`: **PASS** (`0` warnings; `deps.json` + host-path hygiene, `clang-format`, Clang 21 + `clang-tidy --warnings-as-errors=*`, `debug` `76/76`, `minimal` `73/73` [`0` built-in plugins], UI codegen/lint/build `4.44 KB` / Vitest `4/4`)
  - Rebuilt sanitizer presets: `dev-asan` `76/76` (ASan+UBSan+LSan) & `dev-tsan` `76/76` (TSan): **PASS** (`0` warnings)
  - `scripts/ci.sh deep`: **PASS** (`0` warnings; `debug` `76/76`, `minimal` `73/73`, `dev-asan` `76/76`, `dev-tsan` `76/76`, Clang 21 `clang-tidy` `76/76`, `bench-release` `0` hot-path allocs & `10,435.2 MS/s` analog / `9,118.2 MS/s` digital envelope / `4,253.6 MS/s` digital RLE, `-L integration` `4/4` [Stages `1.1`, `1.2`, `1.3`], UI checks, isolated `PORTMAP_HOME` check)
- **Handoff:** `tmp/handoff/1.3.2.md`


---

## Task `1.3.3` — Mandatory Dual Tier-1 Plugin Docs, Doc Indexes & Stage `1.3` Gate-4 Checklist (`2026-12-18`)

- **Scope:** Authored mandatory dual Tier-1 plugin documentation across `docs/user/plugins/{overview,basic_voltage,timing_edges,gpio_events}.md` (task-oriented human guides with zero internal process jargon) and `docs/agent/plugins/{authoring-guide,basic_voltage,timing_edges,gpio_events}.md` (compact schema references with verbatim Draft-07 `params_schema`, CLI/REST examples, exact output fields/units, warnings, and error codes), updated `docs/user/README.md` and `docs/agent/README.md` indexes converting the 4 newly authored Tier-1 plugin rows to live relative links (**Available**) while leaving upcoming rows in code formatting, and created `tests/stage_1_3_user_test.md` (strict No-Gate-3-Redundancy per `docs/testing_spec.md` §9.2–§9.3, Cold-Consumer Sandbox with `--demo`, `--interactive`, and `--dump-schemas` modes, `minimal` zero-plugin probe, include-root/system isolation checks, and automated dual-doc cold-reader + live Draft-07 schema parity audit).
- **Verification (Gates 1–3 & Sandbox Dry-Run):**
  - Doc hygiene & link check across all 11 touched docs (`docs/user/`, `docs/agent/`, `tests/stage_1_3_user_test.md`): **PASS** (`60/60` relative links valid, `0` host absolute paths, `0` internal process jargon in `docs/user/`, `3/3` live `ListPlugins` Draft-07 `params_schema` exact matches).
  - Cold-Consumer Sandbox dry-run (`tests/stage_1_3_user_test.md` `--demo`, piped `--interactive`, `minimal` zero-plugin probe, include-root/system isolation, `#pragma once` ban, live schema parity; `tmp/sandbox/stage_1_3*` cleaned up): **PASS** (`0` warnings).
  - `scripts/ci.sh fast`: **PASS** (`9s`, `0` warnings; `lint.sh`, `debug` `76/76`, `minimal` `73/73`, `dev-asan` `76/76`, `dev-tsan` `76/76`, UI codegen/lint/build `4.44 KB` / Vitest `4/4`).
- **Handoff:** `tmp/handoff/1.3.3.md`


---

## Stage `1.3` Gate 3.5 Fixes — Review Items `#1–#7` (`2026-12-18`)

- **Scope:** Resolved all 7 verified `ACCEPT` findings (`2 MAJOR`, `5 MINOR`) from `tmp/handoff/gate3_5_stage_1_3_triage.md`:
  1. Added Tier-1 override consumption seam (`std::string tier1_overrides_json`) to `HardwareSystemOptions`, `AcquisitionSystemOptions`, and `AnalysisSystemOptions` (`ISystem::initialize()` unchanged), deep-merging parsed JSON objects onto Tier-1 `values` via `ws::deep_merge()` before `ws::load_from_json(..., user_opt)` so non-whitelisted CI overrides validate against system schemas while Tier-2 `user.config.json` whitelist enforcement still applies strictly on top (invalid/non-object JSON fails loud with `ConfigRejected` + `InitFailed`). Verified 4-system startup directly from `config/ci.config.json` in `tests/integration/stage_1_3_phase1_pipeline_test.cpp`.
  2. Added self-contained `AcquisitionLimits` and `GetAcquisitionLimits` (`using Response = AcquisitionLimits`) in `include/system/systems/acquisition/acquisition_types.h`, registered its thread-safe handler on `acquisition.control` in `src/systems/acquisition/acquisition_system.cpp` (reflecting Tier-1, CI overrides, Tier-2 overrides, and hot-reloaded `default_envelope_bins`/`persist_captures`), updated `docs/api_projection.md` (`GET /api/v1/capabilities`), and added unit + CI integration bus assertions.
  3. Aligned `AnalysisSystemOptions::max_queue_depth` default from `64` to `32` (`include/system/systems/analysis/analysis_system.h`) matching `docs/project_understanding.md` §3.4.
  4. Fixed `timing_edges` rise/fall interpolation (`src/plugins/timing_edges.cpp`) via symmetric `find_rising_level_ns()` / `find_falling_level_ns()` true-bracketing scans when custom `threshold_v` lies outside `[low_pct, high_pct]`, verified on `pwm_dual_ch` and a synthetic `0–5 V` linear ramp (`0.4 V` / `4.6 V`) in `tests/unit/analysis/tier1_plugins_test.cpp`.
  5. Added `InvalidViewport` (`400`) and scoped `PluginExecutionFailed` (`500`) across all 3 user plugin guides (`docs/user/plugins/{basic_voltage,timing_edges,gpio_events}.md`) with zero internal jargon.
  6. Completed `gpio_events` example `rle_summary` payloads (`1 + total_edges` exact `gpio_burst` entries: 7 for `D3` with exact `7.32421875%` duty in `docs/user/plugins/gpio_events.md`, 9 for analog `Ch A` in `docs/agent/plugins/gpio_events.md`) so `rle_truncated: false` is self-consistent.
  7. Updated `docs/agent/plugins/authoring-guide.md` §3 Step 2 to document the 7 pre-declared MVP toggles and the `CMakePresets.json` (`minimal`) + `tests/unit/smoke_test.cpp` updates required for post-MVP toggles.
- **Verification (Gates 1–3):**
  - `scripts/lint.sh`: **PASS** (`deps.json` + host-path hygiene, `clang-format --dry-run --Werror`, Clang 21 + `clang-tidy --warnings-as-errors=*`)
  - `scripts/ci.sh fast` (with freshly rebuilt `dev-asan` and `dev-tsan`): **PASS** (`0` warnings; `debug` `80/80`, `minimal` `77/77`, `dev-asan` `80/80`, `dev-tsan` `80/80`, UI codegen/lint/build `4.44 KB` / Vitest `4/4`)
  - `scripts/ci.sh deep`: **PASS** (`0` warnings; Clang 21 `clang-tidy` `80/80`, `bench-release` `0` hot-path allocs & `10,394.6 MS/s` analog / `10,563.3 MS/s` analog raw / `9,142.1 MS/s` digital envelope / `4,214.1 MS/s` digital RLE, `-L integration` `5/5`, isolated `PORTMAP_HOME` check)
  - Doc link & hygiene audit: **PASS** (`19/19` relative links valid, `0` host absolute paths, `0` internal jargon in `docs/user/plugins/*.md`, `2/2` `gpio_events.md` JSON examples consistent)
- **Handoff:** `tmp/handoff/1.3.3-gate3_5-fixes.md`

---

## Stage `1.3` & Phase `1` — Closed (`2026-12-18`)

- **Gate 3.5 (External AI Studio Review + Read-Only Review-Triage — Stage `1.3` / Phase 1 Holistic Gate):**
  - Initial pass (`de76544..fa1d21c` / Phase 1 `1495191..fa1d21c`, lenses `code-concurrency`, `cold-reader-docs`, `phase-gate-holistic`): `ACCEPT=7 (BLOCKER=0, MAJOR=2, MINOR=5) | DEFER=0 | REJECT=0 | SPEC_GAP=0` (`tmp/handoff/gate3_5_stage_1_3_triage.md`).
  - All 7 items resolved and committed (`bc5d684`); AI Studio re-check (`fa1d21c..bc5d684`) returned **`NO FINDINGS`**.
- **Gate 4A (Cold-Consumer Sandbox + Cold-Reader Tier-1 Doc Audit — Testing Sub-Agent):** **PASS** (`10/10` PASS, `0` FAIL, `0` blockers, zero Gate-3 CI duplication; `60/60` relative doc links valid, `3/3` verbatim live Draft-07 `params_schema` parity, `minimal` `0`-plugin probe PASS, `GetAcquisitionLimits` verified over `ws::Bus`, tracked tree clean, `var/captures/` untouched, `~/.portmap/registry.json` SHA-256 unchanged; `tmp/handoff/gate4_stage_1_3.md`).
- **Gate 4B (Lead Sign-Off):** **Signed off** (`2026-12-18`).
- **Phase 1 Closure Summary:**
  - **Stage `1.1`:** `ConfigSystem` + Protected `HardwareSystem` (`IOscilloscope`, `DeviceProfile`, `MockDriver`, `HardwareWorker` + watchdog, `LeaseLock`) — CLOSED (`c3fdcc8`).
  - **Stage `1.2`:** Protected `AcquisitionSystem` (64B-aligned `SlabPool`, zero-copy `LogicSource`, SIMD `int16_t` decimator + fused stats, digital RLE/envelope compressor, `CaptureStore` atomic `.bin`/`.json` persistence + 64B `mmap` cold reload + raw streams, `RequestIdCache`, 2-slab `PreviewEnvelopeReady`, DCE-proof benchmarks `~10.4 GS/s` analog / `~9.1 GS/s` digital with `0` hot-path allocs) — CLOSED (`de76544`).
  - **Stage `1.3`:** `AnalysisSystem` (`FloatScratchArena`, two-level `PluginRegistry`, stateless Tier-1 plugins `basic_voltage`/`timing_edges`/`gpio_events`, committed `soa_int16_le_v1` golden fixtures, 4-system `config/ci.config.json` integration pipeline, and mandatory dual User & Agent Tier-1 plugin guides) — CLOSED (`2026-12-18`).
- **Next:** Open Phase 1 PR (`dev -> main`) for lead merge and `phase/1` tag before starting **Phase 2 / Stage `2.1`** (`src/details/platform/` + `TransportSystem`).


---

## Phase `1` Pre-PR Polish — Stage `1.3` Gate 4A Notes & `README.md` Refresh (`2026-12-18`)

- **Scope:** Updated `timing_edges` `pwm_dual_ch` example `"rising_edges": 4 -> 5` in `docs/{user,agent}/plugins/timing_edges.md`, removed unused Phase 0 `PluginFactoryFn`/`PluginRegistryEntry`/`SCOPED_REGISTER_PLUGIN` scaffold (plus unused `<memory>`/`<isystem.h>` includes) from `cmake/generate_plugin_registry.cmake` & `tests/unit/smoke_test.cpp`, and refreshed `README.md` status/Phase-0 lines to reflect the completed C++23 mixed-signal engine and built-in measurement plugins.
- **Verification:** Rebuilt `dev-asan`/`dev-tsan` and ran `scripts/ci.sh deep` — **PASS** (`0` warnings; `lint.sh`, `debug` `80/80`, `minimal` `77/77`, `dev-asan` `80/80`, `dev-tsan` `80/80`, Clang 21 `clang-tidy` `80/80`, `bench-release` `0` hot-path allocs & `10,403.4 MS/s` analog / `9,119.7 MS/s` digital envelope / `4,432.0 MS/s` digital RLE, `-L integration` `5/5`, UI `4.44 KB` / Vitest `4/4`, isolated `PORTMAP_HOME` check).
- **Hygiene:** `14/14` relative Markdown links valid across modified docs, `0` host absolute paths, `0` internal process jargon in `README.md` & `docs/user/plugins/timing_edges.md`, and `0` remaining scaffold references.


---

## Phase `1` Pre-Merge Documentation, Contract & CI Polish (`2026-12-18`)

- **Scope:**
  - **CI parity (`scripts/ci.sh`):** Added `scripts/build.sh dev-asan` and `scripts/build.sh dev-tsan` ahead of `test.sh dev-asan` and `test.sh dev-tsan` in the Fast Gate so incremental edits never run stale sanitizer binaries; also updated `check_generate_ui_deterministic()` to hash `ui/src/types/generated/` before/after consecutive `scripts/generate_ui.sh` runs so uncommitted schema regenerations validate cleanly before commit while still catching stale or hand-edited generated files.
  - **Onboarding & architecture docs (`AGENTS.md`, `docs/dev/README.md`):** Documented current `dev` state (4 implemented C++23 systems, `MockDriver`, 3 Tier-1 plugins, `acquisition_bench`, Phase 0 `ui/` scaffold vs. unimplemented `scoped`/`scope-cli`/`ws::sys::transport`/`PicoDriver`/Tier-1.5 plugins/live UI), added `scripts/ci.sh` and all 5 `scripts/*_ui.sh` wrappers, documented peer-system isolation, 7 declared vs. 3 implemented plugin semantics, structured upstream error handling, `0` hot-path allocs, `pico-release` caveat, `ws-error-typescript` pin & `pnpm install --frozen-lockfile` behavior, 4-system `ws::Bus` wiring pattern pointing to `tests/integration/stage_1_3_phase1_pipeline_test.cpp`, updated Fast Gate parity list, and added the `docs/*_tech_spec.md` precedence note.
  - **User & agent docs (`README.md`, `docs/user/plugins/overview.md`, `docs/agent/README.md`, `docs/agent/plugins/{basic_voltage,timing_edges,gpio_events,authoring-guide}.md`):** Added "What You Can Try Today" and replaced `Phase 2/3/4` with `v0.1.0`/`v0.2.0`/`v0.3.0` in `README.md` (zero internal jargon), clarified `ListPlugins` / `PluginNotFound` behavior for upcoming plugins in `docs/user/plugins/overview.md`, added current `dev` C++23 usage and `docs/agent_workflow.md` link in `docs/agent/README.md`, labeled `POST /api/v1/analyze` consistently as planned/upcoming with 3-line C++23 invocation snippets and `PluginExecutionFailed` (`500`) vs. `InvalidViewport` (`400`) clarifications across all 3 Tier-1 agent plugin docs, and linked `capture_store.h` + `analog_sine_clipped.json` in `authoring-guide.md` Step 6.
  - **Contract & reference alignment (`schemas/api.schema.json`, `ui/src/types/generated/api.ts`, `ui/src/shell/bootstrap.tsx`, `ui/tests/smoke.test.ts`, `docs/api_projection.md`, `docs/services.md`, `docs/project_understanding.md`, `docs/project_plan.md`):** Added optional `holder_id` to `CaptureRequest` and regenerated `ui/src/types/generated/api.ts` deterministically, aligned `UI_BUILD_METADATA.contractVersion` to `"0.1.0"`, refreshed `docs/api_projection.md` (Phase 1 header + Phase 5 `math_output` note) and `docs/services.md` (`scope-lab-dev-ui` scaffold note), and updated stale `scripts/portmap.sh status` references to `scripts/portmap.sh list`.
- **Verification (Gates 1–3):**
  - `scripts/generate_ui.sh`: **PASS** (deterministic `CaptureRequest.holder_id?: string` generated in `ui/src/types/generated/api.ts`).
  - `scripts/ci.sh deep`: **PASS** (`11s`, `0` warnings; `lint.sh`, `debug` `80/80`, `minimal` `77/77`, freshly built `dev-asan` `80/80`, freshly built `dev-tsan` `80/80`, Clang 21 `clang-tidy` `80/80`, `bench-release` `0` hot-path allocs & `10,509.9 MS/s` analog / `10,698.1 MS/s` analog raw / `9,184.8 MS/s` digital envelope / `4,372.9 MS/s` digital RLE, `-L integration` `5/5`, UI wire-codegen clean-diff / Biome / `tsc` / Vite build `4.43 KB` / Vitest `4/4`, isolated host `PORTMAP_HOME` check).
  - Doc link & hygiene audit: **PASS** (`85/85` relative Markdown links valid across all modified docs, `0` host absolute paths across all modified files, `0` internal process jargon in `README.md` and `docs/user/`).


---

## Pre-Phase-1 Hygiene Fixes, Deferred Debt Backlog & Phase 2+ Guardrails (`2026-12-18`)

- **Scope:**
  - **Protected core `CaptureStore` (`src/details/systems/acquisition/capture_store.cpp`, `tests/unit/acquisition/capture_store_test.cpp`):** Preserved `errno` immediately after `::mmap()` returns `MAP_FAILED` before `bin_file->fd.reset()` (and handled `nullptr` mappings cleanly); switched atomic temp-file opens from `O_CREAT | O_TRUNC` to `O_CREAT | O_EXCL` (keeping `O_WRONLY | O_NOFOLLOW | O_CLOEXEC`) so stale `.bin.tmp`/`.json.tmp` files are never silently truncated; moved best-effort `fsync_fd(dir_fd)` directly after each `::renameat(...)` inside `write_bin_file_atomic()` and `write_json_file_atomic()` so `.bin` directory entry durability precedes `.json` commit publication; added Catch2 test verifying `O_EXCL` refuses pre-existing stale `.bin.tmp`/`.json.tmp` collisions without truncating or unlinking them.
  - **File watcher (`src/details/systems/config/file_watcher.h`):** Removed `noexcept` from `compute_file_fingerprint()` and guarded `std::ifstream` I/O against `std::ios_base::failure`/`std::bad_alloc` so background watcher polls cannot trigger `std::terminate`.
  - **Spec & planning docs (`docs/cpp23_tech_spec.md`, `docs/project_plan.md`, `docs/dev/README.md`, `AGENTS.md`):** Un-blockquoted the two `cpp` code fences in `docs/cpp23_tech_spec.md` (§15.2 & §15.3) so lambda snippets `[this, id = cmd.correlation_id](Result r)` and `[this](auto const& cmd)` are never parsed as broken relative Markdown links; appended `## Tech Debt & Follow-Up Backlog` (with the Mandatory Holistic Planning Rule and 4 deferred items) to `docs/project_plan.md` and linked it from `docs/dev/README.md`; added `## Maintainability & CI Hygiene (Going Forward)` to `AGENTS.md`.
- **Verification (Gates 1–3):**
  - `scripts/lint.sh`: **PASS** (`0` warnings; `deps.json` + host-path hygiene, `clang-format --dry-run --Werror`, Clang 21 + `clang-tidy --warnings-as-errors=*`).
  - `scripts/ci.sh fast`: **PASS** (`62s`, `0` warnings; `debug` `81/81`, `minimal` `78/78`, `dev-asan` `81/81`, `dev-tsan` `81/81`, UI codegen/lint/build `4.43 KB` / Vitest `4/4`).
  - `scripts/test.sh clang-tidy`: **PASS** (`81/81` Clang 21 tests).
  - `scripts/bench.sh`: **PASS** (`0` hot-path allocs; `10,356.4 MS/s` analog / `10,513.0 MS/s` analog raw / `9,033.7 MS/s` digital envelope / `4,183.8 MS/s` digital RLE).
  - Doc link & path hygiene audit: **PASS** (`0` broken relative Markdown links and `0` host absolute paths across all modified files).

---

## Pre-Phase-2 Spec Sync & Project Plan Alignment (`2026-12-18`)

- **Scope:**
  - **Core tech specs (`docs/{base_tech_spec,cpp23_tech_spec,system_architecture_spec,typescript_tech_spec,web_ui_tech_spec}.md`):** Replaced all 5 specs verbatim from the updated spec library (`0664`, verified byte-for-byte via `cmp`/`sha256sum`; `0` stray duplicates).
  - **Wire `ApiError.severity` contract (`schemas/common.schema.json`, `ui/src/types/generated/{common,ws_events}.ts`, `docs/api_projection.md`):** Replaced `ApiError.recoverable: boolean` with 3-level `severity: "recoverable" | "degraded" | "fatal"`, regenerated TypeScript wire types deterministically via `scripts/generate_ui.sh`, and updated `docs/api_projection.md` §5 example & prose.
  - **3-root `app/main.cpp` isolation (`CMakeLists.txt`, `cmake/generate_user_types.cmake`):** Removed `systems/config/config_types.h` from `SCOPED_USER_TYPE_HEADERS` (leaving `hardware_types.h`, `acquisition_types.h`, `analysis_types.h`) and added a build-time check in `_scope_lab_verify_user_type_includes` rejecting any `#include <ws/...>` / `#include "ws/..."` not under `ws/error/` (or containing `..`). Zero Phase 1 tests required adjustment.
  - **Single authoritative manifest per dependency (`deps.json`, `schemas/deps.schema.json`, `scripts/lint.sh`, `AGENTS.md`, `docs/dev/README.md`, `ui/package.json`, `ui/pnpm-lock.yaml`):** Removed duplicate `ws-error-typescript` from `deps.json` `ws_libs`, added top-level `"native_manifests": { "ui": "ui/package.json" }`, updated `schemas/deps.schema.json` and `scripts/lint.sh` to enforce zero duplicate TS `ws_libs` and valid relative `native_manifests` paths, and switched `ui/package.json` `ws-error-typescript` pin from raw SHA to tag `#v0.1.0` (refreshed `ui/pnpm-lock.yaml` cleanly in `cpp23-web`, resolving to exact commit `6125847da2e3b09c8d0ee5c4a945d7641cc53d9d` and passing `--frozen-lockfile`).
  - **Project plan alignment (`docs/project_plan.md`):** Called out `ApiError.severity` in Tasks `2.1.2`, `2.2.1`, `3.1.1`, `3.1.2`; enforced 3-root include isolation in Stage `2.2` / Task `2.2.1`; added mandatory **Library Lifecycle Review** to Global Plan Invariants and Phase Gates `2.2`, `3.2`, `4.1`, `5.2`; inlined all WCAG 2.2 AA, Hardware Pre-Flight Setup Checklist, and 9 HIL check items so `0` residual `§` pointers remain in Phase 2–5 briefs (lines 316+); documented accepted Phase-0/1 baselines (`timestamp_ns`, `ui/src/types/generated/`, `ws-*-cpp23` `v0.2.0` + `cpp23-web` pins).
- **Verification:**
  - `./scripts/ci.sh fast`: **PASS** (`140s`, `0` warnings; `scripts/lint.sh` [Clang 21 + `clang-tidy`], `debug` `81/81`, `minimal` `78/78`, `dev-asan` `81/81`, `dev-tsan` `81/81`, UI codegen clean-diff / Biome / `tsc` / Vite build `4.43 KB / 250 KB` / Vitest `4/4`).
  - Schema & policy checks: Draft 2020-12 validation of `deps.json` against `schemas/deps.schema.json` **PASS**; `cmake -P` negative/positive tests on `_scope_lab_verify_user_type_includes` **PASS** (`ws/error/error.h` accepted; `ws/config/*`, `ws/bus/*`, `ws/error/../*` rejected); `111/111` relative Markdown links valid across `docs/`/`README.md`/`AGENTS.md`; `0` residual `§` pointers in `docs/project_plan.md` lines 316+.


---

## Pre-Phase-2 Tech Debt Step 1 — Extract `src/details/common/` Internal Helpers (`2026-12-18`)

- **Scope:** Resolved Tech Debt Backlog Item #1 ahead of Phase 2 (`TransportSystem` / `scope-cli`) with zero edits to `include/user/` or `include/system/` and zero behavioral changes to Phase 1 systems or plugins:
  - **Header-only internal utilities (`ws::details::common`):**
    - `src/details/common/string_helpers.h`: stdlib-only (`<string_view>`) `constexpr` `trim_ascii()` (`' '`, `'\t'`, `'\r'`, `'\n'`).
    - `src/details/common/json_helpers.h`: `<nlohmann/json.hpp>` + `string_helpers.h` only (zero `ws-config` dependency) non-throwing `parse_json_int()` (strict signed 64-bit bounds check rejecting `UINT64_MAX`, booleans, floats, and strings), `parse_json_bool()`, and `parse_json_non_empty_string_array()`.
    - `src/details/common/config_helpers.h`: `parse_json_object_string()`, `extract_tier1_values()`, `load_merged_system_config()` (with GCC 15 `std::optional<nlohmann::json>{std::in_place, ...}` wrapping), and `extract_error_field_path()`.
  - **Mechanical call-site migration (7 files):** Removed duplicated local anonymous-namespace helpers and unused `<cctype>` includes across `src/plugins/{basic_voltage,timing_edges,gpio_events}.cpp` (`string_helpers.h` only), `src/systems/config/config_system.cpp`, `src/systems/analysis/analysis_system.cpp`, and CODEOWNERS-protected `src/systems/{hardware/hardware_system,acquisition/acquisition_system}.cpp` (net ~440 duplicated lines removed across the 7 call sites).
  - **Focused unit tests & compile-time isolation guardrail (`CMakeLists.txt`, `tests/unit/common/{common_no_config_test,common_helpers_test}.cpp`):** Added 8 new Catch2 test cases (`81 -> 89` in full presets, `78 -> 86` in `minimal`), including `scope_lab_common_no_config_test` linking only `nlohmann_json::nlohmann_json` + `Catch2::Catch2WithMain` (no `ws::config`) to enforce `string_helpers.h`/`json_helpers.h` isolation at compile time.
  - **Backlog tracking (`docs/project_plan.md`):** Marked Tech Debt Backlog Item #1 as resolved while leaving Items #2–#4 intact.
- **Verification:**
  - `./scripts/ci.sh fast`: **PASS** (`73s`, `0` warnings; `scripts/lint.sh` [Clang 21 + `clang-tidy --warnings-as-errors=*`], `debug` `89/89`, `minimal` `86/86`, `dev-asan` `89/89`, `dev-tsan` `89/89`, UI codegen clean-diff / Biome / `tsc` / Vite build `4.43 KB / 250 KB` / Vitest `4/4`).
  - `./scripts/test.sh clang-tidy`: **PASS** (`89/89` Clang 21 tests).
  - `./scripts/lint.sh` & `./scripts/lint_ui.sh`: **PASS** (`0` warnings, `0` host absolute paths, `0` duplicate helper definitions remaining outside `src/details/common/`).


---

## Pre-Phase-2 Tech Debt Step 2 — CI Hardening, Lint Coverage, `pnpm` Store Alignment & Backlog Update (`2026-12-18`)

- **Scope:** Resolved Tech Debt Backlog Item #2 and hardened CI/scripts ahead of Phase 2 (`TransportSystem` / `scoped` / `scope-cli`):
  - **Local composite actions:**
    - `.github/actions/checkout-ws-libs/action.yml`: parses pinned `cpp23` entries from `deps.json` (failing loud if the expected `{"ws-error-cpp23", "ws-config-cpp23", "ws-bus-cpp23"}` set ever drifts) and runs `actions/checkout@v4` with zero hardcoded `v0.2.0` refs anywhere in `.github/`.
    - `.github/actions/setup-ccache/action.yml`: restores/saves job-scoped `${{ github.workspace }}/.ccache` via `actions/cache@v4`, installs `ccache` cleanly inside root CI containers when absent, exports `CCACHE_*` + `CMAKE_CXX_COMPILER_LAUNCHER=ccache` into `$GITHUB_ENV` (gracefully skipping if unavailable), and zeroes per-run stats.
  - **CI workflow hardening (`.github/workflows/ci.yml`):** Pinned all 8 jobs from `:latest` to immutable `ghcr.io/ws-workspaces/cpp23-web:sha-30292ff`, replaced 21 hardcoded `ws-libs` checkout steps across the 7 C++ jobs with `./.github/actions/checkout-ws-libs`, added distinct `./.github/actions/setup-ccache` keys across all 7 C++ jobs, and added `actions/cache@v4` for `${{ env.pnpm_config_store_dir }}` in `fast-ui` and `deep-ui-e2e`.
  - **Lint coverage (`scripts/lint.sh`):** Added `"app"` to the forbidden-host-path scan loop and updated `clang-format` directory discovery to check existing directories in `app include src tests` dynamically (ready for Stage `2.2` `app/main.cpp`).
  - **`pnpm` store alignment (`scripts/_in_workspace.sh`, `scripts/{generate,lint,build,test,dev}_ui.sh`):** Added `resolve_pnpm_store_dir()` (preserving explicit `pnpm_config_store_dir` overrides, defaulting to `$WS_ROOT/ws-cache/pnpm` when writable, and falling back to `/tmp/.pnpm-store`) and wired all 5 UI wrappers to `export pnpm_config_store_dir="$(resolve_pnpm_store_dir)"`.
  - **Backlog tracking (`docs/project_plan.md`):** Moved Backlog Items #1 and #2 into a concise `Resolved` subsection and added the 3 additional >1,000-line files (`hardware_worker.cpp`, `analysis_system.cpp`, `acquisition_types.h`) to open Backlog Item #3.
- **Verification:**
  - YAML validation & hygiene (`.github/workflows/ci.yml`, `.github/actions/{checkout-ws-libs,setup-ccache}/action.yml`): **PASS** (`PyYAML`, `0` hardcoded `v0.2.0` or `:latest` refs in `.github/`, `8/8` jobs pinned to `sha-30292ff`, `7/7` `checkout-ws-libs` & distinct `setup-ccache` keys, `2/2` `pnpm` cache jobs, positive + negative `deps.json` pin-extraction dry-run, `setup-ccache` `bash -n`).
  - `bash -n` on all 7 modified `scripts/*.sh` & `resolve_pnpm_store_dir` matrix (explicit override -> `/custom/store`, inside `cpp23-web` -> `/ws/ws-cache/pnpm`, missing/unwritable `WS_ROOT` -> `/tmp/.pnpm-store`): **PASS**.
  - `./scripts/ci.sh fast`: **PASS** (`10s`, `0` warnings; `scripts/lint.sh`, `debug` `89/89`, `minimal` `86/86`, `dev-asan` `89/89`, `dev-tsan` `89/89`, UI wire-codegen clean-diff / Biome / `tsc` / Vite build `4.43 KB / 250 KB` / Vitest `4/4`).
  - `./scripts/lint.sh` & `./scripts/lint_ui.sh`: **PASS** (`0` warnings, `0` host absolute paths).


---

## Spec Sync & Multi-Display Contract Alignment — Pre-Stage `2.1` (`2026-12-19` / `2026-12-23`)

- **Specs synced (`docs/`):** Updated `docs/base_tech_spec.md` and `docs/web_ui_tech_spec.md` verbatim from the shared tech-specs library (all 5 core specs verified byte-identical).
- **Docs aligned:** Updated `docs/project_understanding.md` (§9.2 `D1–D22`, adding `D22` Multi-Display Contract + updated `D19` Viewport Min/Max & Transition Matrix + `docs/ui-blueprints/` reference), `docs/testing_spec.md` (§1–§4.2.1, §7, §9.5), and `docs/project_plan.md` (Global Plan Invariants and UI Stages `3.1`, `3.2`, `5.2`) for `base_tech_spec.md` §9/§13 (default testing workflow: Gate 3.5 + Gate 4A/4B no-redundancy & doc-clarity checks) and `web_ui_tech_spec.md` §10.6/§12 (6-band D22 Multi-Display Contract `1, 2, 3a, 3b, 4, 5`, `320px` WCAG 1.4.10 reflow floor, explicit `/ui-design-blueprint` inputs ahead of `3.1.2`/`3.2.1`/`5.2.1`, `shell/` vs. `@container`, Tier-2 clamping, and inlined exact `W×H` min/max & transition-sweep bounds with `0` residual `§` pointers in Phase 2–5 briefs).


---

## Task `2.1.1` — Portable Linux OS Shims (`src/details/platform/`) & `TransportSystem` Public Types/Header (`2026-12-23`)

- **Scope:** Implemented portable Linux OS shims (`scope_lab_platform` / `scope_lab::platform`) and `TransportSystem` public contracts ahead of Tasks `2.1.2` and `2.1.3`:
  - **OS shims (`src/details/platform/{platform.h,linux/platform_linux.cpp,CMakeLists.txt}`):** Move-only RAII `eventfd`-backed `SignalWakeup` with strictly async-signal-safe `SIGINT`/`SIGTERM` handlers (single-owner slot with `EBUSY` duplicate rejection, lock-free `std::atomic<int>` signal/fd bridge, monotonic `poll` `wait_for`/`wait` with `EINTR` handling, `notify`, `reset`, and `native_fd`), UDS fallback resolver `resolve_default_uds_path()` (`/run/scoped/scoped.sock` -> `$XDG_RUNTIME_DIR/scoped/scoped.sock` -> `<tmp_root>/scoped-<uid>/scoped.sock` with `0700` private dir creation and `UdsPathResolutionEnv` test injection), `parse_octal_mode()`, symlink-refusing `apply_uds_permissions()`/`apply_uds_permissions_0660()`, and `default_node_id()`.
  - **Public transport contracts (`include/system/systems/transport/{transport_types.h,transport_system.h}`, `CMakeLists.txt`):** Registered strictly self-contained `transport_types.h` (stdlib + `<ws/error/error.h>` only) in `SCOPED_USER_TYPE_HEADERS` for verbatim `user_types.h` concatenation, defining all 11 `TransportErrorCode` values, 3-level `ApiErrorSeverity`, HTTP status mapping, `TransportMode`, 18-field `TransportSettings`, endpoint/client/status DTOs, and bus messages (`GetTransportStatus`, `TransportStarted`, `TransportClientConnected`, `TransportClientDisconnected`), alongside Pimpl `TransportSystem final : public ws::systems::ISystem` and `TransportSystemOptions`.
  - **Unit tests (`tests/unit/transport/platform_test.cpp`):** Added 7 Catch2 test cases (`scope_lab_platform_test`) verifying `SignalWakeup` notify/timeout/reset/poll/move/TSan cross-thread wake/real `SIGTERM` delivery & slot ownership, `resolve_default_uds_path` fallback chain inside `mkdtemp`, `parse_octal_mode` + `apply_uds_permissions_0660` on a real bound `AF_UNIX` socket + symlink/missing refusal, `default_node_id()`, and full `transport_types.h`/`transport_system.h`/`<user_types.h>` contract + `config/systems/transport.json` parity.
- **Verification (Gates 1–2):**
  - `./scripts/lint.sh && ./scripts/test.sh clang-tidy`: **PASS** (`0` warnings; `deps.json` + host-path hygiene, `clang-format --dry-run --Werror`, Clang 21 + `clang-tidy --warnings-as-errors=*`, `96/96` tests)
  - `./scripts/build.sh debug && ./scripts/test.sh debug`: **PASS** (`0` warnings, `96/96` tests)
  - `./scripts/build.sh minimal && ./scripts/test.sh minimal`: **PASS** (`0` warnings, `93/93` tests)
  - `./scripts/build.sh dev-asan && ./scripts/test.sh dev-asan`: **PASS** (`0` warnings, `96/96` tests, ASan+UBSan+LSan)
  - `./scripts/build.sh dev-tsan && ./scripts/test.sh dev-tsan`: **PASS** (`0` warnings, `96/96` tests, TSan)
- **Handoff:** `tmp/handoff/2.1.1.md`


---

## Task `2.1.2` — Transport-Agnostic `ApiDispatcher`, `AuthMiddleware`, Binary `SCPF` WS Codec, Golden Wire Fixtures & `ws_encode_bench` (`2026-12-23`)

- **Scope:** Implemented zero-socket `scope_lab_transport_core` (`scope_lab::transport_core`) under `src/details/systems/transport/`, deterministic golden wire fixtures (`tests/fixtures/wire/`), Catch2 unit coverage, and `ws_encode_bench`:
  - **`AuthMiddleware` (`auth_middleware.{h,cpp}`):** Fail-closed `validate_transport_security_config()` (`relay_client` -> `UnsupportedTransportMode`, `lan` requires token + TLS or `behind_tls_proxy`, `local` loopback-only bind, IPv4/IPv6 CIDR & numeric bounds validation), constant-time OpenSSL `CRYPTO_memcmp` Bearer verification, IPv4/IPv6/IPv4-mapped CIDR allowlist, `Host`/`Origin` DNS-rebinding & ephemeral local port checks, UDS `0660` bypass vs TCP enforcement, public boot route bypass (`/api/v1/ui-config`), and thread-safe 32-byte OpenSSL `RAND_bytes` CSPRNG single-use `ws-ticket` table with injectable `ClockNowFn` and hot-reloadable policy.
  - **Binary `SCPF` WS Codec (`binary_ws_codec.{h,cpp}`):** Byte-exact Little-Endian `SCPF` v1 40-byte header + 16B scale table + 4B-aligned analog `int16_t` min/max payload + 2B-aligned digital `(low, high, toggle)` envelope payload, `fnv1a_64`, overflow-safe `compute_binary_frame_size`, direct `PreviewEnvelopeReady` encoder overload, and strict untrusted-input decoder.
  - **Modular `ApiDispatcher` & Wire Layer (`api_error_mapper.{h,cpp}`, `api_wire_json.h`, `api_wire_parse.cpp`, `api_wire_json.cpp`, `api_dispatcher.{h,cpp}`, `api_dispatcher_internal.h`, `api_dispatcher_captures.cpp`):** Mapped all 17 `/api/v1/*` routes onto `ws::Bus` commands (peer-system isolated via `*_types.h` only), strict `additionalProperties: false` request parsing, `RawCaptureStreamInfo` pass-through on `/raw`, fast `is_valid_capture_id` path traversal rejection (`400 InvalidCaptureId`), `max_request_body_bytes` enforcement, `X-Correlation-Id` echo/generation, and structured upstream error preservation (`is_upstream_error()` / `wire_domain()` / `wire_code()`) emitting canonical 3-level `severity` (`"recoverable" | "degraded" | "fatal"`).
  - **Golden Wire Fixtures (`tests/fixtures/wire/{status.json,capabilities.json,error_lock.json,envelope_frame.bin}`):** Generated directly from `scope_lab_transport_core`, schema-validated against `schemas/{api,common}.schema.json` (`jsonschema 4.19.2` `Draft7Validator`, `0` errors), and verified byte-for-byte / JSON-exact in `tests/unit/transport/dispatcher_auth_codec_test.cpp`.
  - **Benchmark (`tests/bench/ws_encode_bench.cpp`, wired in root `CMakeLists.txt`):** DCE-proof 4A + 16D × 1,200-bin (`26,504` B) `SCPF` encode benchmark with round-trip decode check and `<= 10.0 ms` CI fail ceiling.
- **Verification (Gates 1–2 + `bench-release`):**
  - `./scripts/lint.sh && ./scripts/test.sh clang-tidy`: **PASS** (`0` warnings; `deps.json` + host-path hygiene, `clang-format --dry-run --Werror`, Clang 21 + `clang-tidy --warnings-as-errors=*`, `100/100` tests)
  - `./scripts/build.sh debug && ./scripts/test.sh debug`: **PASS** (`0` warnings, `100/100` tests)
  - `./scripts/build.sh minimal && ./scripts/test.sh minimal`: **PASS** (`0` warnings, `97/97` tests)
  - `./scripts/build.sh dev-asan && ./scripts/test.sh dev-asan`: **PASS** (`0` warnings, `100/100` tests, ASan+UBSan+LSan)
  - `./scripts/build.sh dev-tsan && ./scripts/test.sh dev-tsan`: **PASS** (`0` warnings, `100/100` tests, TSan)
  - `./scripts/bench.sh` (`bench-release`): **PASS** (`ws_encode_bench` `min 2.120 us`, `median 2.160 us`, `p95 2.180 us` [`0.002 ms`] vs `<= 5.0 ms` target / `<= 10.0 ms` CI ceiling; `acquisition_bench` `0` hot-path allocs)
- **Handoff:** `tmp/handoff/2.1.2.md`

---

## Task `2.1.3` — `BeastServer` HTTP/HTTPS/WS, `0660` `UdsServer`, `TransportSystem` (`ws-sys-transport`), Security/Fuzz Suite & Stage `2.1` Gate-4 Checklist (`2026-12-24`)

- **Scope:** Completed Stage `2.1` by implementing live Boost.Beast TCP/TLS/WebSocket and `0660` UDS listeners, full `TransportSystem` `ws::Bus` wiring, mandatory live security + fuzz coverage, and the Stage `2.1` real-wire Gate-4 checklist:
  - **Modular `ws-sys-transport` (`src/details/systems/transport/{http_stream_helpers.h,static_asset_handler.{h,cpp},transport_config_schema.{h,cpp},ws_event_bridge.{h,cpp},ws_session.{h,cpp},beast_server.{h,cpp},uds_server.{h,cpp}}`, `src/systems/transport/{transport_system.cpp,CMakeLists.txt}`, `CMakeLists.txt`, `CMakePresets.json`):**
    - `BeastServer` + `WsSession`: plain TCP and native OpenSSL TLS 1.2+ HTTP/HTTPS/WS (`/api/v1/*` -> `ApiDispatcher`, chunked `64 KiB` `/raw` streaming without RAM buffering, `max_request_body_bytes` parser limit -> `400 BadRequest`, public-boot static `ui_dist_dir` serving + SPA fallback with canonical path-traversal confinement, `/ws/stream` upgrade gated by `AuthMiddleware::authorize_ws_upgrade` forbidding `?token=`, strict 1-slot drop-oldest binary `SCPF` preview mailbox, bounded 128-entry JSON text event queue, single strand-serialized write/ping pump, RFC 6455 Ping/Pong heartbeats, and exactly-once disconnect notification).
    - `UdsServer`: `AF_UNIX` Boost.Beast HTTP/1.1 listener using `ws::details::platform` path fallback, `::lstat` + probe-connect stale-socket cleanup (refusing non-sockets and active listeners), `0660` permissions applied before `listen()`, sharing `ApiDispatcher` (`RequestChannel::Uds`), and unlink on `stop()`.
    - `TransportSystem`: 18-field `ws::ConfigSchema`, fail-closed security validation (`lan` token + TLS/`behind_tls_proxy`, `relay_client` -> `UnsupportedTransportMode`), safe POSIX `fork`/`execv` `portmap.sh` claim/release, `ws::Bus` event bridge for all 15 `schemas/ws_events.schema.json` topics + `PreviewEnvelopeReady` single-encode fan-out, atomic `ConfigChanged` hot-reload, `NotifyWsClientDisconnected` dispatch for `LeaseLock` grace expiry, and deterministic reverse-order drain on `stop()`. Added `-DBOOST_ASIO_DISABLE_FENCED_BLOCK` to `dev-tsan` in `CMakePresets.json` for GCC 15 + Boost.Asio TSan compatibility.
  - **Mandatory Security & Fuzz Suite (`tests/security/{ephemeral_tls_cert.h,transport_security_fuzz_test.cpp}`):** Reusable OpenSSL EVP/X509 P-256 ephemeral self-signed cert helper + 8 Catch2 test cases (`LABELS "security"`) verifying live `lan` fail-closed startup, HTTPS + Bearer + SPA traversal, single-use WSS `ws-ticket` replay/expiry/`?token=` rejection, `Host`/`Origin`/`allowed_cidrs` `403` guardrails, `0660` UDS parity + byte-exact chunked `/raw` streaming + lock force-release, WS 1-slot drop-oldest preview mailbox (`frames_dropped > 0`) + heartbeat timeout -> `NotifyWsClientDisconnected` -> `LeaseLock` grace revert, `capture_id` traversal + body-limit enforcement, deterministic malformed HTTP/WS/binary-`SCPF` fuzz corpus, isolated `PORTMAP_HOME` claim/collision/release, and WS event bridge + `ConfigChanged` hot-reload + UDS non-socket refusal.
  - **Real-Wire Gate-4 Checklist (`tests/stage_2_1_user_test.md`):** Self-contained cold-consumer public-header-only live-transport harness + real-wire `curl`, `0660` UDS, Node 24 WebSocket (`hello` + binary `SCPF` + events), `lan` HTTPS/WSS single-use `ws-ticket` replay, `403` Origin/CIDR, and fail-closed checks (zero Gate-3 redundancy; dry-run green and cleaned up).
- **Verification (Full Stage `2.1` Gates 1–3 via `./scripts/ci.sh deep`, `51s`, `0` warnings):**
  - Host isolated `PORTMAP_HOME` claim/collision/release: **PASS** (collision refused exit `1`, host registry untouched)
  - `./scripts/lint.sh` + `./scripts/test.sh clang-tidy`: **PASS** (`0` warnings; `deps.json`, host-path hygiene, `clang-format --dry-run --Werror`, Clang 21 + `clang-tidy --warnings-as-errors=*`, `108/108` tests)
  - `debug`: **PASS** (`0` warnings, `108/108` tests; `5/5` integration, `8/8` security)
  - `minimal` (`0` plugins): **PASS** (`0` warnings, `105/105` tests)
  - `dev-asan` (ASan+UBSan+LSan): **PASS** (`0` warnings, `108/108` tests, `0` leaks / `0` UB)
  - `dev-tsan` (TSan): **PASS** (`0` warnings, `108/108` tests, `0` data races)
  - `bench-release` (`./scripts/bench.sh`): **PASS** (`acquisition_bench`: `10,600.4 MS/s` analog, `9,305.6 MS/s` digital, `4,074.0 MS/s` RLE, `0` allocs; `ws_encode_bench`: `min 2.560 us`, `median 2.620 us`, `p95 2.659 us` [`0.003 ms`] vs `<= 10.0 ms` CI ceiling)
  - UI wire codegen / Biome + `tsc` / Vite build (`4.43 KB / 250 KB`) / Vitest (`4/4`): **PASS**
- **Handoff:** `tmp/handoff/2.1.3.md`


---

## Stage `2.1` Gate 3.5 Fixes — All 13 Verified `ACCEPT` Findings (`2026-12-24`)

- **Scope:** Resolved all 13 verified `ACCEPT` findings (`BLOCKER=2, MAJOR=5, MINOR=6`) from `tmp/handoff/gate3_5_stage_2_1_triage.md` across `ws-sys-transport`, `scope_lab_transport_core`, wire schemas, unit/security suites, and the Stage `2.1` Gate-4 checklist:
  1. **Non-blocking `io_context` + bounded `DispatchWorkerPool` + async HTTP/raw writes (`dispatch_worker_pool.{h,cpp}`, `http_stream_helpers.h`, `beast_server.cpp`, `uds_server.cpp`, `src/systems/transport/CMakeLists.txt`):** Offloaded blocking `ApiDispatcher::dispatch()`, static UI file reads, and `64 KiB` `/raw` stream chunk reads onto bounded `DispatchWorkerPool` (`12` workers / `128` queue on TCP/TLS; `8` workers / `64` queue on UDS, returning `503 QueueFull` `ApiError` when saturated). Replaced all synchronous `http::write()` / `http::write_header()` calls with `http::async_write()` / `http::async_write_header()` / `asio::async_write()` with per-write `30 s` deadlines (`expires_after()` on TCP/TLS; paired `asio::steady_timer` on UDS) and RAII `RawCaptureStreamInfo` cleanup on EOF, error, timeout, or `force_close()`.
  2. **Race-free WS upgrade & atomic `stop()` session handoff (`beast_server.cpp`, `uds_server.cpp`):** Stored immutable `const asio::any_io_executor strand_` on `HttpConnection`/`UdsConnection`, guarded `stream_` in `force_close()` via strand-only `stream_transferred_`, and unified `stopping_sessions` + `http_conns` + `ws_sessions` under `sessions_mutex` (`transition_http_to_ws()` returns `false` if stopping, triggering `session->close("shutdown")` instead of `session->start()`).
  3. **Binary `SCPF` analog channel cap (`binary_ws_codec.cpp`):** Rejected `PreviewEnvelopeReady` with `env.analog.size() > 4` before indexing fixed stack arrays.
  4. **IPv4-against-IPv6 CIDR hardening (`auth_middleware.cpp`):** Required `cidr.prefix_len >= 96U && is_ipv4_mapped_v6(cidr.network)` before matching plain IPv4 peers against IPv6 CIDRs (`::/64`, `::/80`, `::/0` no longer match IPv4, while `::ffff:192.168.1.0/120` still matches).
  5. **Fail-closed `remote_endpoint()` error handling (`beast_server.cpp`):** Closed accepted sockets immediately on `remote_endpoint()` failure instead of synthesizing `"127.0.0.1"`.
  6. **`POST /api/v1/lock/force-release` auth enforcement (`auth_middleware.{h,cpp}`, `api_dispatcher.cpp`, `tests/stage_2_1_user_test.md`):** Added `AuthRequestMeta::require_uds_or_bearer` for `RouteKind::LockForceRelease` so unauthenticated HTTP returns `401 Unauthorized` even in `local` mode while UDS (`0660`) and Bearer-authenticated HTTP succeed (`200 OK`).
  7. **Valid `HTTP/1.1 499 Client Closed Request` status serialization (`http_stream_helpers.h`):** Replaced `http::int_to_status()` with `res.result(static_cast<unsigned>(status))` + explicit `"Client Closed Request"` reason phrase for `499` (`HardwareErrorCode::CaptureAborted`).
  8. **Single WS heartbeat owner (`ws_session.cpp`):** Replaced Beast `timeout::suggested(server)` (300 s idle timeout + duplicate keep-alive pings) with explicit `{handshake_timeout = 30s, idle_timeout = none(), keep_alive_pings = false}` so `heartbeat_timer_` owns heartbeats up to `600 s`.
  9. **Strict WS ping `client_ts_ms` requirement (`ws_event_bridge.cpp`):** Rejected `{"type":"ping"}` missing `client_ts_ms` with `BadRequest`.
  10. **`LockRequest.holder_id` schema parity (`schemas/api.schema.json`, regenerated `ui/src/types/generated/api.ts`):** Updated `LockRequest.required` to `["action", "holder_id"]` and regenerated TS wire types via `./scripts/generate_ui.sh`.
  11. **Single `"config.changed"` WS frame on `config/ui.json` hot-reload (`transport_system.cpp`):** Bridged `cfg::UiConfigUpdated` only when `ev.diffs.empty()` (degraded-only reloads) so normal field edits emit exactly one `"config.changed"` via `cfg::ConfigChanged`.
  12. **`portmap` owner diagnostics & exit-3 warning (`transport_config_schema.{h,cpp}`, `transport_system.cpp`):** Captured bounded combined `stdout`/`stderr` over an `O_CLOEXEC` pipe in `run_portmap_execv()`, appended trimmed owner diagnostics to `PortmapCollision` errors, and emitted a clear `std::cerr` warning on exit `3` (`kPortmapExitNotInstalled`).
  13. **Regression coverage (`dispatcher_auth_codec_test.cpp`, `transport_security_fuzz_test.cpp`):** Added automated unit and live-wire/TSan/ASan tests for `504 RequestTimeout`, 5-channel `PreviewEnvelopeReady` rejection, non-mapped IPv6 CIDR rejection, `lock/force-release` auth matrix, live `HTTP/1.1 499 Client Closed Request`, single `ui.json` `"config.changed"`, missing ping `client_ts_ms`, `portmap` owner diagnostics, >4 concurrent slow captures non-starvation, stalled TCP/UDS `/raw` `stop() < 2 s` + RAII stream cleanup, and concurrent WS-upgrade + `stop()` TSan stress.
- **Verification (Full Stage `2.1` Gates 1–3 via `./scripts/ci.sh deep`, `0` warnings):**
  - Host isolated `PORTMAP_HOME` claim/collision/release: **PASS** (collision refused exit `1`; host registry untouched)
  - `./scripts/lint.sh` + `./scripts/test.sh clang-tidy`: **PASS** (`0` warnings; `deps.json`, host-path hygiene, `clang-format --dry-run --Werror`, Clang 21 + `clang-tidy --warnings-as-errors=*`, `112/112` tests)
  - `debug`: **PASS** (`0` warnings, `112/112` tests; `5/5` integration, `11/11` security)
  - `minimal` (`0` plugins): **PASS** (`0` warnings, `109/109` tests)
  - `dev-asan` (ASan+UBSan+LSan): **PASS** (`0` warnings, `112/112` tests, `0` leaks / `0` UB)
  - `dev-tsan` (TSan): **PASS** (`0` warnings, `112/112` tests, `0` data races)
  - `bench-release` (`./scripts/bench.sh`): **PASS** (`acquisition_bench`: `10,391.7 MS/s` analog, `10,555.5 MS/s` analog raw, `9,118.1 MS/s` digital envelope, `4,353.6 MS/s` RLE, `0` allocs; `ws_encode_bench`: `min 2.160 us`, `median 2.200 us`, `p95 2.230 us` [`0.002 ms`] vs `<= 10.0 ms` CI ceiling)
  - UI wire codegen determinism / Biome + `tsc` / Vite build (`4.43 KB / 250 KB`) / Vitest (`4/4`): **PASS**
  - Cold-consumer dry-run (`tests/stage_2_1_user_test.md` all 7 blocks, incl. unauth HTTP `401` + UDS `200` on `/api/v1/lock/force-release`): **PASS** (`tmp/sandbox/stage_2_1/` removed)

---

## Stage `2.1` Gate 3.5 Re-Check Closure (`2026-12-25`)

- **Triage (`tmp/handoff/gate3_5_stage_2_1_recheck_triage.md`):** `ACCEPT=1 [MAJOR] | DEFER=0 | REJECT=1 | SPEC_GAP=0` (`REJECT=1` verified false positive against Boost 1.90.0 `basic_stream.hpp` timer semantics — `expires_after()` does not arm an active `async_wait()` while idle between offloaded dispatches).
- **Fix (`src/details/systems/transport/auth_middleware.cpp`, `tests/unit/transport/dispatcher_auth_codec_test.cpp`):** Tightened `ip_matches_cidr()` from `if (ip.is_ipv6)` to `if (ip.is_ipv6 && !ip.has_mapped_v4)` so dual-stack IPv4-mapped IPv6 peers (`::ffff:a.b.c.d`) enforce `cidr.prefix_len >= 96U && is_ipv4_mapped_v6(cidr.network)` alongside plain IPv4 peers; extended regression tests to assert `::ffff:127.0.0.1` and `::ffff:192.168.1.10` are rejected by `{"::/64", "::/80", "::/0"}` while `::ffff:192.168.1.10` matches `::ffff:192.168.1.0/120` and `::ffff:127.0.0.1` is rejected.
- **Verification:** `./scripts/ci.sh fast` + `./scripts/test.sh clang-tidy` **PASS** (`0` warnings; `debug` `112/112`, `minimal` `109/109`, `dev-asan` `112/112`, `dev-tsan` `112/112`, `clang-tidy` `112/112`, UI codegen/Biome/`tsc`/build `4.43 KB / 250 KB` / Vitest `4/4`).


---

## Stage `2.1` Pre-Gate-4B Audit Fixes (`2026-12-25`)

- **Scope:** Fixed the 6 findings a full-repository audit marked as required before Gate 4B sign-off. The remaining findings are Backlog items 5–23 in `docs/project_plan.md`.
  1. **Remote crash on invalid UTF-8 (BLOCKER):** One unauthenticated request with a `0xFF` byte in `Origin` or the target aborted the process, because `nlohmann::json::dump()` threw on an `io_context` thread. All transport output now uses `dump_json_utf8_safe()` (`src/details/common/json_helpers.h`), and `run_io_context_guarded()` keeps handler exceptions from terminating the process.
  2. **Shutdown blocked by captures:** `TransportSystem::stop()` waited out in-flight captures (19 s measured). `ApiDispatcher::begin_shutdown()` now withdraws queued captures and aborts the running one.
  3. **Timed-out requests still ran:** Captures not started within 5 s are withdrawn via the new `CancelQueuedCapture` bus request and return `503 QueueFull`. `ApplyHardwareConfig::not_after` stops an expired `PUT /config` from being applied. The capture wait follows the configured default timeout instead of a constant.
  4. **Accept-loop spin on fd exhaustion:** `BeastServer` and `UdsServer` pause 100 ms before accepting again (138% CPU before, 1.7% after).
  5. **Lease timestamps:** `acquired_at_ns` and `expires_at_ns` are Unix time instead of monotonic time.
  6. **Stale docs:** `AGENTS.md`, `README.md`, `docs/{dev,user,agent}/README.md`, `docs/services.md`, and `docs/api_projection.md` describe the implemented transport; the Gate-4 checklist uses `5444DMSO` and covers fixes 1 and 5 on the wire.
- **Regression tests:** `tests/security/transport_resilience_test.cpp` (4 cases) and a `LeaseLock` case. All 4 resilience cases were confirmed to fail against the previous code.
- **Verification (Gates 1–3):** `debug` `117/117`, `minimal` `114/114`, `dev-asan` `117/117`, `dev-tsan` `117/117`, `lint.sh` + `clang-tidy` `117/117`, UI lint/build/Vitest, `bench.sh`, and the isolated `PORTMAP_HOME` claim/collision/release check all **PASS**. The new resilience tests also passed 5 repeats under ASan and TSan.
- **Gate 4A rerun:** **PASS**, `7/7` checklist sections, `0` blockers (`tmp/handoff/gate4_stage_2_1.md`; the earlier report is kept as `gate4_stage_2_1_run1.md`). All 99 measured shutdowns exited `0`, the slowest in 765 ms. Its non-blocking findings are in Backlog items 9, 22, and 23. Shutdown during a real trigger wait is covered only by the `Resilience 2` test, because `MockDriver` never waits for a trigger in the harness.
- **Gate 4B (Lead Sign-Off):** **Signed off** (`2026-12-25`); the lead reported every check passing. Stage `2.1` is closed. Next: settle Backlog items 5–12, then Task `2.2.1`.

---

## Test Fix — Thread-Unsafe Catch2 Assertions (`2026-12-25`)

- **Cause:** CI run `51731726640` (`a64baf2`) aborted in the `dev-asan` job at the concurrent `AnalysisSystem` test. Catch2 assertions are not thread-safe, and the test used `REQUIRE` inside worker threads. This was a test defect, not a product defect.
- **Fix:** A scan of all tests found 6 such assertions in 3 files (`analysis_system_test.cpp`, `tier1_plugins_test.cpp`, `capture_store_test.cpp`). Threads now record failures and the main thread asserts after joining, as in `92d0945`.
- **Verification (Gates 1–2):** `debug` `117/117`, `minimal` `114/114`, `dev-asan` `117/117`, `dev-tsan` `117/117`, `lint.sh` + `clang-tidy` `117/117` all **PASS**. The 3 affected tests also passed 30 repeats each under ASan and TSan.

---

## Backlog Items 5–12 (`2026-12-25`)

The lead approved a six-step plan for Backlog items 5–12, with two decisions: per-capture settings apply to that capture only, and saved captures are limited to 10 GB by default (oldest deleted first, `0` = unlimited).

### Steps 1–2 — Test Script, Mock Clock, Capture Limits & Cancellation (Items 9, 11, 12, 22)

- **`scripts/test.sh`** always runs the incremental build before CTest, so tests cannot run stale binaries.
- **`MockDriver`** dates captures with the system clock. A fixed base is now opt-in.
- **Capture limit:** at most 4 captures run or wait across TCP and UDS, fewer than either server's workers, so other routes always have a free worker. The excess gets `503 QueueFull` at once, and the 5 s start limit counts from request arrival.
- **`POST /api/v1/capture/cancel`** stops a queued or running capture by `request_id`. Aborts are targeted, so cancelling one capture cannot stop the next one. A capture submitted with a `holder_id` can be cancelled only by that holder. `CaptureAborted` no longer marks the hardware as degraded.
- **Shutdown:** a connection whose request is still being handled gets its response (`499 CaptureAborted` for captures) before it closes, with a 1 s write limit.
- **Tests:** `Resilience 2` now checks the TCP and UDS replies; new `Resilience 5` covers the limit, late requests, ownership, and cancelling queued and running captures.

### Step 3 — Capture-Only Settings & One Config Parser (Items 7, 13, 19)

- **Capture-only settings:** `num_samples` and `config` on a capture no longer change the active config or its revision. This also covers full `config` overrides, which had the same defect as `num_samples`. The worker puts the active config back before the next capture or preview that does not bring its own.
- **One parser:** `src/details/common/hardware_config_json.h` replaces the separate parsers in transport and acquisition and the enum parsers in `device_profile.cpp`. Unknown nested fields and out-of-range `range_mv` values in `config_override_json` are now rejected everywhere.
- **Bug fixed on the way:** a capture `config` without `trigger.digital_pin` silently inherited the active config's pin.
- **Fewer round trips:** `CapturedBlockMetadata` carries `config_revision`, so acquisition no longer queries hardware status for it on every preview frame.

### Step 4 — Opt-In Digital Transitions (Item 5)

- `GET /captures/{id}/envelope` returns `digital_rle` only with `?transitions=true` and adds `digital_rle_truncated`. By default the list is neither sent nor computed.
- Live preview used to compute the list for every frame and discard it; it no longer does.

### Step 5 — One Preview Stream, Owned by Its Subscribers (Items 6, 8)

- **Owner:** `TransportSystem` starts the preview stream when the first WS client subscribes and stops it when the last one unsubscribes or disconnects. Preview is now off after connecting, so event-only clients never start the oscilloscope.
- **Schema:** `preview_bins` and `channels` were accepted but ignored; they are removed until the UI needs them.
- **Removed:** the hardware worker's own preview loop, `StartPreview`, `StopPreview`, and `PreviewFrameReady` (about 300 lines plus their tests).
- **Config:** `preview_target_fps` moved from `hardware.json` to `acquisition.json` and now controls the real stream, including hot reload.
- **State:** `HardwareState` stays `previewing` between frames and returns to `idle` 1.5 s after the last one. Otherwise a running stream would publish about 60 state changes per second.

### Step 6 — Capture Retention & Lazy Slab Memory (Item 10)

- **Retention:** `capture_storage_limit_mb` (default 10 GiB, `0` = unlimited, hot reload) limits persisted captures. The background worker deletes the oldest first after each write, at startup, and when the limit changes. The newest capture always stays, open downloads and views keep working, and files the store does not recognize are never touched.
- **Idle memory:** `SlabPool` no longer zero-fills every slab at startup. Pages are zero by definition and take up RAM only once a capture writes to them.

### Review & Verification

- **Review:** Neon reviewed the whole series and found no data loss, deadlock, or auth bypass. Six of its seven findings are fixed: a deleted capture could reappear in the list during a concurrent lookup; a client that subscribed while the server was starting got no preview; three tests relied on fixed sleeps; plus three smaller points. Declined: `flush_persistence()` waits for writes, not for clean-up, as documented.
- **Measured on the live harness** (4 MS, 4 analog + 16 digital channels; earlier figures from the pre-Gate-4B audit): idle memory 467 MB → 13 MB; `GET /status` during 24 concurrent captures 5.8 s → 2 ms; default envelope response 839 KB → 137 KB.

---

## Task `2.2.1` — App Layer & `scoped` Daemon (`2026-12-26`)

- **`include/user/user_api.h`:** `ws::App` (`start`, `wait_for_shutdown`, `request_shutdown`, `stop`, `status`, `endpoint`, `ready_line`), `AppConfig`, `AppStatus`, `AppErrorCode`, and command-line parsing.
- **`src/app/`:** `app_api.cpp` starts the five systems in order, stops them in reverse order, and undoes a partial start. `app_options.cpp` handles flags, the config search path, and `SCOPED_DATA_DIR`. Flags win over every config file.
- **`app/main.cpp`** includes only `<user_api.h>`. It links only `scope_lab::app_api`, which exposes the three allowed include roots; `app_api_test.cpp` fails to compile if an internal header becomes reachable.
- **Exit codes:** `0` clean shutdown, `1` a system failed, `2` bad arguments or configuration.
- **Signals:** handlers are installed before startup, so an early `SIGTERM` still shuts down cleanly. They are removed when shutdown begins, so a second signal ends a stuck process.
- **Status:** `GET /api/v1/status` now reports the real health of all five systems. `App` reads it through `ISystem::health()`, because no health events exist on the bus.
- **Fixed on the way:** relative `ui_dist_dir` and TLS paths were resolved from the working directory. They now resolve from the project root of the config file, like `data_dir`. One shared helper replaces three copies.
- **Also fixed:** starting `scoped` twice made the second process take over and then delete the first one's `portmap` claim. The port is now checked before the registry is touched.
- **Schemas:** `AppErrorCode` gained `InvalidArgument`, `SystemStartFailed`, and `SystemStopFailed`. The wire shapes needed no change: 33 live responses covering every JSON route and the 12 WebSocket event types seen match `schemas/`.
- **Review:** Neon found 9 issues, all fixed. The main ones: `stop()` did not wake a thread in `wait_for_shutdown()`; the three new error codes were missing from the schemas; and `/api/v1/status` could briefly report `degraded` during startup.

---

## Task `2.2.2` — `scope-cli` & Daemon End-to-End Tests (`2026-12-26`)

- **`cli/`:** `cli_profile` picks the daemon and the token, `cli_client` speaks HTTP over a Unix socket, TCP, or TLS, `cli_commands` maps commands to API calls. The client uses only the wire API and shares no code with the systems.
- **Exit codes:** `0` success, `1` request failed, `2` bad arguments or connection settings, `3` daemon unreachable or connection lost. Errors have the same fields as API errors.
- **Added beyond the plan:** `cancel` and `captures`, because the API has them and agents need them; `--set` on `capture`, because `config` must otherwise be complete; `--ca-cert`.
- **Lost connections:** `capture` always sends a `request_id` and prints it when the reply is lost. Repeating the command with it returns the same capture.
- **Concurrency:** `config --set` reads the configuration, changes it, and sends the revision it read, so it never overwrites someone else's change.
- **Tokens:** a profile's token is used only with that profile's address, and no token is sent over plain HTTP to another machine.
- **Tests:** `daemon_cli_e2e_test.cpp` runs the real binaries over a Unix socket, loopback HTTP, a relay that stands in for `ssh -R`, and LAN HTTPS. Every reply type is checked against `schemas/`; the checker fails on schema keywords it does not know.
- **Documented:** the layout of the raw `.bin` file, which clients receive but no document described.

## Task `2.2.3` — Packaging, Guides & Skills (`2026-12-26`)

- **Package:** `scripts/package_release.sh` builds the new `release` preset (static C++ runtime) into a 3.7 MB archive that needs glibc 2.38 and OpenSSL 3. `scripts/install.sh` supports `--user`, `--system`, and `--cli-only`. Upgrades keep `user.config.json` and captures; `install_test.sh` checks this.
- **Service:** one systemd unit; the installer adapts it for user services.
- **Port registry:** `scoped` no longer warns about `portmap` when its wrapper script is absent, as in every installed package.
- **Browser UI:** not in the package until `v0.2.0`, because it is still a placeholder.
- **Guides and skills:** installation, overview, remote access, command line, agent workflow, `scope-ops`, `scope-plugin-author`.
- **Rehearsed** with the installed package: a real SSH tunnel broken during a capture and recovered with `--request-id`, LAN mode, and each refusal in the troubleshooting table.
- **Review (2.2.2 and 2.2.3):** Neon found 14 issues, all fixed. The main ones: `export` relied on the daemon alone to reject IDs that are paths; `--profile` could fall back to a `SCOPED_TOKEN` meant for another daemon; a failed export could leave files behind; the user service kept sandbox settings that need privileges; the installer depended on the caller's `umask`; and the test for a certificate with the wrong name never reached TLS.

### Stage `2.2` Gate 3.5 — External Review (`2026-12-26`)

- **Result:** AI Studio reported 15 findings on `f5e6ae9..ae1b313`, none a blocker. Triage by Neon: 5 accepted, 7 minor ones fixed at once, 1 deferred (backlog item 24), 2 rejected.
- **Bug fixed:** captures stayed visible while their files were being deleted: in the list, in lookups, and for `.json` downloads. The new test counted 1,990 such entries before the fix and none after.
- **Contract:** `holder_id` now has one limit, 1024 characters, in every request and in `schemas/`. Before, a client could take the manual lock with a longer ID and then not capture with it. The unused `map_config_error()` is removed, so the error catalog no longer lists HTTP codes for configuration errors.
- **Tests:** `SystemStopFailed`, `IoError`, and `MissingRequired` were never tested.
- **Guides:** LAN certificates for the system service, the real socket paths for SSH, removal of a `--system` installation, and which errors mean that a capture may have run.
- **Rejected:** the shutdown loop in `AcquisitionSystem` cannot run forever, because every call inside it has a time limit; and user installs keep captures below `~/.local/share/scope-lab` on purpose, as documented.

### Stage `2.2` Gate 4A — User Test (`2026-12-26`)

- **Result:** PASS, 21 of 21 checks in sections 0–4, 6, and 7, no blockers. Section 5 passed too: an agent that had only the installed `scope-ops` skill measured the signal correctly at the first attempt and reported that it was simulated.
- **Fixed afterwards:** 10 findings of the tester and 5 suggestions of the skill-only agent, nearly all in guides and the skill. In the product: error messages name settings the way users type them, the installer names both programs, and the service gives up after five failed starts within a minute.
- **Not tested:** the systemd services, `--system` installation, and `behind_tls_proxy`.

### Stage `2.2` Gate 4B — Lead Test (`2026-12-26`)

- **Tested by the lead:** installation from the package, status and capture, and the user service including a restart. Guides and the protected `hardware` and `acquisition` changes were reviewed, with two notes, both fixed.
- **Capture revision:** a configuration change that finished just after a capture could put the newer `config_revision` on it. The hardware worker now stamps captures itself, because it alone runs captures and changes in order. It also checks `expected_config_revision` again when the capture starts, so a change that was applied while the capture waited is no longer missed.
- **Preview state:** an aborted or failed preview no longer keeps the state at `previewing` for 1.5 s. A preview that only waits for its trigger still does.
- **Guides:** examples no longer contain `<capture_id>`, which a shell reads as a redirection.
- **Closed:** Phase 2 is merged to `main` with PR #3 and tagged `phase/2`. The lead decided against releases while the project is being built; `README.md`, the installation guide, and `docs/git_workflow.md` §5 say so.
- **Update tested** on the lead's installation: captures and settings unchanged, service running again. The guide now also covers the service file.

---

## Phase 3 Preparation — UI Blueprint (`2026-12-26`)

- **Design:** the lead's workspace design was reviewed against the API and approved with changes: capture controls, complete hardware settings, a Measure tab instead of Decode, and touch sizes. Written down in `docs/ui-blueprints/scope-workspace/`.
- **One screen:** the live view and saved captures share one workspace, so one blueprint replaces the three that were planned.
- **Smoothness** is a requirement with an automated test, because the HTML preview felt jerky.
- **Open:** three API gaps, listed in section 7 of the blueprint.

---

## Stage 3.1 — Browser UI: Client, State, App Shell, Live View (`2026-12-26`)

- **Order changed with the lead's approval:** the live view moved from Stage 3.2 to 3.1, so that the real workspace could be judged early. `uPlot` is not used: our own drawing takes 1–5 ms per picture at any pixel density, `uPlot` took 45–65 ms at double density without a graphics card. It stays in `ui/package.json` until the lead has seen the traces.
- **API (`3.1.0`):** captures and analyses carry an optional `source` (`ui` or `agent`); captures say whether they are `temporary`; `analysis.completed` names window and channels; `scoped` answers `ping`; `GET /api/v1/ui-config` lists unknown keys. The `hardware` and `acquisition` paths changed for `source`, `temporary`, and `mock_motion` (simulator movement, off by default).
- **Smoothness:** two bugs were found by measuring the real page. Network packets were bundled (`TCP_NODELAY` was missing), so only 28 of 60 pictures per second were drawn; and new pictures and size changes delayed each other while the inspector was resized (31–46 per second). Now 58–60 in the live view and 50–58 while resizing. `frame_time.spec.ts` runs against a real `scoped` and fails for both bugs.
- **Also:** static files are cached correctly and missing ones return `404`; ineffective settings are gone (backlog 16 and 23); the release package contains the UI and the licenses of its libraries.
- **Review:** Neon found no blocker. UI: 14 entries, 13 fixed, one rejected, although checking it uncovered a leak while dragging. C++: 5 minor points, 4 fixed, 1 in the backlog (26).
- **Gates 1–3:** 161 C++ tests in debug, ASan, TSan, and Clang builds; minimal build, lint, and benchmarks; 170 UI tests; 40 browser tests in Chromium and Firefox; package and installation test.
- **Not checked yet:** real phones and touch screens, a screen reader, Safari, and the browser tests on GitHub.
- **Lead decisions after the first look (`2026-12-26`):** ranges are shown at the probe tip (`A 10x ±20 V`), and `trigger.threshold_v` is the voltage at the probe tip. The API values did not change.

### Stage `3.1` Gate 3.5 — Audit by Opus 5.6 (`2026-12-27`)

- **Requested once by the lead**, in addition to the AI Studio review. Result: no blocker, 5 major and 6 minor findings and 1 question, nearly all reproduced on the running app. 11 are fixed, and 1 is planned for Stage 3.2 (backlog 27: no limit on idle connections, older than this stage).
- **Forwarded ports:** a page opened through another local port was blank in Chromium. `scoped` now accepts a page's own address as `Origin`, after the `Host` check. Foreign websites stay refused.
- **Captures that cannot be saved** are reported (`capture.failed` with `capture_id`) and marked in the UI; before, they silently disappeared.
- **UI:** a slow capture list no longer keeps the page offline, a dead connection is noticed right after waking up, "Hide inspector" works in portrait and phone layouts, and keyboard focus survives new list entries. `layout.spec.ts` now checks every display class.
- **Protected paths:** `acquisition` reports failed writes; `hardware` announces a renewed manual lease at most once per second.

### Stage `3.1` — Smoother Traces (`2026-12-27`)

- **Found by the lead:** sine waves looked jerky, because traces were drawn on whole pixels. They are now drawn with partly covered pixels and move by fractions of a pixel. Drawing takes about 2 ms longer per picture; the slowest case is zooming in Firefox at double density with about 10 of 16.6 ms.

### Stage `3.1` Gate 3.5 — AI Studio Review (`2026-12-27`)

- **Result:** 5 findings, checked against the current version by a separate read-only agent (Neon): 2 accepted, 3 belong to Stage 3.2 or were already partly fixed, none rejected.
- **Fixed:** the UI now accepts the same limits as the schema for `activity_log_limit` (100–10000) and `stream_max_fps` (1–120), and otherwise reports a bad `ui.json` value. A token that was refused, or could not be checked, is no longer kept in memory.
- **Also done now, because it was cheap:** `token.spec.ts` signs in to a real protected `scoped`; `layout.spec.ts` checks the 44 px controls on phone sizes; on shared CI machines the picture rate is measured against the display's own rate.
- **Left for Stage 3.2 (Task `3.2.2`):** browser tests for `lan` with TLS, and the transition matrix on `/captures/:id` with cursors and zoom.
- **Simulator (`hardware`, protected path):** with `mock_motion`, digital rows were stretched by up to 2 % and seemed to zoom in and out. The lead noticed it. They now stand still, like a triggered clock.

### Stage `3.1` Gate 4A — Test as a New User (`2026-12-27`)

- **Result:** passed in Chromium and Firefox with the release package; no blocker, no major finding, 6 minor findings and 4 suggestions. All 10 are fixed (`3.1.10`). A review by Neon found 4 more minor points in the fixes, also fixed.
- **Changed for users:** one banner per settings file, gone when the file is fine again; a double click on Single or Cancel counts once; Back after Single continues the live view; a stopped picture keeps its channels through a reconnect; pictures of Stop never appear in Captures; "Could not save" names the capture; the drawer starts below the top bar; a fade shows that the plot can be scrolled.
- **API:** captures carry `save_failed: true` when they should have been saved but were not. `config.changed` (`target: "ui"`) is also sent when a refused `ui.json` is accepted again unchanged. Protected path: `acquisition` sets `save_failed` in `capture_store.cpp`.
- **Known limits:** `GET /api/v1/ui-config` does not say that the file is refused, so a page opened then shows nothing. No event says that `user.config.json` is accepted again, so its banner stays until it is closed or the page reconnects. With `persist_captures: false`, a user's own Singles are not listed in Captures.
- **Not checked:** real touch screens, a real display, screen readers, and waiting for a trigger with Cancel, because the simulator always triggers.

---

## Task `3.2.4` — Server Connections, Backlog 14, 17 and 27 (`2026-12-27`)

- **One connection class:** TCP, TLS and the Unix socket share `http_connection.h` and `http_listener.h`; the two servers keep only what differs (TLS handshake, WebSocket upgrade, static files).
- **Idle connections cannot block `scoped`:** at most 512 TCP connections, 64 per remote address, 128 on the Unix socket; 64 of the 512 are kept for loopback, so SSH tunnels still get in. The first request header must arrive within 10 s.
- **Changed for users:** an address that is not in `allowed_cidrs` is disconnected at once instead of getting `403 ForbiddenCidr`. The log names the address and the reason. Taking a network off the list also closes its open WebSockets.
- **Refused uploads** get the documented `400` instead of a broken connection, up to 16 MiB or 2 s beyond the limit.
- **Checks:** 192 tests each in `debug`, `dev-asan` and `dev-tsan`; socket and stop tests 20 times under both sanitizers. An independent review (Opus) found 1 major and 2 minor points, all fixed.
- **Known limit:** seven LAN machines, or one with several addresses, can still take all places that are open to the network. `allowed_cidrs` is the protection.
- **Not tested:** a client on a second physical machine, a real reverse proxy.

---

## Task `3.2.1` — Zoom, Cursors, View Bar and Agent View (`2026-12-27`)

- **Captures can be zoomed and panned** by wheel, pinch, drag, keys, and the − / + / Fit buttons. Details for the visible part load after a short pause; the older picture stays until then, so the plot is never blank.
- **Cursors** T1/T2 (time) and V1/V2 (voltage of one chosen channel) work in the live view and on captures. Readings show Δt, 1/Δt and ΔV, with Copy. On touch screens only the flags of the cursors can be dragged, so that swipes and pinches beside them still move the picture.
- **View bar** below the plot, as in the blueprint; in Class 5 its actions are in the `…` menu. Controls that cannot work, such as zoom in the live view, say why when pressed.
- **Agent view** draws 50 bins for the visible window, as `docs/agent/operation/workflow.md` recommends for `scope-cli slice`. `Show` in the Agent Log opens a capture and marks the part that an agent looked at.
- **Phones:** short of room, the inspector gives way down to 160 px before the plot gets lower than 182 px.
- **Checks:** 277 unit tests; 85 browser tests in Chromium and Firefox, also against the new server of Task `3.2.4`; JS bundle 79 of 250 KB. An independent review (Opus) found 4 major and 9 minor points, all fixed.
- **Known limits:** at 320×640 with a banner and both cursor pairs, the inspector has only 145 px. Cursor values are not snapped to samples.
- **Not tested:** real touch devices, Safari, screen readers, slow networks, captures with millions of samples.

---

## Task `3.2.2` — Settings Form and Trigger Marker (`2026-12-27`)

- **HW Config is a form:** analog channels, digital ports, trigger and time, with choices from the capabilities. It can be changed in Manual only. Nothing reaches the oscilloscope before Apply; a bar shows the number of changes, also when the inspector is closed.
- **Trigger marker `T`** at the right edge of the plot: dragging it, the slider and the number field set the same level, and a line shows its voltage. On a capture it sets the level for the next one.
- **Bad combinations are marked before Apply**, next to the field, by asking the daemon with a dry run.
- **This browser only:** waiting time for Single and which digital rows are shown.
- **Review:** the first version was sent back: an independent review (Opus) found 1 blocker, 5 major and 13 minor points, for example that a half-typed number could be applied. The draft was redesigned: only the user's choices are stored, everything else is worked out from them. A randomised test checks that Apply sends what the form shows. All points are fixed except item 28 of the backlog. **The new version was written by Opus, so a review by Neon is still open.**
- **Smoother resizing:** moving the inspector's edge restyled the whole page; it now draws 58–59 instead of 44–54 pictures per second in Chromium at double density.
- **Checks:** 363 unit tests; 121 browser tests in Chromium and Firefox; JS bundle 88 of 250 KB.
- **Known limit:** at 320×568 with a tall banner, the form has no room until the banner is closed.
- **Not tested:** real phones and their keyboards, Safari, screen readers, real hardware.

---

## Task `3.2.3` — Measure, Command Palette and Download (`2026-12-27`)

- **Measure tab:** voltage, timing and digital edges, for the whole capture or from T1 to T2. The inputs come from each plugin's schema, so new measurement plugins appear by themselves. A result says what it measured (capture, channel, window, settings) and is marked when it no longer fits what is chosen.
- **Command palette:** `Ctrl+K`, `Cmd+K`, or the magnifier in the top bar. It uses the same actions as the buttons; a command that cannot run says why.
- **Download:** data (`.bin`) and description (`.json`) in the JSON tab, byte for byte as the daemon sends them. The open capture has a Files button in the list.
- **Review** (independent, Opus): no blocker, 1 major and 14 minor points and 5 suggestions, all fixed. The major one: a held Enter in the palette also pressed the button behind it.
- **Checks:** 422 unit tests; 139 browser tests in Chromium and Firefox; JS bundle 100 of 250 KB.
- **Not tested:** real touch devices, Safari, Mac, screen readers, very large downloads. Downloading with a token has only unit tests.

---

## Task `3.2.5` — Browser Test Matrix, LAN/TLS and Guides (`2026-12-27`)

- **Browser tests** now cover every display class at its smallest and largest size on `/` and `/captures/:id`, the walk through all classes with cursors, zoom and unsaved changes, LAN with TLS, token and WebSocket ticket, a TLS proxy, two users with the lock, restart of `scoped`, bad addresses, USB release, slow connections, contrast in both themes, and the first render. Duplicate tests were removed.
- **Guides:** [Web UI Guide](user/operation/web-ui-guide.md) and [Troubleshooting](user/operation/troubleshooting.md). Checklist for Gate 4: `tests/stage_3_2_user_test.md`.
- **Two product bugs found and fixed:** Acquire USB in the banner could be pressed while someone else held Manual; placeholder text was too pale in the light theme.
- **Review** (independent, Opus): no blocker, 6 major and 10 minor points, all fixed. Several tests could not fail; each was then shown to fail with that part of the UI broken.
- **Found, not solved here:** backlog items 31 (refused requests are not logged) and 32 (settings are lost at a restart). Open for the lead: `scoped` lets anyone release the USB connection while someone else holds Manual.
- **Checks:** 418 unit tests; 161 browser tests in Chromium and Firefox in 232 s; JS bundle 100 of 250 KB.
- **Not tested:** waiting for a trigger and Cancel (the simulator always triggers), a second physical machine, a real reverse proxy, real touch devices, Safari, screen readers. The browser tests have not run on GitHub yet; they do so at the pull request to `main`.

---

## Task `3.2.7` — Simulator Trigger and USB under the Manual Lock (`2026-12-30`)

- **Simulator:** it now triggers like an oscilloscope. The source crosses the level at `t = 0`, on analog channels and on digital pins. A level that the signal never reaches means waiting in `Normal` and `Single`; `Auto` captures untriggered after its own time. Nothing is connected to `EXT`. The default configuration gives the same samples as before.
- **USB:** while someone holds Manual, only that holder can release or acquire USB, also over the Unix socket. An administrator first ends the lock with `scope-cli lock release-admin`. `scope-cli hardware` has `--holder-id`.
- **`CaptureTimeout` is HTTP `504` instead of `408`.** Browsers send a request again after `408`, so a missed trigger started one capture after another and the page never said "No trigger".
- **New settings end a live picture that waits for its trigger.** Otherwise a corrected level would act up to 5 s later.
- **Protected `hardware` files changed** (approved by the lead): `hardware_types.h`, `hardware_worker`, `lease_lock.cpp`, `mock_driver`, `mock_motion`, new `mock_trigger` and `mock_capabilities`, `hardware_system.cpp`. `acquisition` is unchanged; see backlog item 33.
- **Checks:** 214 tests in `debug`, `dev-asan` and `dev-tsan`; tests for waiting, previews and USB 20 times under both sanitizers.

---

## Task `3.2.8` — Trigger Position, Threshold Sliders and Form Fixes (`2026-12-30`)

- **Sliders** for the trigger position in percent and for the threshold of each digital port. They share one component with the level slider. On touch screens, scrolling the form no longer moves a slider.
- **Waiting for a trigger** is shown on the plot and in the status, and stays while a Single in between fails too.
- **Settings form, after an independent review** (Neon: 4 major, 3 minor points): a level that was moved into its range does not come back after an Apply whose answer got lost; numbers are not rounded into their limits; the page does not ask the daemon about problems that it knows itself; a refused Apply keeps the message beside its field; lost or broken answers make the page read the settings again.
- **Review of both tasks** (Neon): no blocker, 3 major and 4 minor points, all fixed. The major ones: `Auto` with a very long own time was shown as lost data, a refused USB command did not refresh the lock, and a swipe at the end of the form moved a slider.
- **Checks:** 459 unit tests; 172 browser tests in Chromium and Firefox, 2 skipped (touch in Firefox); JS bundle 101 of 250 KB.
- **Not tested:** real touch devices, Safari, screen readers, real hardware.

---

## Gate 3.5 — Stage 3.2 External Review (`2026-12-30`)

- **AI Studio** (`b1bab49..6cbacb3`): no blocker, 1 major, 9 minor findings and 2 questions. A separate read-only agent (Neon) checked each against the code: the major one is minor, 5 are rejected with evidence, nothing had to be fixed before Gate 4A.
- **Fixed anyway, because small:** new settings that end a wait for the trigger get their own time before "No new data"; two browser tests wait for drawn pictures instead of a fixed time; a stress test no longer hides unexpected errors; the test budget of the browser suite, the touch limits of the automated tests, and connection limits behind a reverse proxy are documented.
- **Left as it is:** `MockDriver::clear_faults()` writes an atomic flag without the mutex. It cannot cause a fault, nothing calls it, and `hardware` is protected; change it with the next edit there.
- **`uPlot` removed** after the lead had seen the traces and axes. The built page is unchanged by that.
- **Checks:** 214 C++ tests; 460 UI unit tests; 172 browser tests, 2 skipped (touch in Firefox).

---

## Gate 4A — User Tests of Stage 3.2 and Tasks `3.2.10`–`3.2.13` (`2026-12-31`)

- **Three separate agents** worked through the checklist on the same package: Neon `high` (4 findings), Opus `high` (12) and Opus `medium` (16, one of them a false alarm). Together 23 real ones: no blocker, 4 major, the rest minor or suggestions. No agent found them all.
- **`3.2.10` Live pictures stay current on a slow connection.** They were up to 12 s old at 200 KB/s, because megabytes waited in the socket and in tunnels. Now the daemon sends a ping with a number after each picture and waits for the pong before it sends many more; clients need no change. Measured in both browsers at 200 KB/s: 0.6 s.
- **`3.2.11` Inspector:** the drawer is 420 px wide, so the JSON tab is in sight; "Settings applied" no longer covers Discard and Apply; captures from earlier days show their date.
- **`3.2.12` Plot:** a picture from before a USB release is marked as old; Agent view after Show draws exactly what the agent got; keyboard focus no longer gets lost.
- **`3.2.13` Page:** scrolling over a slider in Firefox changes nothing; a picture keeps the scale it was taken with; the plot shows its focus; closing or reloading the page gives Manual back at once, but not when the user stays in the "Leave page?" dialog.
- **Left as it is:** in Firefox, `Tab` after the last control goes back to the last text field that was used (Firefox does the same on a plain page); `Waiting for trigger` appears after about 2 s, so that slow live views do not flicker; the top bar has two rows at 900 px; the form has one column at 640 px; a round trip above 400 ms gets one picture per round trip.
- **Independent reviews** (Neon): daemon 1 major and 4 minor points, page 6 major and 4 minor points. All fixed except one that was rejected (a cached page after Back) and some extra test cases.
- **Checks:** 227 C++ tests in `debug`, `dev-asan` and `dev-tsan`, the new flow-control tests 20 times under both sanitizers; 489 UI unit tests; 188 browser tests in Chromium and Firefox, 2 skipped (touch in Firefox); JS bundle 102 of 250 KB.
- **Not tested:** real phones, Safari, screen readers, a real SSH tunnel or reverse proxy, real hardware.

---

## Stage `3.2` & Phase `3` — Signed Off (`2027-01-01`)

- **Gate 4B (Lead Sign-Off):** **Signed off** (`2027-01-01`). Stage `3.2`, and with it Phase 3 (browser UI), is complete on `dev`.
- **Next:** the lead merges the pull request `dev -> main`, then the tag `phase/3`. No release and no version tag.
- **Open for later:** backlog items 28–33 in `docs/project_plan.md`; item 33 (live view waits for its trigger in 5 s pieces) is due before `PicoDriver`.

---

## Task `3.2.14` — First Run of the Browser Tests on GitHub (`2027-01-01`)

- **Two Firefox tests failed** in the first long run on GitHub. Both failures come from the tests, and both happen on this machine too with few CPU cores.
- **A press of Single was lost:** the test setup changed the port setting while `scoped` ran, so a "Restart needed" banner appeared at a random moment. It pushed the top bar down between mouse down and up, and the browser counted no click. The port is now written only before a restart. Before: 3 of 48 runs failed on two cores; after: 0 of 120.
- **Dragging the line beside the inspector at 2x:** 73 % of the possible pictures were drawn, 75 % were required. With two or four cores Firefox manages 56 to 90 %, with the daemon from before `3.2.10` as well. On CI the limit is 50 % now; elsewhere it stays at 45 pictures per second.
- **Found while repeating the suite:** the clean-up after a test failed when the closed page had given Manual back a moment earlier. It accepts that now.
- **Backlog item 34:** a user can lose a click in the same way when a banner appears during the press. This is rare, and avoiding it changes the layout, so the lead decides.
- **CI** keeps the report of failed browser tests for a week.

---

## Phase `3` — Closed (`2027-01-02`)

- **Closed:** Phase 3 is merged to `main` with PR #5 and tagged `phase/3`. All 8 checks on GitHub passed before the merge, including the long ones. No release and no version tag, as decided for now.
- **Still open:** backlog items 28–34 in `docs/project_plan.md`. Item 33 is due before `PicoDriver`.
- **Next:** Phase 4, the driver for the real oscilloscope.

---

## Tasks `4.0.1` and `4.0.2` — Trigger Waiting, Limits and Field Names (`2027-01-02`)

- **Stage `4.0`** (approved by the lead) settles the backlog before `PicoDriver`: trigger, settings profiles, banners. No hardware needed.
- **Live view** with automatic trigger waits for `auto_trigger_ms` as well, so it shows a picture also with 5 s and more. Stop ends a waiting picture at once and never touches a block capture or a newer live view: each live view has a number, and `EndPreviewStream` ends that one.
- **Queued previews expire** (`not_after`). Before, one that waited behind a very long capture could write into memory that was in use again.
- **No EXT trigger** on the 5444D MSO: the data sheet says "External trigger input – not MSO models".
- **`field_path`** in `ApiError` names the refused field; `auto_trigger_ms_max` is part of the capabilities.
- **Protected files changed:** `hardware_types.h`, `hardware_system.cpp`, `hardware_worker.{h,cpp}`, `device_profile.cpp`, `mock_capabilities.cpp`, `mock_trigger.cpp`, `acquisition_system.{h,cpp}`.
- **Checks:** 244 tests in `debug`, `dev-asan` and `dev-tsan`; lint.
- **Not tested:** a driver that ignores aborts. `acquisition` then gives up after 135 s instead of 10 s.

---

## Task `4.0.3` — Banners above the Plot (`2027-01-02`)

- **Banners** stand between the readings and the plot, and only the plot gives way. A press on Single counts also when a banner appears during it.
- **Known limit:** at 320 px width and 640 px height or less, the view bar can still move by 24 to 50 px. The same can happen when the inspector below the plot is dragged all the way up.
- **Checks:** 489 UI unit tests; 192 browser tests in Chromium and Firefox, 2 skipped (touch in Firefox).

---

## Task `4.0.4` — Settings Profiles in the Daemon and `scope-cli` (`2027-01-02`)

- **Settings profiles** (lead's design): `Default` is built in and cannot be changed; users save, change and delete their own. `scoped` starts with the one that was active last. New routes under `/api/v1/settings-profiles`, the event `settings_profiles.changed`, and `scope-cli settings list|use|save|delete`.
- **`Default` uses ±10 V** instead of ±2 V, so 3.3 V and 5 V signals are not cut off. This is the only change in protected code (`hardware_types.h`).
- **File:** `var/settings_profiles.json`, mode `0600`, or `settings/settings_profiles.json` below `SCOPED_DATA_DIR`. A broken file is put aside, and what can be read is kept. A profile that the oscilloscope refuses leads to `Default` and a message.
- **Log:** refused requests get one line each, without bodies, tokens or queries.
- **Checks:** 263 tests in `debug`, `dev-asan` and `dev-tsan`; 489 UI unit tests; 192 browser tests, 2 skipped.
- **Not tested:** a real oscilloscope, a power cut during a write, a full disk.

---

## Tasks `4.0.5`–`4.0.7` — Profiles in the Page and Review Findings (`2027-01-02`)

- **`4.0.5` Page:** the group **Profile** in HW Config as the lead approved it: choose, **Save as new**, **Save changes**, **Delete**. In a closed list the arrow keys only open it, because choosing loads a profile into the oscilloscope. A refused setting is marked by `field_path`; the search with extra dry runs is gone.
- **`4.0.6` Aborts and memory** (protected `hardware` and `acquisition`): only the watchdog thread calls `abort_capture()`, without locks and again every 5 ms until the capture has returned. Before, an abort just before arming could get lost with a real driver, and the capture would have waited without end. The memory of a capture stays taken until the driver is done with it, also when `acquisition` has given up.
- **`4.0.7` Daemon:** answer and log carry the same correlation ID; `scoped` goes on when the reader of its log goes away; a profile that is not on disk is never reported as saved; a change that came too late is `504`, not `503`; `scope-cli` takes `--` as the end of the options.
- **Protected files changed in `4.0.6`:** `hardware_types.h` (also ±10 V as default of a single channel), `hardware_worker.{h,cpp}`, `ioscilloscope.h`, `device_profile.cpp`, `hardware_system.cpp`, `acquisition_system.{h,cpp}`.
- **Independent reviews** (Neon) of `4.0.1`–`4.0.4` and `4.0.6`: no blocker for the simulator, two for a real driver, both fixed in `4.0.6`. Not taken: a limit for waiting profile requests, dangling symlinks, the limit of 100 profiles when loading a file.
- **Browser speed test:** dragging the inspector's edge in Firefox gives 34 to 56 pictures per second, the version from Phase 3 as well (30 recordings each). The limit was 45 for a single recording; now it is 40, and a slow recording is repeated once.
- **Known limits:** a driver that ignores aborts for good keeps `scoped` from stopping. After a single capture that waited longer than 135 s the live view can need up to a minute.
- **Checks:** 280 tests in `debug`, `dev-asan` and `dev-tsan`, 276 in `minimal`; 504 UI unit tests; browser tests in Chromium and Firefox, 2 skipped (touch in Firefox); JS bundle 106 of 250 KB.

---

## Task `4.0.8` — Review Findings in the Page (`2027-01-02`)

- **Independent review** (Neon) of `4.0.5` and `4.0.7`: no blocker, 5 major and 10 minor points. All fixed except `-h` as the value of an option of `scope-cli`.
- **Fixed, the main ones:** a late answer no longer brings back an old list of profiles; a refused name is shown also when the name field was closed meanwhile; **Try again** when the profiles could not be read; a mark goes as soon as its field changes; a failed load, save or delete is said beside the profile, because an open drawer can cover the banner on small phones.
- **Checks:** 523 UI unit tests; 216 browser tests, 2 skipped (touch in Firefox); 280 C++ tests in `debug`; both linters.
- **Not tested:** real phones, screen readers, a real oscilloscope.

---

## Gate 3.5 — Stage 4.0 and Actions for T3 Code (`2027-01-02`)

- **Gate 3.5:** AI Studio reviewed `e46859b..914c1e8`: no blocker, no major, 7 minor findings; a separate agent checked each.
- **Fixed (3):** the page refuses the same characters in a profile name as `scoped`; the schema has the limit of 64 characters for the name; the installation guide names the right folder for the profiles below `SCOPED_DATA_DIR`.
- **Not changed (4):** a lock taken in the instant in which an inactive profile is deleted (systems answer over the bus, a short gap always remains); more than 100 profiles in a file are loaded (cutting them off would lose profiles; the API document says so now); a link as profile file (useful, and planting one needs the rights of `scoped`); rights of a new folder (the file itself is `0600`).
- **New:** `scripts/demo.sh` runs the built page with a simulated oscilloscope on port 20710, `scripts/guarded.sh` gives heavy commands a memory limit, and `t3.json` offers both, the tests and the linters as actions in T3 Code.

---

## Gate 4A and Tasks `4.0.9`–`4.0.10` — Stage 4.0 (`2027-01-02`)

- **Gate 4A:** Opus `high` and Opus `medium` tested the same package side by side, both **pass with findings**. Together 1 major and 9 minor problems; 4 of them (with the major one) found by both, 4 only by `high`, 2 only by `medium`, of which 1 was intended.
- **Fixed in the page:** **Stop** before the first picture no longer says "Loading the capture" for ever; after **Stop** the state stays `Stopped`; on upright phones the buttons of banners are always in view; `Escape` and `Tab` in the open profile list load nothing (Chromium); the form stays in place when Manual changes hands and at the first change; a double-click on **Save** no longer opens the question about deleting.
- **Fixed in `scoped`:** "Restart needed" is shown on every page while it is true, and goes when the old value comes back (`restart_required` in the status, the whole list in `config.requires_restart`). The page says when the saved profiles could not be read.
- **Review** (Neon) of both tasks: 3 major and 4 minor points, mainly quick presses of **Stop**, **Single** and **Run** in a row. All fixed except one: a "Restart needed" that is dismissed in the instant in which the page loads can come back once. A second look found two more gaps of that kind, also fixed.
- **Checks:** 284 tests in `debug`, `dev-asan` and `dev-tsan`; 546 UI unit tests; 237 browser tests in Chromium and Firefox, 3 skipped; all linters.
- **Not changed:** names of profiles that differ only in the case of letters such as `ä` stay different (the guide says so). A trigger level outside the range is item 37 of the backlog.
- **Protected paths:** no change in `hardware` or `acquisition`.

---

## Gate 4B and Task `4.0.11` — Stage 4.0 Closed (`2027-01-02`)

- **Gate 4B (Lead Sign-Off):** **Signed off**, with the changes in the protected `hardware` and `acquisition` systems. One visual bug, fixed below. Stage `4.0` is complete on `dev`; the phase gate stays with Stage `4.1`.
- **The bug:** in a split-screen window, dragging **Trigger position** across the applied value made the plot jump by 50 px, about three digital rows. The bar with **Discard** and **Apply** took its height from the plot, and it goes as soon as nothing is left to apply.
- **The fix:** inspector, success message and bar share one box, `.scope-panel`, and the bar takes its room from the inspector. The same holds for the drawer. While the inspector is hidden, the plot still gives way, because there is nothing else to take the room from.
- **Tests:** a browser test compares every height of the plot in nine window sizes, also one that lasts a single frame.
- **Review** (Neon), also of the last two commits before this gate: 6 minor points. Four fixed, among them `Escape` on **Discard** or **Apply** in an open drawer. Two left: after a refused cancel, the capture of **Stop** can run until its time is over when another capture is opened; the resize line has a short dead zone while the bar shows a message of several lines in a small window.
- **Checks:** 548 UI unit tests, 239 browser tests in Chromium and Firefox, 3 skipped; UI linters. One run of the speed test for the resize line failed in Firefox with 39.5 of 40 pictures per second. Old and new version compared, 16 tests each: the same spread, so this is no regression (backlog 38). No change outside `ui/`, the documents and the test plan.
- **Decided for Stage `4.1`:** the page also asks before loading another profile when the applied settings are not saved; Gate 4A with Opus `high` and Opus `medium` side by side stays.

---

## Stage 4.1 Approved and Task `4.1.3` (`2027-01-03`)

- **Plan approved by the lead**, with the changes in the protected `hardware` system and with loading the Pico library when it is needed instead of linking it. The stage context in the project plan has the details.
- **No gaps in HW Config:** with two to four columns, **Trigger** and the other lower groups stood below the highest group of the row above, up to 116 px away from the group in their own column. Every column is now packed with the same distance of 20 px. Order and keyboard sequence are unchanged.
- **Loading a profile** also asks first when the applied settings are not saved in a profile, from the list and from the command palette.
- **Checks:** 549 UI unit tests; browser tests in Chromium and Firefox with a new one for one to five columns; speed tests; UI linters. No change outside `ui/` and the documents.
