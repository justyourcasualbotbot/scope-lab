# scope-lab — Project Plan

**Document:** Doc 5 (`docs/project_plan.md`)
**Status:** Accepted (2026-12-11) · **Amended:** 2026-12-19 (synced `base_tech_spec.md` §9/§13 Gate 3.5 + Gate 4A/4B default workflow & aligned UI Stages `3.1`, `3.2`, `5.2` with `web_ui_tech_spec.md` §10.6 `D22` Multi-Display Contract, visual blueprints, and §12 min/max + dynamic transition verification)
**Date:** 2026-12-11
**Project / Repository:** `scope-lab` (`justyourcasualbotbot/scope-lab`)
**Governing Inputs:**
- Doc 1: `docs/base_tech_spec.md`, `docs/cpp23_tech_spec.md`, `docs/typescript_tech_spec.md`, `docs/system_architecture_spec.md`, `docs/web_ui_tech_spec.md`
- Doc 2: `docs/project_understanding.md` (Accepted), `docs/services.md`
- Doc 3: `docs/testing_spec.md` (Accepted)
- Doc 4: `docs/git_workflow.md` (Accepted)

---

## Global Plan Invariants *(Inlined Reference for Main Agent Scheduling)*

- **Self-contained execution rule:** When dispatching any task, the main agent passes **the owning Stage Brief followed by the Task Brief** as the executor's complete prompt (plus listed dependency handoff files `tmp/handoff/<task-id>.md`). Executors never open spec docs or conversation history.
- **Disjoint parallel surfaces:** Parallel tasks within a stage have provably disjoint `Files touched` lists. Any task modifying an existing file serializes via `Depends on`.
- **Single git writer:** Code-writing executors never run `git` or `gh`. After Gates 1–2 pass, the main agent invokes the Version-Control Sub-Agent (`docs/git_workflow.md` §8) with the exact `Files touched` list.
- **Four-Gate Closure, Optional Gate 3.5 & Two-Stage Gate 4 *(Every Stage — `base_tech_spec.md` §9, §13)*:** Every stage closes all four gates before the next stage starts: Gates 1–3 → **Pre-4A Token, Gate 3.5 & Hardware-Setup Pause** (report Gates 1–3 summary; recommend optional **Gate 3.5 External Review** [`external-code-review`: `ai-studio` + dedicated read-only Review-Triage Sub-Agent / `fallback` local read-only reviewer / `skip` logged in `docs/worklog.md`]; explicitly declare `Hardware required: None` or `Hardware required: YES` with the exact bench-setup checklist; stop and wait for lead go-ahead) → **Gate 4A** (Testing Sub-Agent executes `tests/stage_<phase>_<stage>_user_test.md` first — strictly without repeating automated Gate 1–3 suites, including cold-reader deliverable-doc checks) → **Gate 4B** (lead verification & sign-off). Closing a phase's final stage also closes the Phase Gate (`dev -> main` PR + `phase/<N>` tag).
- **Zero absolute project paths:** All project paths are relative to `scope-lab/`. External workspace paths use `$WS_ROOT/...`; host OS paths (`/run/scoped/scoped.sock`, `/opt/picoscope`, `/dev/bus/usb`) are OS runtime paths only.
- **Mandatory per-plugin doc rule:** Every plugin stage delivers both `docs/user/plugins/<plugin>.md` and `docs/agent/plugins/<plugin>.md`.
- **Mandatory UI Multi-Display & Blueprint Contract (`web_ui_tech_spec.md` §4 rule 8, §10.6, §12.4, §14):** Before implementing any Phase 3 or Phase 5 UI screen, run `/ui-design-blueprint` to establish its visual reference under `docs/ui-blueprints/<screen-slug>/`. Active D22 display classes across every UI route (`/` and `/captures/:id`): **Class 2** (`1280–1599px` landscape) `Primary`; **Class 1** (`>=1600px`, cap `2560px`), **Class 3a** (`900–1279px` landscape), **Class 3b** (`640–899px` any or `900–1440px` portrait), **Class 4** (`360–639px` mobile portrait — observe/triage & capture-inspection parity), and **Class 5** (`<=500px` short-height landscape) `Supported`. `shell/` owns viewport-class macro layout, structural transitions (side rail ↔ drawer ↔ bottom sheet), and state preservation across resizes/orientation flips; `views/` & `ui-kit/` adapt strictly via `@container` and design tokens; Tier-2 layout/density prefs clamp safely per class; Gates 2–4 verify container extremes, min/max edges, and continuous cross-class transitions per screen.
- **Mandatory Library Lifecycle Review *(Every Phase Gate — Stages `2.2`, `3.2`, `4.1`, `5.2`)*:** Before closing any Phase Gate (`dev -> main` PR + `phase/<N>` tag), audit: (a) **pin hygiene** (`deps.json` sole authority for C++ `ws_libs`, `native_manifests.ui -> ui/package.json` sole authority for TS/UI exact pins, zero floating tags or duplicate manifests), (b) **branch-ref register** (confirm no unpinned branch refs remain across `deps.json`, `ui/package.json`, and CI workflows, or record lead-approved exceptions), (c) **continued justification** (verify each external/base dependency is still actively used and not superseded), and (d) **workshop cleanliness** (no stray vendored copies under `third_party/`, clean `$WS_ROOT/ws-libs/` tags).
- **Accepted Phase-0/1 Baselines *(Do Not Churn Working Code)*:**
  - Wire timestamps remain `timestamp_ns` (`int64` nanoseconds) per `docs/api_projection.md` (project tiebreaker).
  - Generated TypeScript wire types remain at `ui/src/types/generated/` (consistent across `scripts/generate_ui.sh`, `ui/tsconfig.json`, and `ui/src/types/index.ts`).
  - Phase-0 `ws-*-cpp23` (`v0.2.0`, `ws::error`/`ws::config`/`ws::bus` aliases) and `cpp23-web` workspace pins are retained as-is; any *new* mid-project base library must follow the live GitHub org scan (`gh repo list ws-base-libs`, `ws-workspaces`, `ws-sandboxes`) and lead sign-off rule.

---

# Phase 0 — Bootstrap & Repo Scaffold

**Phase Goal:** Establish the buildable C++23 + TypeScript/SolidJS repository skeleton consuming existing `$WS_ROOT/ws-libs/` and `$WS_ROOT/ws-workspaces/cpp23-web`, canonical `scripts/*` wrappers (`portmap.sh` included), config/schema skeletons, CI workflows, and doc roots.

## Stage 0.1 — Build Tooling, `deps.json`, UI Scaffold, Configs, Schemas & CI

- **Stage ID:** `0.1`
- **Goal:** Create the full offline-buildable C++23 and Browser UI scaffold with canonical scripts, pinned dependencies, configs, wire schema skeletons, and CI workflows.
- **Delivers:** Root CMake/presets/deps manifest, `scripts/*` (incl. `portmap.sh` & `*_ui.sh`), `config/` defaults + `ps5444d_mso.json`, `schemas/` + `docs/api_projection.md` skeleton, `ui/` SolidJS/Tailwind/Vite/Biome/Vitest/Playwright scaffold, `CODEOWNERS`, `AGENTS.md`, `README.md`, `.github/workflows/ci.yml`, `scripts/ci.sh`, `docs/user/` & `docs/agent/` skeletons.
- **Depends on:** None (Docs 1–5 accepted; lead creates `justyourcasualbotbot/scope-lab` GitHub repo before first push).
- **Stage context:**
  - **Containerized offline workspace:** All offline C++23 and UI builds/tests execute inside `$WS_ROOT/ws-workspaces/cpp23-web/run.sh` (`WS_WORKSPACE=cpp23-web`). Every `scripts/*.sh` wrapper checks `[ "${WS_WORKSPACE:-}" = "cpp23-web" ]` and delegates into `$WS_ROOT/ws-workspaces/cpp23-web/run.sh` when invoked on host (except `pico-release`, which is host-native).
  - **C++23 rules:** GCC 15.2.0 (`libstdc++`) primary + Clang 21.1.8 (`clang-tidy`, `clang-format`, CI cross-check); CMake 4.5 + Ninja; presets `debug`, `minimal`, `dev-asan` (ASan+UBSan), `dev-tsan` (TSan, strictly separate from ASan), `clang-tidy`, `bench-release` (`-O3 -flto -DNDEBUG`), `pico-release` (`-DSCOPED_DRIVER_PICO=ON`) outputting into `build/<preset>/`; `-Wall -Wextra -Wpedantic -Werror` on all project targets (`SYSTEM` for third-party/PicoSDK); plain `.h` headers everywhere.
  - **Reused `ws-base-libs` (linked via `deps.json` from `$WS_ROOT/ws-libs/`, never vendored):** `ws-error-cpp23` (`v0.2.0`), `ws-config-cpp23` (`v0.2.0`), `ws-bus-cpp23` (`v0.2.0`), `ws-error-typescript` (`v0.1.0`). System packages in `cpp23-web`: Boost 1.90 (Asio/Beast/System), OpenSSL (`libssl-dev`), `nlohmann_json` 3.11.3, `Catch2` 3.7.1.
  - **TypeScript/UI rules:** TypeScript `5.9.3` strict ESM (`strict`, `noUncheckedIndexedAccess`, `exactOptionalPropertyTypes`, `noImplicitOverride`, `noFallthroughCasesInSwitch`, `noImplicitReturns`, `verbatimModuleSyntax`, `isolatedModules`, `noUnusedLocals`, `noUnusedParameters`, `noPropertyAccessFromIndexSignature`), `pnpm@12.25.1` committed lockfile (exact pins, no `^`/`~`), Vite `8.4.0` (public source maps, content-hashed `ui/dist/`, dev proxy `127.0.0.1:20710 -> 127.0.0.1:20700`), Biome `2.6.9` (format + lint + layer import rules: `views/` never imports `client/`, `client/` never imports `state/`/`views/`, `types/` imports nothing, `ui-kit/` imports `types/` only), Vitest `5.1.2`, Playwright `1.65.1` (Chromium + Firefox), SolidJS + `@solidjs/router` + Tailwind CSS `4.3.5` + `uplot@1.6.32` + `@tanstack/solid-virtual` + `json-schema-to-typescript`.
  - **`portmap` contract:** Install thin `scripts/portmap.sh` via `~/.ops-toolkit/portmap/install.sh --into-project` (never vendor `portmap.py`). Persistent claims: `scope-lab-api` = `127.0.0.1:20700`, `scope-lab-dev-ui` = `127.0.0.1:20710`.
  - Never run `git` or `gh` inside code tasks.
- **Stage gate:**
  - Gate 1: `scripts/lint.sh`, `scripts/build.sh debug`, `scripts/build.sh minimal`, `scripts/generate_ui.sh`, `scripts/lint_ui.sh`, `scripts/build_ui.sh` (`<= 250 KB` gzipped) all pass with zero warnings.
  - Gate 2: `scripts/test.sh debug`, `scripts/test.sh minimal`, `scripts/test.sh dev-asan`, `scripts/test.sh dev-tsan`, `scripts/test_ui.sh` pass.
  - Gate 3: `scripts/ci.sh` passes end-to-end inside `cpp23-web`; `scripts/portmap.sh list` verifies persistent claims `20700` & `20710` (and isolated `$PORTMAP_HOME` test passes).
  - Gate 4: **Pre-4A Pause** (`Hardware required: None (MockDriver / offline)`) → **Gate 4A** (cold-consumer Testing Sub-Agent runs `tests/stage_0_1_user_test.md`) → **Gate 4B** (lead sign-off closes Phase 0: PR `dev -> main` + `phase/0`).

### Task `0.1.1`
- **Goal:** Create `.gitignore`, `CODEOWNERS`, `AGENTS.md`, `deps.json`, C++23 CMake/presets/codegen infrastructure, `include/system/isystem.h`, canonical C++ `scripts/` wrappers, and a Catch2 smoke test.
- **Context:** `CMakeLists.txt` enforces the two include roots (`include/user/` + generated `user_types.h` vs. `include/system/`), defines `option(SCOPED_DRIVER_PICO ... OFF)` and the 7 MVP plugin toggles (`SCOPED_PLUGIN_BASIC_VOLTAGE`, `SCOPED_PLUGIN_TIMING_EDGES`, `SCOPED_PLUGIN_GPIO_EVENTS`, `SCOPED_PLUGIN_DIFF_CHANNEL`, `SCOPED_PLUGIN_DECODE_UART`, `SCOPED_PLUGIN_DECODE_SPI`, `SCOPED_PLUGIN_DECODE_CAN` — all `OFF` in `minimal` preset via `SCOPED_ENABLE_PLUGINS=OFF`), and wires `cmake/generate_user_types.cmake` (concatenating listed `include/system/systems/<name>/<name>_types.h` files with verified named include guards preserved into `build/<preset>/generated/include/user/user_types.h` so `app/main.cpp` sees system types without `include/system/` on its path and `app_api.cpp` coexists with zero redefinition) and `cmake/generate_plugin_registry.cmake` (`configure_file()`). `include/system/isystem.h` defines `namespace ws::systems` (`SystemErrorCode { InitFailed, StartFailed, StopFailed, InvalidState }`, `using SystemError = ws::Error<SystemErrorCode>`, `enum class Health { Healthy, Degraded, Stopped, Failed }`, `struct HealthStatus { Health state; std::optional<std::string> detail; }`, and `ISystem` with `initialize(std::filesystem::path const& config_path, std::string_view user_overrides_json) -> std::expected<void, SystemError>`, `start()`, `stop()`, `name()`, `version()`, `health()`). `CODEOWNERS` protects `hardware` and `acquisition` header/src/details paths.
- **Inputs:** None.
- **Outputs:** `.gitignore`, `CODEOWNERS`, `AGENTS.md`, `deps.json`, `schemas/deps.schema.json`, `CMakeLists.txt`, `CMakePresets.json`, `cmake/{warnings.cmake,Dependencies.cmake,generate_user_types.cmake,generate_plugin_registry.cmake}`, `include/system/isystem.h`, `scripts/{_in_workspace.sh,portmap.sh,build.sh,test.sh,lint.sh,bench.sh,clean.sh}`, `tests/unit/smoke_test.cpp`.
- **Files touched:** `.gitignore`, `CODEOWNERS`, `AGENTS.md`, `deps.json`, `schemas/deps.schema.json`, `CMakeLists.txt`, `CMakePresets.json`, `cmake/warnings.cmake`, `cmake/Dependencies.cmake`, `cmake/generate_user_types.cmake`, `cmake/generate_plugin_registry.cmake`, `include/system/isystem.h`, `scripts/_in_workspace.sh`, `scripts/portmap.sh`, `scripts/build.sh`, `scripts/test.sh`, `scripts/lint.sh`, `scripts/bench.sh`, `scripts/clean.sh`, `tests/unit/smoke_test.cpp`.
- **Steps:**
  1. Write `.gitignore` covering `build/`, `third_party/`, `tmp/`, `var/captures/`, `ui/dist/`, `ui/node_modules/`, `ui/playwright-report/`, `ui/test-results/`, `*.pem`, `*.key`, `*.crt`, `.env*`, `*.sock`, `*.log`.
  2. Author `CODEOWNERS` (protecting `hardware` & `acquisition` paths) and concise `AGENTS.md`.
  3. Author `deps.json` and `schemas/deps.schema.json` pinning `ws-error-cpp23` (`v0.2.0`), `ws-config-cpp23` (`v0.2.0`), `ws-bus-cpp23` (`v0.2.0`), Boost, OpenSSL, `nlohmann_json`, `Catch2`, and optional `/opt/picoscope` search path.
  4. Author `CMakeLists.txt`, `CMakePresets.json` (all 7 presets into `build/<preset>/`), `cmake/*`, and `include/system/isystem.h` (`ws::ISystem`, `SystemErrorCode`, `HealthStatus`).
  5. Install `scripts/portmap.sh` via `~/.ops-toolkit/portmap/install.sh --into-project`, write `scripts/_in_workspace.sh` + canonical C++ scripts, and add `tests/unit/smoke_test.cpp` verifying `ws-error-cpp23`, `ws-config-cpp23`, and `ws-bus-cpp23` link cleanly.
- **Tests:** `scripts/build.sh debug && scripts/test.sh debug && scripts/build.sh minimal && scripts/test.sh minimal && scripts/lint.sh`.
- **Depends on:** None.
- **Handoff note:** Write `tmp/handoff/0.1.1.md` listing exact CMake targets (`ws-error-cpp23`, `ws-config-cpp23`, `ws-bus-cpp23`, `Catch2::Catch2WithMain`), `generate_user_types.cmake` list variable, and `generate_plugin_registry.cmake` registration macro/list.

### Task `0.1.2`
- **Goal:** Create default three-tier configuration files, the `ps5444d_mso.json` device profile, CI test config, initial JSON wire schemas under `schemas/`, and the `docs/api_projection.md` v0.1 skeleton.
- **Context:** Runs in parallel with `0.1.3` (disjoint file surfaces). Config values must match the accepted defaults: `max_samples_per_capture = 4000000`, `2 + 8` slabs (CI override `262144`, `2 + 4` slabs), `capture_timeout_default_ms = 5000` / `max = 60000`, `manual_lock_idle_timeout_s = 300`, `ws_disconnect_grace_s = 15`, `data_dir = "var/captures"`, `transport.mode = "local"`, `http_port = 20700`, `uds_path = "/run/scoped/scoped.sock"`, `ws_heartbeat_interval_s = 15` / `timeout = 30`.
- **Inputs:** `0.1.1`.
- **Outputs:** `config/app.config.json`, `config/user.config.json`, `config/ui.json`, `config/ci.config.json`, `config/systems/{config,hardware,acquisition,analysis,transport}.json`, `config/profiles/ps5444d_mso.json`, `schemas/{common,api,ws_events}.schema.json`, `docs/api_projection.md`.
- **Files touched:** `config/app.config.json`, `config/user.config.json`, `config/ui.json`, `config/ci.config.json`, `config/systems/config.json`, `config/systems/hardware.json`, `config/systems/acquisition.json`, `config/systems/analysis.json`, `config/systems/transport.json`, `config/profiles/ps5444d_mso.json`, `schemas/common.schema.json`, `schemas/api.schema.json`, `schemas/ws_events.schema.json`, `docs/api_projection.md`.
- **Steps:**
  1. Write `config/app.config.json`, empty `config/user.config.json`, `config/ui.json` (Tier-1 defaults: `theme: "dark"`, `default_view_mode: "full"`, `activity_log_limit: 1000`, `stream_max_fps: 60`), `config/ci.config.json` (scaled test ceilings/timeouts), and all 5 `config/systems/*.json` schemas with explicit `user_override` and `requires_restart` metadata.
  2. Write `config/profiles/ps5444d_mso.json` declaring PicoScope 5444D MSO (`"5444DMSO"`, 4 analog FlexRes 8/12/14/15/16-bit, 200 MHz, voltage ranges, 16 MSO digital `PORT0`/`PORT1`, AWG present).
  3. Author `schemas/{common,api,ws_events}.schema.json` (error payload, status, capabilities, config, capture, envelope, analyze, lock, hardware, ws-ticket, WS event envelope) and `docs/api_projection.md` v0.1 documenting REST endpoints, binary `int16_t` WS header, error codes, and idempotency rules.
- **Tests:** Validate every JSON file parses strictly and every schema is valid Draft-07/2020-12 JSON Schema inside `cpp23-web`.
- **Depends on:** `0.1.1`.
- **Handoff note:** Write `tmp/handoff/0.1.2.md` listing all config field paths, `user_override` whitelists, and schema file names consumed by `scripts/generate_ui.sh`.

### Task `0.1.3`
- **Goal:** Scaffold the `ui/` SolidJS + TypeScript + Vite + Tailwind v4 + `uPlot` + `@tanstack/solid-virtual` + Biome + Vitest + Playwright project and canonical `scripts/*_ui.sh` wrappers.
- **Context:** Runs in parallel with `0.1.2` (disjoint file surfaces). Align shared versions with `lift-lab`: `pnpm@12.25.1`, `typescript@5.9.3`, `vite@8.4.0`, `vitest@5.1.2`, `@biomejs/biome@2.6.9`, `@playwright/test@1.65.1`, `tailwindcss@4.3.5`, `@tailwindcss/vite@4.3.5`, `uplot@1.6.32`, `ws-error-typescript` (`v0.1.0`). Pin `solid-js`, `@solidjs/router`, `@tanstack/solid-virtual`, `vite-plugin-solid`, and `json-schema-to-typescript` to exact versions. `scripts/dev_ui.sh` claims/releases `scope-lab-dev-ui` (`20710`) via `scripts/portmap.sh`. `scripts/build_ui.sh` enforces `<= 250 KB` initial gzipped JS bundle.
- **Inputs:** `0.1.1` (`.gitignore`, `scripts/_in_workspace.sh`, `scripts/portmap.sh`).
- **Outputs:** `ui/package.json`, `ui/pnpm-lock.yaml`, `ui/tsconfig.base.json`, `ui/tsconfig.json`, `ui/vite.config.ts`, `ui/biome.json`, `ui/vitest.config.ts`, `ui/playwright.config.ts`, `ui/index.html`, `ui/src/styles/tokens.css`, `ui/src/shell/bootstrap.tsx`, `ui/src/types/index.ts`, `ui/tests/smoke.test.ts`, `scripts/{generate_ui.sh,lint_ui.sh,test_ui.sh,build_ui.sh,dev_ui.sh}`.
- **Files touched:** `ui/package.json`, `ui/pnpm-lock.yaml`, `ui/tsconfig.base.json`, `ui/tsconfig.json`, `ui/vite.config.ts`, `ui/biome.json`, `ui/vitest.config.ts`, `ui/playwright.config.ts`, `ui/index.html`, `ui/src/styles/tokens.css`, `ui/src/shell/bootstrap.tsx`, `ui/src/types/index.ts`, `ui/tests/smoke.test.ts`, `scripts/generate_ui.sh`, `scripts/lint_ui.sh`, `scripts/test_ui.sh`, `scripts/build_ui.sh`, `scripts/dev_ui.sh`.
- **Steps:**
  1. Initialize `ui/package.json` with `"type": "module"`, exact pinned deps, `ws-error-typescript` (`v0.1.0`), and generate `ui/pnpm-lock.yaml` inside `cpp23-web`.
  2. Configure `ui/tsconfig.base.json` + `ui/tsconfig.json`, `ui/vite.config.ts` (public source maps, content hashes, proxy `/api` & `/ws` -> `127.0.0.1:20700`), `ui/biome.json` (format + lint + 4-layer import restrictions), `ui/vitest.config.ts` (`10 s` timeout), `ui/playwright.config.ts` (`120 s` suite / `30 s` test, Chromium + Firefox).
  3. Create `ui/src/styles/tokens.css` (Dark-first + Light CSS custom-property tokens for Tailwind v4), minimal `ui/src/shell/bootstrap.tsx`, `ui/tests/smoke.test.ts`, and all 5 executable `scripts/*_ui.sh` scripts.
- **Tests:** `scripts/lint_ui.sh && scripts/build_ui.sh && scripts/test_ui.sh`.
- **Depends on:** `0.1.1`.
- **Handoff note:** Write `tmp/handoff/0.1.3.md` recording exact pinned UI package versions, `generate_ui.sh` output directory (`ui/src/types/generated/`), and Biome layer rules.

### Task `0.1.4`
- **Goal:** Create tiered GitHub Actions CI, local `scripts/ci.sh` parity runner, `docs/user/` & `docs/agent/` index skeletons, `README.md` with verbatim canonical commands, and `tests/stage_0_1_user_test.md`.
- **Context:** CI invokes only canonical `scripts/` wrappers inside `cpp23-web` — never raw `cmake`/`vite` flags. Fast Gate runs on every push/PR; Deep Gate adds integration, Playwright E2E, Clang 21 cross-compile, and `scripts/bench.sh` on PR to `main`/stage-gate/nightly.
- **Inputs:** `0.1.1`, `0.1.2`, `0.1.3`.
- **Outputs:** `.github/workflows/ci.yml`, `scripts/ci.sh`, `docs/user/README.md`, `docs/agent/README.md`, `README.md`, `tests/stage_0_1_user_test.md`.
- **Files touched:** `.github/workflows/ci.yml`, `scripts/ci.sh`, `docs/user/README.md`, `docs/agent/README.md`, `README.md`, `tests/stage_0_1_user_test.md`.
- **Steps:**
  1. Author `.github/workflows/ci.yml` and executable `scripts/ci.sh` implementing the Fast & Deep gates from `docs/testing_spec.md` §7.
  2. Author `docs/user/README.md` and `docs/agent/README.md` indexing the planned guide tree (`getting-started/`, `operation/`, `plugins/`).
  3. Author `README.md` with the verbatim canonical command set and write the self-contained Gate-4 checklist `tests/stage_0_1_user_test.md`.
- **Tests:** Run `scripts/ci.sh fast` inside `cpp23-web` and verify `scripts/generate_ui.sh` produces zero diff on consecutive runs.
- **Depends on:** `0.1.1`, `0.1.2`, `0.1.3`.
- **Handoff note:** Write `tmp/handoff/0.1.4.md` confirming CI job names, `scripts/ci.sh` modes (`fast` / `deep`), and initial `generate_ui.sh` output.

---

# Phase 1 — Protected Core Engine (`MockDriver`) & Tier-1 Plugins

**Phase Goal:** Build and verify the zero-allocation mixed-signal engine (`ConfigSystem`, protected `HardwareSystem`, protected `AcquisitionSystem`, `AnalysisSystem`, Tier-1 plugins) with benchmarks, ASan/TSan cleanliness, and Tier-1 user & agent plugin guides.

## Stage 1.1 — `ConfigSystem` & Protected `HardwareSystem`

- **Stage ID:** `1.1`
- **Goal:** Implement `ConfigSystem` (three-tier config + `config/ui.json` hot-diff watcher) and protected `HardwareSystem` (`IOscilloscope`, `DeviceProfile`, `MockDriver`, `HardwareWorker` + watchdog, `LeaseLock`).
- **Delivers:** `ws-sys-config` and `ws-sys-hardware` CMake libraries + standalone Catch2 unit suites against in-process `ws-bus-cpp23`.
- **Depends on:** `0.1`.
- **Stage context:**
  - Every system implements `ws::ISystem` (`initialize(config_path, user_overrides_json)`, `start()`, `stop()`, `name()`, `version()`, `health()`), receives `ws-bus-cpp23` at construction, communicates strictly via bus commands/events, and never includes another system's `*_system.h` (only `*_types.h`).
  - `ConfigErrorCode` is aliased from `ws-config-cpp23` (never redefined). Non-whitelisted `user.config.json` fields fail loud (`ConfigRejected` naming field path); `requires_restart: true` changes emit `ConfigRequiresRestart`.
  - `HardwareSystem` is **protected (`CODEOWNERS`)**: single-owner `std::stop_token` `HardwareWorker` thread with injectable clock/watchdog; `DeviceProfile` intersects `config/profiles/ps5444d_mso.json` with live driver capabilities (`profile_matched: false` on unknown variant); `LeaseLock` enforces `Observe` (default) vs `Manual` (`HardwareErrorCode::ManualLockActive` `409`, auto-expiry after `manual_lock_idle_timeout_s` or `ws_disconnect_grace_s`, admin `ForceReleaseLease`).
  - All `HardwareErrorCode` values (`DeviceNotFound`, `DeviceBusy`, `HardwareReleased`, `DriverError`, `ManualLockActive`, `LeaseNotOwned`, `ConfigInvalid`, `ConfigRevisionMismatch`, `CaptureTimeout`, `CaptureAborted`, `ProfileLoadFailed`, `QueueFull`) live in `include/system/systems/hardware/hardware_types.h` with `using HardwareError = ws::Error<HardwareErrorCode>`.
  - Never run `git` or `gh` inside code tasks.
- **Stage gate:**
  - Gate 1: `scripts/lint.sh`, `scripts/build.sh debug`, `scripts/build.sh minimal` clean.
  - Gate 2: `scripts/test.sh debug`, `minimal`, `dev-asan`, `dev-tsan` pass (all `ConfigSystem` and `HardwareSystem` unit tests green, `<= 30 s` / `60 s` sanitizer).
  - Gate 3: Stage integration test wiring `ConfigSystem` + `HardwareSystem` over `ws-bus-cpp23` passes (config hot-reload, `MockDriver` capture + watchdog timeout + `LeaseLock` expiry).
  - Gate 4: **Pre-4A Pause** (`Hardware required: None (MockDriver / offline)`) → **Gate 4A** (cold-consumer Testing Sub-Agent runs `tests/stage_1_1_user_test.md` with throwaway demo under `tmp/sandbox/stage_1_1/`) → **Gate 4B** (lead sign-off).

### Task `1.1.1`
- **Goal:** Implement `ConfigSystem` wrapping `ws-config-cpp23` for three-tier config loading, fail-loud whitelist routing, and `config/ui.json` hot-diff watching.
- **Context:** Runs in parallel with `1.1.2` (disjoint file surfaces). Must register `config_types.h` in `user_types.h` generation list (via a dedicated per-system CMake file or `src/systems/config/CMakeLists.txt` included by root).
- **Inputs:** `0.1.1`, `0.1.2`.
- **Outputs:** `include/system/systems/config/{config_types.h,config_system.h}`, `src/details/systems/config/file_watcher.h`, `src/systems/config/{config_system.cpp,CMakeLists.txt}`, `tests/unit/config/config_system_test.cpp`.
- **Files touched:** `include/system/systems/config/config_types.h`, `include/system/systems/config/config_system.h`, `src/details/systems/config/file_watcher.h`, `src/systems/config/config_system.cpp`, `src/systems/config/CMakeLists.txt`, `tests/unit/config/config_system_test.cpp`.
- **Steps:**
  1. Define `ConfigFieldDiff`, `ConfigReloadRequested`, `ConfigChanged`, `ConfigRejected`, `ConfigRequiresRestart`, `UiConfigSnapshot`, and `ConfigError` alias in `config_types.h` (with named include guard).
  2. Implement `ConfigSystem` (`ws::ISystem`) using `ws-config-cpp23` to load Tier 1/Tier 2 files, extract opaque per-system override JSON strings, watch `config/systems/*.json`, `config/user.config.json`, and `config/ui.json`, compute leaf diffs, and publish `ConfigChanged` / `UiConfigUpdated`.
  3. Write standalone Catch2 unit tests verifying valid overrides, fail-loud rejection of non-whitelisted fields, `requires_restart` diff surfacing, and `config/ui.json` hot diff.
- **Tests:** `scripts/build.sh debug && scripts/test.sh debug && scripts/test.sh dev-asan && scripts/test.sh dev-tsan`.
- **Depends on:** `0.1.1`, `0.1.2`.
- **Handoff note:** Write `tmp/handoff/1.1.1.md` documenting `ConfigSystem` bus commands/events and how `config/ui.json` snapshots are queried.

### Task `1.1.2`
- **Goal:** Implement protected `HardwareSystem` public types, `IOscilloscope` HAL interface, `DeviceProfile` loader/intersector, and deterministic `MockDriver`.
- **Context:** Runs in parallel with `1.1.1` (disjoint file surfaces). `MockDriver` generates deterministic mixed-signal analog (sine/square/PWM/ADC rails) + 16-bit MSO digital (`PORT0`/`PORT1`) directly into caller-provided raw `int16_t` spans (zero heap allocation), supports `--profile <variant>` (default `"5444DMSO"`), and supports fault injection (timeout, clip, disconnect).
- **Inputs:** `0.1.1`, `0.1.2`.
- **Outputs:** `include/system/systems/hardware/{hardware_types.h,hardware_system.h}`, `src/details/systems/hardware/{ioscilloscope.h,device_profile.h,device_profile.cpp,mock_driver.h,mock_driver.cpp}`, `tests/unit/hardware/mock_driver_profile_test.cpp`.
- **Files touched:** `include/system/systems/hardware/hardware_types.h`, `include/system/systems/hardware/hardware_system.h`, `src/details/systems/hardware/ioscilloscope.h`, `src/details/systems/hardware/device_profile.h`, `src/details/systems/hardware/device_profile.cpp`, `src/details/systems/hardware/mock_driver.h`, `src/details/systems/hardware/mock_driver.cpp`, `tests/unit/hardware/mock_driver_profile_test.cpp`.
- **Steps:**
  1. Define all `hardware_types.h` value types, `ProbeAttenuation` (`X1`/`X10`/`X100`), `DeviceCapabilities`, `ControlMode`, `LeaseStatus`, `HardwareStatusSnapshot`, and every `HardwareErrorCode` value.
  2. Define `IOscilloscope` pure interface (`open`, `close`, `query_capabilities`, `validate_config`, `apply_config`, `arm_and_capture_into`, `abort_capture`).
  3. Implement `DeviceProfile` loading `config/profiles/ps5444d_mso.json`, intersecting with live `IOscilloscope::query_capabilities()`, and handling unknown variants (`profile_matched: false`).
  4. Implement `MockDriver` and standalone Catch2 unit tests covering profile intersection, unknown-variant fallback, deterministic waveform synthesis, and fault injection.
- **Tests:** `scripts/build.sh debug && scripts/test.sh debug && scripts/test.sh dev-asan`.
- **Depends on:** `0.1.1`, `0.1.2`.
- **Handoff note:** Write `tmp/handoff/1.1.2.md` documenting `IOscilloscope` method signatures and `MockDriver` fault-injection knobs.

### Task `1.1.3`
- **Goal:** Implement `HardwareWorker` (`std::stop_token` + watchdog), `LeaseLock`, `HardwareSystem` bus wiring, root CMake wiring for Stage 1.1 systems, and `tests/stage_1_1_user_test.md`.
- **Context:** Serializes after `1.1.1` & `1.1.2`. Uses an injectable clock for deterministic watchdog (`capture_timeout_default_ms`/`max_ms`), `manual_lock_idle_timeout_s`, and `ws_disconnect_grace_s` tests. `ExecuteBlockCapture` writes directly into the caller's pre-allocated buffers (zero copies).
- **Inputs:** `1.1.1`, `1.1.2`.
- **Outputs:** `src/details/systems/hardware/{hardware_worker.h,hardware_worker.cpp,lease_lock.h,lease_lock.cpp}`, `src/systems/hardware/{hardware_system.cpp,CMakeLists.txt}`, `CMakeLists.txt` (register `ws-sys-config`, `ws-sys-hardware`), `tests/unit/hardware/hardware_system_test.cpp`, `tests/stage_1_1_user_test.md`.
- **Files touched:** `src/details/systems/hardware/hardware_worker.h`, `src/details/systems/hardware/hardware_worker.cpp`, `src/details/systems/hardware/lease_lock.h`, `src/details/systems/hardware/lease_lock.cpp`, `src/systems/hardware/hardware_system.cpp`, `src/systems/hardware/CMakeLists.txt`, `CMakeLists.txt`, `tests/unit/hardware/hardware_system_test.cpp`, `tests/stage_1_1_user_test.md`.
- **Steps:**
  1. Implement `HardwareWorker` (single-owner thread, `std::stop_token` clean stop, watchdog abort on `timeout_ms` expiry, clean preview pause/resume around agent block captures, `release_hardware`/`acquire_hardware`).
  2. Implement `LeaseLock` (`Observe` default, `Manual` exclusive write lease rejecting agent writes with `ManualLockActive`, idle/WS-disconnect auto-expiry, `ForceReleaseLease`).
  3. Implement `HardwareSystem` (`ws::ISystem`) subscribing to all hardware bus commands, validating `config/systems/hardware.json` + whitelisted user overrides, and publishing status/lease/capture/preview events.
  4. Write standalone Catch2 tests covering every `HardwareErrorCode`, watchdog abort, TSan stress under concurrent status/lease/capture commands, and write `tests/stage_1_1_user_test.md`.
- **Tests:** `scripts/test.sh debug && scripts/test.sh minimal && scripts/test.sh dev-asan && scripts/test.sh dev-tsan`.
- **Depends on:** `1.1.1`, `1.1.2`.
- **Handoff note:** Write `tmp/handoff/1.1.3.md` detailing `ExecuteBlockCapture` buffer contract and `HardwareSystem` bus events for `AcquisitionSystem`.

---

## Stage 1.2 — Protected `AcquisitionSystem` (`SlabPool`, SIMD Decimator, `CaptureStore`, `LogicSource` & Benchmarks)

- **Stage ID:** `1.2`
- **Goal:** Implement protected `AcquisitionSystem` with zero-allocation 64-byte-aligned mixed-signal slabs, SIMD `int16_t` min/max decimation + fused stats, digital RLE/envelope compression, `LogicSource`, `CaptureStore`, `request_id` idempotency, and performance benchmarks.
- **Delivers:** `ws-sys-acquisition` CMake library, Catch2 unit + zero-alloc suites, `tests/bench/acquisition_bench.cpp`, and `tests/stage_1_2_user_test.md`.
- **Depends on:** `1.1`.
- **Stage context:**
  - `AcquisitionSystem` is **protected (`CODEOWNERS`)**. It may include `<systems/hardware/hardware_types.h>` (types only — never `hardware_system.h`).
  - **Zero-alloc hard invariant:** Scoped `operator new` counter must prove `0` heap allocations during `SlabPool` acquire/release, `MockDriver` fill, SIMD `int16_t` decimation + fused stats, and digital RLE/envelope compression.
  - **Alignment & isolation:** 64-byte aligned SoA buffers (`4` analog + `2` digital `int16_t` channels = 12 bytes/sample); `2` preview slabs strictly isolated from `8` capture ring slabs (CI config `262,144` samples × `2 + 4` slabs).
  - **Security & resilience:** `capture_id` strictly validated (forbidding `/`, `\`, `..`, NUL -> `AcquisitionErrorCode::InvalidCaptureId`); `request_id` TTL cache (`64` entries / `300` s default) deduplicates in-flight and recent captures.
  - **Performance targets (`bench-release`):** Analog SIMD decimator + fused stats `>= 400 MS/s` (`200 MS/s` CI fail floor); Digital RLE + envelope `>= 400 MS/s` (`200 MS/s` CI fail floor).
  - Never run `git` or `gh` inside code tasks.
- **Stage gate:**
  - Gate 1: `scripts/lint.sh`, `scripts/build.sh debug`, `scripts/build.sh minimal`, `scripts/build.sh bench-release` clean.
  - Gate 2: `scripts/test.sh debug`, `minimal`, `dev-asan`, `dev-tsan` pass (including `0` hot-path allocs and all `AcquisitionErrorCode` cases).
  - Gate 3: `scripts/bench.sh` passes throughput CI floors (`>= 200 MS/s`) and Stage 1.2 integration test (`HardwareSystem` + `AcquisitionSystem` zero-copy `SlabHandle` round-trip + disk persistence + `mmap` re-decimation) passes.
  - Gate 4: **Pre-4A Pause** (`Hardware required: None (MockDriver / offline)`) → **Gate 4A** (cold-consumer Testing Sub-Agent runs `tests/stage_1_2_user_test.md` with throwaway sandbox under `tmp/sandbox/stage_1_2/` supporting both `--demo` and `--interactive` modes — mixed-signal capture inspection, viewport slicing/zoom, clipping/fault injection, formatted errors; no Gate-3 `scripts/ci.sh` duplication) → **Gate 4B** (lead interactive exploration & sign-off).

### Task `1.2.1`
- **Goal:** Implement `acquisition_types.h`, 64-byte-aligned `SlabPool` (isolated preview & capture pools), and zero-copy `LogicSource`.
- **Context:** `SlabHandle` is RAII/ref-counted so `AcquisitionSystem` can hand it across the Stage-1 in-process bus to `HardwareSystem` and `AnalysisSystem` without copying sample data. `LogicSource` adapts either `D0..D15` from `PORT0`/`PORT1` or an analog/math `int16_t`/`float` channel via software Schmitt thresholds `(v_low, v_high)`.
- **Inputs:** `1.1.3` (`hardware_types.h`).
- **Outputs:** `include/system/systems/acquisition/{acquisition_types.h,acquisition_system.h}`, `src/details/systems/acquisition/{slab_pool.h,slab_pool.cpp,logic_source.h,logic_source.cpp}`, `tests/unit/acquisition/slab_pool_logic_test.cpp`.
- **Files touched:** `include/system/systems/acquisition/acquisition_types.h`, `include/system/systems/acquisition/acquisition_system.h`, `src/details/systems/acquisition/slab_pool.h`, `src/details/systems/acquisition/slab_pool.cpp`, `src/details/systems/acquisition/logic_source.h`, `src/details/systems/acquisition/logic_source.cpp`, `tests/unit/acquisition/slab_pool_logic_test.cpp`.
- **Steps:**
  1. Define all `acquisition_types.h` types (`CaptureId`, `SlabHandle`, `ChannelScale`, `SampleMetadata`, `AnalogStats`, `AnalogEnvelopeBin`, `DigitalEnvelopeBin`, `DigitalTransition`, `CaptureSummary`, `EnvelopePayload`, `SliceRequest`, `SliceResult`, `LogicSourceSpec`, `AgentInspectionEvent`, and every `AcquisitionErrorCode`).
  2. Implement 64-byte-aligned `SlabPool` with separate preview (`2`) and capture (`8`) pools, pin/unpin semantics (`NoFreeSlab` when exhausted), and zero dynamic allocation post-construction.
  3. Implement `LogicSource` for digital `D0..D15` and software Schmitt-triggered analog channels.
  4. Write Catch2 unit tests asserting 64-byte alignment, preview/capture isolation, `0` allocs on acquire/release, and Schmitt hysteresis edge cases.
- **Tests:** `scripts/test.sh debug && scripts/test.sh dev-asan && scripts/test.sh dev-tsan`.
- **Depends on:** `1.1.3`.
- **Handoff note:** Write `tmp/handoff/1.2.1.md` documenting `SlabPool` handle lifetime, `ChannelScale` math, and `LogicSource` iteration API.

### Task `1.2.2`
- **Goal:** Implement the SIMD-friendly `int16_t` min/max analog decimator with fused single-pass stats and the digital RLE + `(low_mask, high_mask, toggle_mask)` envelope compressor.
- **Context:** Runs in parallel with `1.2.3` (disjoint file surfaces). Operates directly on 64-byte-aligned `int16_t` spans into caller-supplied output spans with `0` heap allocations; detects analog clipping against `ChannelScale::clip_low`/`clip_high`.
- **Inputs:** `1.2.1`.
- **Outputs:** `src/details/systems/acquisition/{analog_decimator.h,analog_decimator.cpp,digital_compressor.h,digital_compressor.cpp}`, `tests/unit/acquisition/decimator_compressor_test.cpp`.
- **Files touched:** `src/details/systems/acquisition/analog_decimator.h`, `src/details/systems/acquisition/analog_decimator.cpp`, `src/details/systems/acquisition/digital_compressor.h`, `src/details/systems/acquisition/digital_compressor.cpp`, `tests/unit/acquisition/decimator_compressor_test.cpp`.
- **Steps:**
  1. Implement single-pass `decimate_analog_minmax_with_stats()` computing per-bin `(min_raw, max_raw)` and fused `AnalogStats` (`min_v`, `max_v`, `mean_v`, `clipped`) on `std::span<const int16_t>` with auto-vectorizable inner loops.
  2. Implement `compress_digital_rle()` (`[timestamp_ns, bitmask]`) and `decimate_digital_envelope()` (`low_mask`, `high_mask`, `toggle_mask`) over `PORT0`/`PORT1` spans.
  3. Write Catch2 tests verifying exact min/max preservation (no missed narrow glitches), clip detection, fused mean accuracy, RLE round-trip, toggle-mask accuracy, and `0` heap allocations via scoped `operator new` counter.
- **Tests:** `scripts/test.sh debug && scripts/test.sh dev-asan`.
- **Depends on:** `1.2.1`.
- **Handoff note:** Write `tmp/handoff/1.2.2.md` documenting decimator/compressor function signatures and bin-boundary rounding rules.

### Task `1.2.3`
- **Goal:** Implement `CaptureStore` (RAM ring + async background `var/captures` `.bin`/`.json` persistence + strict path confinement + `mmap`/raw-stream reader) and the bounded `request_id` TTL idempotency cache.
- **Context:** Runs in parallel with `1.2.2` (disjoint file surfaces). Uses `mktemp -d` in unit tests so `var/captures` is untouched. Rejects any `capture_id` containing `/`, `\`, `..`, or NUL (`InvalidCaptureId`).
- **Inputs:** `1.2.1`.
- **Outputs:** `src/details/systems/acquisition/{capture_store.h,capture_store.cpp,request_id_cache.h}`, `tests/unit/acquisition/capture_store_test.cpp`.
- **Files touched:** `src/details/systems/acquisition/capture_store.h`, `src/details/systems/acquisition/capture_store.cpp`, `src/details/systems/acquisition/request_id_cache.h`, `tests/unit/acquisition/capture_store_test.cpp`.
- **Steps:**
  1. Implement `CaptureStore` managing the RAM capture ring, async background persistence worker writing atomic `<capture_id>.bin` + `<capture_id>.json` inside confined `data_dir`, read-only `mmap` lookup for evicted captures, and chunked raw-stream reader for `OpenCaptureRawStream`.
  2. Implement `RequestIdCache` (bounded `64`-entry LRU + `300` s TTL with injectable clock) supporting both in-flight deduplication and completed `CaptureSummary` replay.
  3. Write Catch2 tests covering path traversal rejection, async persistence + reload after RAM eviction, `PersistenceFailed` graceful degradation (RAM copy stays valid), and `request_id` hit/in-flight/expiry behavior.
- **Tests:** `scripts/test.sh debug && scripts/test.sh dev-asan && scripts/test.sh dev-tsan`.
- **Depends on:** `1.2.1`.
- **Handoff note:** Write `tmp/handoff/1.2.3.md` documenting `.bin` file header layout, `CaptureStore` thread safety, and `RequestIdCache` lookup semantics.

### Task `1.2.4`
- **Goal:** Implement `AcquisitionSystem` bus wiring, root CMake registration, zero-alloc/throughput benchmarks (`tests/bench/acquisition_bench.cpp`), and `tests/stage_1_2_user_test.md`.
- **Context:** Serializes after `1.2.2` & `1.2.3`. Handles `RequestCapture`, `GetCaptureEnvelope`, `GetCaptureSlice` (publishing `AgentInspectionRecorded`), `ListCaptures`, `GetCaptureMetadata`, and `OpenCaptureRawStream`.
- **Inputs:** `1.2.1`, `1.2.2`, `1.2.3`.
- **Outputs:** `src/systems/acquisition/{acquisition_system.cpp,CMakeLists.txt}`, `CMakeLists.txt` (register `ws-sys-acquisition` & `tests/bench/`), `tests/unit/acquisition/acquisition_system_test.cpp`, `tests/bench/acquisition_bench.cpp`, `tests/stage_1_2_user_test.md`.
- **Files touched:** `src/systems/acquisition/acquisition_system.cpp`, `src/systems/acquisition/CMakeLists.txt`, `CMakeLists.txt`, `tests/unit/acquisition/acquisition_system_test.cpp`, `tests/bench/acquisition_bench.cpp`, `tests/stage_1_2_user_test.md`.
- **Steps:**
  1. Implement `AcquisitionSystem` (`ws::ISystem`) validating `config/systems/acquisition.json` + whitelisted overrides, orchestrating zero-copy `SlabHandle` handoff with `HardwareSystem` via bus commands, viewport re-decimation from RAM/`mmap`, and `AgentInspectionRecorded` broadcast on `GetCaptureSlice`.
  2. Write standalone Catch2 tests covering all `AcquisitionErrorCode` cases (`SampleLimitExceeded`, `TimeoutOutOfRange`, `NoFreeSlab`, `CaptureNotFound`, `InvalidCaptureId`, `InvalidViewport`, `InvalidChannel`, `PersistenceFailed`, `QueueFull`).
  3. Author `tests/bench/acquisition_bench.cpp` asserting `0` hot-path allocs and measuring analog SIMD decimation + fused stats (`>= 200 MS/s` CI fail floor, `>= 400 MS/s` target) and digital RLE/envelope (`>= 200 MS/s` CI fail floor), plus self-contained `tests/stage_1_2_user_test.md` specifying a `tmp/sandbox/stage_1_2/` cold-consumer harness with both `--demo` and `--interactive` exploration (mixed-signal capture inspection, viewport slicing/zoom, clipping/timeout/lock fault injection, formatted errors; no Gate-3 CI duplication).
- **Tests:** `scripts/test.sh debug && scripts/test.sh minimal && scripts/test.sh dev-asan && scripts/test.sh dev-tsan && scripts/bench.sh`.
- **Depends on:** `1.2.2`, `1.2.3`.
- **Handoff note:** Write `tmp/handoff/1.2.4.md` recording measured benchmark throughput and `CaptureViewRef` API for `AnalysisSystem`.

---

## Stage 1.3 — `AnalysisSystem`, Two-Level `PluginRegistry`, Tier-1 Plugins & Plugin Docs

- **Stage ID:** `1.3`
- **Goal:** Implement `AnalysisSystem` with two-level compile+runtime opt-in `PluginRegistry`, reusable float scratch arena, Tier-1 plugins (`basic_voltage`, `timing_edges`, `gpio_events`), committed golden fixtures, and mandatory user + agent plugin documentation.
- **Delivers:** `ws-sys-analysis`, Tier-1 plugins under `src/plugins/`, `tests/fixtures/` Tier-1 `.bin`/`.json` fixtures, `docs/user/plugins/` & `docs/agent/plugins/` Tier-1 guides, and `tests/stage_1_3_user_test.md`.
- **Depends on:** `1.2`.
- **Stage context:**
  - Two-level opt-in: Level 1 CMake `option(SCOPED_PLUGIN_<NAME> ... ON)` (all `OFF` in `minimal` preset) + `configure_file()` generated `register_builtin_plugins()` (never static-init registration); Level 2 runtime `enabled_plugins` allowlist in `config/systems/analysis.json`.
  - Pure-function stateless plugin interfaces (`IMeasurementPlugin`, `IMathPlugin`, `IDecoderPlugin`) over `std::span<const float>`, `LogicSource`, and `SampleMetadata`. Float materialization happens on demand into a pre-allocated reusable `FloatScratchArena`.
  - `AnalysisSystem` may include `<systems/acquisition/acquisition_types.h>` (types only — never `acquisition_system.h`).
  - Mandatory plugin docs: `docs/user/plugins/{overview,basic_voltage,timing_edges,gpio_events}.md` and `docs/agent/plugins/{authoring-guide,basic_voltage,timing_edges,gpio_events}.md`.
  - Never run `git` or `gh` inside code tasks.
- **Stage gate:**
  - Gate 1: `scripts/lint.sh`, `scripts/build.sh debug`, `scripts/build.sh minimal` (proving zero plugins compile cleanly) pass.
  - Gate 2: `scripts/test.sh debug`, `minimal`, `dev-asan`, `dev-tsan` pass (all `AnalysisErrorCode` cases, golden fixtures, malformed/edge inputs).
  - Gate 3: Full Phase 1 integration test (`ConfigSystem` + `HardwareSystem` + `AcquisitionSystem` + `AnalysisSystem` end-to-end) + `scripts/bench.sh` pass.
  - Gate 4: **Pre-4A Pause** (`Hardware required: None (MockDriver / offline)`) → **Gate 4A** (cold-consumer Testing Sub-Agent runs `tests/stage_1_3_user_test.md` with a `tmp/sandbox/stage_1_3/` sandbox supporting both `--demo` and `--interactive` exploration — mixed-signal capture, viewport slicing/zoom, clipping/fault injection, and Tier-1 plugin execution — and audits Tier-1 user & agent plugin docs; no Gate-3 CI duplication) → **Gate 4B** (lead interactive exploration & sign-off closes Phase 1: PR `dev -> main` + `phase/1`).

### Task `1.3.1`
- **Goal:** Implement `AnalysisSystem`, stateless plugin interfaces, `FloatScratchArena`, and CMake `configure_file()`-generated two-level `PluginRegistry`.
- **Context:** `minimal` preset must build `AnalysisSystem` cleanly with `0` plugins registered and return `AnalysisErrorCode::PluginNotFound` (`404`) when queried for excluded plugins.
- **Inputs:** `1.2.4` (`acquisition_types.h`, `CaptureViewRef`).
- **Outputs:** `include/system/systems/analysis/{analysis_types.h,plugin_interfaces.h,analysis_system.h}`, `src/details/systems/analysis/{plugin_registry.h,plugin_registry.cpp,float_scratch.h}`, `src/systems/analysis/{analysis_system.cpp,CMakeLists.txt}`, `CMakeLists.txt` (register `ws-sys-analysis`), `tests/unit/analysis/analysis_system_test.cpp`.
- **Files touched:** `include/system/systems/analysis/analysis_types.h`, `include/system/systems/analysis/plugin_interfaces.h`, `include/system/systems/analysis/analysis_system.h`, `src/details/systems/analysis/plugin_registry.h`, `src/details/systems/analysis/plugin_registry.cpp`, `src/details/systems/analysis/float_scratch.h`, `src/systems/analysis/analysis_system.cpp`, `src/systems/analysis/CMakeLists.txt`, `CMakeLists.txt`, `tests/unit/analysis/analysis_system_test.cpp`.
- **Steps:**
  1. Define `analysis_types.h` (`PluginKind`, `PluginDescriptor`, `AnalyzeRequest`, `MeasurementResult`, `DecodedPacket`, `AnalyzeResult`, and all `AnalysisErrorCode` values) and `plugin_interfaces.h` (`IMeasurementPlugin`, `IMathPlugin`, `IDecoderPlugin`).
  2. Implement `FloatScratchArena` (on-demand `int16_t -> float` scaling via `ChannelScale`) and two-level `PluginRegistry` wired to `cmake/generate_plugin_registry.cmake`.
  3. Implement `AnalysisSystem` (`ws::ISystem`) executing plugins on its worker thread and handling `ListPlugins` / `RunAnalysis` plus hot-reload of `enabled_plugins`.
  4. Write Catch2 tests covering `PluginNotFound`, `PluginDisabled`, `InvalidPluginParams`, `MissingInputChannel`, `PluginExecutionFailed`, `QueueFull`, and `minimal` zero-plugin behavior.
- **Tests:** `scripts/test.sh debug && scripts/test.sh minimal && scripts/test.sh dev-asan && scripts/test.sh dev-tsan`.
- **Depends on:** `1.2.4`.
- **Handoff note:** Write `tmp/handoff/1.3.1.md` detailing exact plugin registration CMake options and `PluginDescriptor` parameter schema format.

### Task `1.3.2`
- **Goal:** Implement Tier-1 plugins (`basic_voltage`, `timing_edges`, `gpio_events`), commit deterministic golden `.bin`/`.json` fixtures, and verify under `debug` and `dev-asan`.
- **Context:** Runs in parallel with `1.3.3` (disjoint file surfaces). `timing_edges` must support 2-channel `delta_t_ns` phase/skew measurements; `gpio_events` must work over both `D0..D15` and analog `LogicSource`.
- **Inputs:** `1.3.1`.
- **Outputs:** `src/plugins/{basic_voltage.cpp,timing_edges.cpp,gpio_events.cpp,CMakeLists.txt}`, `tests/fixtures/{analog_sine_clipped,pwm_dual_ch,gpio_burst}.{bin,json}`, `tests/unit/analysis/tier1_plugins_test.cpp`.
- **Files touched:** `src/plugins/basic_voltage.cpp`, `src/plugins/timing_edges.cpp`, `src/plugins/gpio_events.cpp`, `src/plugins/CMakeLists.txt`, `tests/fixtures/analog_sine_clipped.bin`, `tests/fixtures/analog_sine_clipped.json`, `tests/fixtures/pwm_dual_ch.bin`, `tests/fixtures/pwm_dual_ch.json`, `tests/fixtures/gpio_burst.bin`, `tests/fixtures/gpio_burst.json`, `tests/unit/analysis/tier1_plugins_test.cpp`.
- **Steps:**
  1. Implement `basic_voltage` (`v_min`, `v_max`, `v_pp`, `v_mean`, `v_rms`, `clipped`), `timing_edges` (frequency, period, duty, rise/fall times, 2-ch `delta_t_ns`), and `gpio_events` (per-pin edge counts, pulse widths, RLE summary) behind `SCOPED_PLUGIN_*` CMake options.
  2. Commit compact golden `.bin`/`.json` fixtures under `tests/fixtures/`.
  3. Write `tier1_plugins_test.cpp` verifying nominal golden outputs within tolerance, empty/short/clipped inputs, invalid params, and disabled-plugin errors.
- **Tests:** `scripts/test.sh debug && scripts/test.sh minimal && scripts/test.sh dev-asan`.
- **Depends on:** `1.3.1`.
- **Handoff note:** Write `tmp/handoff/1.3.2.md` listing exact JSON param schemas and output field names for all three Tier-1 plugins.

### Task `1.3.3`
- **Goal:** Author clear, task-oriented Tier-1 plugin documentation for both human engineers (`docs/user/plugins/`) and AI agents (`docs/agent/plugins/`), plus `tests/stage_1_3_user_test.md`.
- **Context:** Runs in parallel with `1.3.2` (disjoint file surfaces). Human guides explain setup, parameters, wiring, and reading outputs without build internals; agent guides give compact param schemas, CLI examples, and expected JSON outputs.
- **Inputs:** `1.3.1`.
- **Outputs:** `docs/user/plugins/{overview,basic_voltage,timing_edges,gpio_events}.md`, `docs/agent/plugins/{authoring-guide,basic_voltage,timing_edges,gpio_events}.md`, `tests/stage_1_3_user_test.md`.
- **Files touched:** `docs/user/plugins/overview.md`, `docs/user/plugins/basic_voltage.md`, `docs/user/plugins/timing_edges.md`, `docs/user/plugins/gpio_events.md`, `docs/agent/plugins/authoring-guide.md`, `docs/agent/plugins/basic_voltage.md`, `docs/agent/plugins/timing_edges.md`, `docs/agent/plugins/gpio_events.md`, `tests/stage_1_3_user_test.md`.
- **Steps:**
  1. Write `docs/user/plugins/overview.md` (how to enable/disable plugins and add new ones) and individual user guides for `basic_voltage`, `timing_edges`, and `gpio_events`.
  2. Write `docs/agent/plugins/authoring-guide.md` (stateless contract, CMake option wiring, golden-fixture tests, mandatory dual-doc rule) and individual agent references for `basic_voltage`, `timing_edges`, and `gpio_events`.
  3. Write self-contained Gate-4 checklist `tests/stage_1_3_user_test.md` (no Gate-3 CI duplication) specifying a `tmp/sandbox/stage_1_3/` cold-consumer sandbox supporting both `--demo` and `--interactive` exploration (mixed-signal capture inspection, viewport slicing/zoom, clipping/fault injection, Tier-1 plugin execution, and formatted errors) plus a full Tier-1 user & agent plugin doc audit.
- **Tests:** Verify all relative links resolve and param/output names match `1.3.1`/`1.3.2` handoff contracts.
- **Depends on:** `1.3.1`.
- **Handoff note:** Write `tmp/handoff/1.3.3.md` confirming doc cross-links and any schema adjustments needed.

---

# Phase 2 — Transport Seams, App Wiring, CLI, Skills & Ops Docs

**Phase Goal:** Deliver the complete offline `scoped` daemon and `scope-cli` executable with all 4 Day-1 multi-mode transport seams, mandatory security guardrails, repo-local skills, and human/agent installation & remote-access guides.

## Stage 2.1 — Portable OS Shims & `TransportSystem` (`ApiDispatcher`, `AuthMiddleware`, Boost.Beast HTTP/HTTPS/WS/UDS)

- **Stage ID:** `2.1`
- **Goal:** Implement `src/details/platform/` portable Linux OS shims and `TransportSystem` (transport-agnostic `ApiDispatcher`, pluggable `AuthMiddleware`, binary `int16_t` WS codec, Boost.Beast HTTP/HTTPS/WS + `0660` UDS listeners, `portmap.sh` lifecycle, security & fuzz suite).
- **Delivers:** `ws-sys-transport`, `src/details/platform/`, `tests/security/transport_security_fuzz_test.cpp`, `tests/bench/ws_encode_bench.cpp`, golden wire fixtures for UI L1 tests, and `tests/stage_2_1_user_test.md`.
- **Depends on:** `1.3`.
- **Stage context:**
  - **Four Day-1 transport seams:** (1) Transport-agnostic `ApiDispatcher` handling `/api/v1/*` and `/ws/stream` identically across UDS, HTTP, HTTPS, and future `relay_client`; (2) `AuthMiddleware` + configurable `node_id` in `/api/v1/status` & `/api/v1/capabilities` (constant-time `SCOPED_API_TOKEN`, single-use 30 s `POST /api/v1/auth/ws-ticket` via OpenSSL CSPRNG, `allowed_cidrs`, `Host`/`Origin`, fail-closed `lan` startup rejecting non-loopback bind without token AND TLS/`behind_tls_proxy: true`); (3) WS ping/pong heartbeats (`15 s`/`30 s`) + `TransportClientDisconnected` event for `LeaseLock` grace timer; (4) `src/details/platform/` isolating Linux `eventfd`/signal wakeup, UDS `0660`, and runtime dir fallback.
  - **Preview mailbox:** Strict 1-slot drop-oldest binary preview mailbox per WS client so slow `ssh -L`/`-R` browsers never back-pressure acquisition.
  - **Raw export stream:** `GET /api/v1/captures/<id>/raw` streams `.bin`/`.json` strictly confined to `data_dir` and auth-checked.
  - **WS encode budget:** `<= 5 ms` target (`<= 10 ms` CI fail ceiling) for 4 analog + 16 digital 1,200-bin binary frame.
  - All `portmap.sh` tests isolate `PORTMAP_HOME` in `mktemp -d`; HTTP/WS tests bind `127.0.0.1:0`.
  - Never run `git` or `gh` inside code tasks.
- **Stage gate:**
  - Gate 1: `scripts/lint.sh`, `scripts/build.sh debug`, `scripts/build.sh minimal` clean.
  - Gate 2: `scripts/test.sh debug`, `minimal`, `dev-asan`, `dev-tsan` pass (all `TransportErrorCode` cases + full security & malformed JSON/binary WS fuzz corpus green).
  - Gate 3: `scripts/bench.sh` passes binary WS encode ceiling (`<= 10 ms`) + Clang 21 cross-compile passes.
  - Gate 4: **Pre-4A Pause** (`Hardware required: None (MockDriver / offline)`) → **Gate 4A** (Testing Sub-Agent executes `tests/stage_2_1_user_test.md` running real-wire checks against live HTTP/HTTPS/UDS sockets — `curl` + real WS client verifying binary `SCPF` frames, single-use `ws-ticket` replay `401`, and live `403 ForbiddenOrigin`/`ForbiddenCidr`; no Gate-3 CI duplication) → **Gate 4B** (lead sign-off).

### Task `2.1.1`
- **Goal:** Implement portable OS shims under `src/details/platform/` (`linux/`) and `TransportSystem` public types/headers.
- **Context:** Isolates POSIX signal -> `eventfd` wake pipe (never calling `CloseUnit` in a signal handler), UDS `0660` permissions, and fallback runtime socket directory (`/run/scoped/scoped.sock` → `$XDG_RUNTIME_DIR/scoped/scoped.sock` → `/tmp/scoped-<uid>/scoped.sock`).
- **Inputs:** `1.3.1`.
- **Outputs:** `src/details/platform/platform.h`, `src/details/platform/linux/platform_linux.cpp`, `include/system/systems/transport/{transport_types.h,transport_system.h}`, `tests/unit/transport/platform_test.cpp`.
- **Files touched:** `src/details/platform/platform.h`, `src/details/platform/linux/platform_linux.cpp`, `include/system/systems/transport/transport_types.h`, `include/system/systems/transport/transport_system.h`, `tests/unit/transport/platform_test.cpp`.
- **Steps:**
  1. Define `platform.h` interfaces (`SignalWakeup`, `resolve_default_uds_path`, `apply_uds_permissions_0660`, `default_node_id`) and Linux implementation in `platform_linux.cpp`.
  2. Define `transport_types.h` (`TransportMode`, `TransportEndpointInfo`, `ClientConnectionSummary`, and all `TransportErrorCode` values) and `transport_system.h`.
  3. Write Catch2 unit tests verifying signal-safe `eventfd` wakeup, fallback UDS path resolution, and `0660` socket permission setup in `mktemp -d`.
- **Tests:** `scripts/test.sh debug && scripts/test.sh dev-asan && scripts/test.sh dev-tsan`.
- **Depends on:** `1.3.1`.
- **Handoff note:** Write `tmp/handoff/2.1.1.md` documenting `SignalWakeup` wait/notify API for `app/main.cpp` and `TransportSystem`.

### Task `2.1.2`
- **Goal:** Implement transport-agnostic `ApiDispatcher`, pluggable `AuthMiddleware` (Bearer, `ws-ticket`, CIDR, `Host`/`Origin`, `lan` fail-closed validator), binary `int16_t` WS frame codec, golden wire fixture exporter, and WS encode benchmark.
- **Context:** Zero socket dependencies in `ApiDispatcher` or `AuthMiddleware` so unit tests exercise every route, auth edge, and binary frame deterministically. Export canonical golden JSON + binary WS fixtures into `tests/fixtures/wire/` for Phase 3 Vitest L1 contract tests. Emit canonical `ApiError` payloads with 3-level `severity: "recoverable" | "degraded" | "fatal"` (replacing `recoverable: boolean`) matching `schemas/common.schema.json`, and retain the accepted Phase-0/1 wire timestamp baseline (`timestamp_ns` `int64` nanoseconds).
- **Inputs:** `2.1.1`, `1.2.4`, `1.3.1`.
- **Outputs:** `src/details/systems/transport/{api_dispatcher.h,api_dispatcher.cpp,auth_middleware.h,auth_middleware.cpp,binary_ws_codec.h,binary_ws_codec.cpp}`, `tests/unit/transport/dispatcher_auth_codec_test.cpp`, `tests/bench/ws_encode_bench.cpp`, `tests/fixtures/wire/{status,capabilities,error_lock,envelope_frame}.{json,bin}`.
- **Files touched:** `src/details/systems/transport/api_dispatcher.h`, `src/details/systems/transport/api_dispatcher.cpp`, `src/details/systems/transport/auth_middleware.h`, `src/details/systems/transport/auth_middleware.cpp`, `src/details/systems/transport/binary_ws_codec.h`, `src/details/systems/transport/binary_ws_codec.cpp`, `tests/unit/transport/dispatcher_auth_codec_test.cpp`, `tests/bench/ws_encode_bench.cpp`, `tests/fixtures/wire/status.json`, `tests/fixtures/wire/capabilities.json`, `tests/fixtures/wire/error_lock.json`, `tests/fixtures/wire/envelope_frame.bin`.
- **Steps:**
  1. Implement `AuthMiddleware` (OpenSSL `CRYPTO_memcmp` Bearer check, single-use 30 s `ws-ticket` table, IPv4/IPv6 CIDR matcher, `Host`/`Origin` validator, and fail-closed `lan` config validator).
  2. Implement `ApiDispatcher` mapping `/api/v1/{status,capabilities,config,capture,captures/<id>/envelope,captures/<id>/raw,analyze,lock,lock/force-release,hardware/release,hardware/acquire,ui-config,auth/ws-ticket}` onto bus commands/events with `node_id`, correlation IDs, `timestamp_ns` (`int64` ns), and structured `ApiError` responses carrying `severity: "recoverable" | "degraded" | "fatal"` (no `recoverable` boolean).
  3. Implement `binary_ws_codec` (compact little-endian header + packed `int16_t` min/max analog + `uint16_t` digital envelopes), Catch2 unit tests, golden wire fixtures (`error_lock.json` asserting `severity: "recoverable"`), and `tests/bench/ws_encode_bench.cpp`.
- **Tests:** `scripts/test.sh debug && scripts/test.sh dev-asan && scripts/bench.sh`.
- **Depends on:** `2.1.1`.
- **Handoff note:** Write `tmp/handoff/2.1.2.md` documenting exact binary WS byte offsets and golden wire fixture paths for UI L1 contract tests.

### Task `2.1.3`
- **Goal:** Implement Boost.Asio + Boost.Beast HTTP/HTTPS (OpenSSL TLS), WebSocket `/ws/stream` (1-slot drop-oldest preview mailbox + ping/pong), `0660` UDS listener, static `ui/dist/` serving, `TransportSystem` bus wiring, security/fuzz suite, and `tests/stage_2_1_user_test.md`.
- **Context:** Must support both native OpenSSL TLS (`tls_enabled: true`) and `behind_tls_proxy: true` in `lan` mode, reject `relay_client` cleanly with `UnsupportedTransportMode` until post-MVP, and invoke `scripts/portmap.sh` claim/release cleanly when non-ephemeral ports are used.
- **Inputs:** `2.1.2`.
- **Outputs:** `src/details/systems/transport/{beast_server.h,beast_server.cpp,uds_server.h,uds_server.cpp}`, `src/systems/transport/{transport_system.cpp,CMakeLists.txt}`, `CMakeLists.txt` (register `ws-sys-transport`), `tests/security/transport_security_fuzz_test.cpp`, `tests/stage_2_1_user_test.md`.
- **Files touched:** `src/details/systems/transport/beast_server.h`, `src/details/systems/transport/beast_server.cpp`, `src/details/systems/transport/uds_server.h`, `src/details/systems/transport/uds_server.cpp`, `src/systems/transport/transport_system.cpp`, `src/systems/transport/CMakeLists.txt`, `CMakeLists.txt`, `tests/security/transport_security_fuzz_test.cpp`, `tests/stage_2_1_user_test.md`.
- **Steps:**
  1. Implement `BeastServer` (HTTP + optional OpenSSL TLS + WebSocket `/ws/stream` with 1-slot drop-oldest preview mailbox, ping/pong heartbeats, SPA `index.html` fallback, chunked `/raw` streaming) and `UdsServer` (`0660` UDS feeding the exact same `ApiDispatcher`).
  2. Implement `TransportSystem` (`ws::ISystem`) bridging bus events (`PreviewEnvelopeReady`, `AgentInspectionRecorded`, `LeaseChanged`, `HardwareStatusChanged`, `ConfigChanged`) onto `/ws/stream` and publishing `TransportClientDisconnected`.
  3. Write `tests/security/transport_security_fuzz_test.cpp` covering every security guardrail (`Host`/`Origin`, `allowed_cidrs`, `lan` fail-closed startup, Bearer/`ws-ticket` replay & expiry, `capture_id` traversal, body-size limit, malformed JSON & truncated binary WS corpus under ASan+UBSan) and self-contained `tests/stage_2_1_user_test.md` (no Gate-3 CI duplication) exercising live HTTP/HTTPS/UDS sockets via `curl` + a real WS client verifying binary `SCPF` frames, single-use `ws-ticket` replay `401`, and live `403 ForbiddenOrigin`/`ForbiddenCidr`.
- **Tests:** `scripts/test.sh debug && scripts/test.sh minimal && scripts/test.sh dev-asan && scripts/test.sh dev-tsan && scripts/bench.sh`.
- **Depends on:** `2.1.2`.
- **Handoff note:** Write `tmp/handoff/2.1.3.md` confirming TLS self-signed test cert generation helper and `TransportSystem` shutdown drain order.

---

## Stage 2.2 — C++23 4-Artifact App (`scoped`), `scope-cli`, Skills & User/Agent Ops Docs

- **Stage ID:** `2.2`
- **Goal:** Wire the 4-artifact C++23 `scoped` daemon, implement `scope-cli` (with remote SSH/LAN/profile support and `/raw` export), finalize Phase 2 API schemas, author repo-local skills, and deliver human & agent installation/CLI/remote-access guides.
- **Delivers:** `scoped` binary, `scope-cli` (+ `scope` symlink), full daemon+CLI integration suite, `.agents/skills/`, `docs/user/getting-started/`, `docs/user/operation/cli-guide.md`, `docs/agent/operation/`, and `tests/stage_2_2_user_test.md`.
- **Depends on:** `2.1`.
- **Stage context:**
  - **Settle first:** Backlog items 5–12 under [Tech Debt & Follow-Up Backlog](#tech-debt--follow-up-backlog) change wire contracts or defaults that `scope-cli`, the skills, and the guides build on. Agree their outcome with the lead before Task `2.2.1` finalizes the schemas.
  - **4-artifact & 3-root include isolation:** `app/main.cpp` (~15–30 lines) includes **only** `<user_api.h>` and compiles with strictly 3 include roots (`include/user/`, `<build>/generated/include/user/`, and `ws::error` only) — zero `include/system/`, `ws::config`, or `ws::bus` headers may resolve (enforced by CMake include scoping and `cmake/generate_user_types.cmake`). `src/app/app_api.cpp` wires the 5 systems in initialization order (`config` -> `hardware` -> `acquisition` -> `analysis` -> `transport`) and stops them in reverse order after message-loop drain.
  - **`scope-cli` connection precedence:** CLI flags (`--unix`, `--url`, `--token`, `--token-file`, `--profile`) > env vars (`SCOPED_UNIX`, `SCOPED_URL`, `SCOPED_TOKEN`) > `~/.config/scoped/cli.json` named profiles > default local UDS fallback chain. Compact JSON on stdout (`--pretty` optional); structured JSON error on stderr + non-zero exit.
  - All SSH reverse-tunnel documentation uses `scope-lab`'s reserved `portmap` port **`20700`** and `/run/scoped/scoped.sock`.
  - Never run `git` or `gh` inside code tasks.
- **Stage gate:**
  - Gate 1: `scripts/lint.sh`, `scripts/build.sh debug`, `scripts/build.sh minimal`, `scripts/generate_ui.sh` clean.
  - Gate 2: `scripts/test.sh debug`, `minimal`, `dev-asan`, `dev-tsan` pass.
  - Gate 3: `tests/integration/daemon_cli_e2e_test.cpp` passes end-to-end (real `scoped --driver mock` + `scope-cli` over UDS, loopback HTTP, reverse-forwarded socket/port simulation, LAN HTTPS+Bearer+CIDR, `request_id` idempotency, isolated `PORTMAP_HOME`) + Clang 21 cross-compile passes.
  - Gate 4: **Pre-4A Pause** (`Hardware required: None (MockDriver / offline)`) → **Gate 4A** (Testing Sub-Agent executes `tests/stage_2_2_user_test.md` following `docs/user/` & `docs/agent/` verbatim — real `ssh -R` tunnel walkthrough incl. killing tunnel mid-capture & recovering via `--request-id`, live `scope-cli export` raw `.bin`/`.json` inspection, and an isolated no-Docker tarball `--user` install run from outside the repo; no Gate-3 CI duplication) → **Gate 4B** (lead sign-off + mandatory **Library Lifecycle Review** [pin hygiene, branch-ref register, continued justification, workshop cleanliness] closes Phase 2: PR `dev -> main` + `phase/2`; version tags are on hold, see `docs/git_workflow.md` §5).

### Task `2.2.1`
- **Goal:** Implement the 4-artifact C++23 App layer for `scoped` (`include/user/user_api.h`, generated `user_types.h`, `src/app/app_api.cpp`, `app/main.cpp`) and finalize Phase 2 `schemas/*.schema.json` + `docs/api_projection.md`.
- **Context:** `app/main.cpp` parses minimal CLI flags (`--config`, `--driver`, `--profile`, `--node-id`) into `ws::AppConfig` (resolving default config/UI paths in order: `--config` → `./config/` → `~/.local/share/scope-lab/` → `/usr/local/share/scope-lab/`) and calls `app.start(...)`, waiting on the portable signal wakeup before `app.stop()`. The `scoped` executable target (`app/main.cpp`) must compile with strictly 3 include roots (`include/user/`, `<build>/generated/include/user/`, and `ws::error` only) and must not resolve `include/system/`, `ws::config`, or `ws::bus`. Update `docs/api_projection.md` and `schemas/` under the same-change rule (preserving `ApiError.severity: "recoverable" | "degraded" | "fatal"` instead of `recoverable: boolean`) so Phase 3 UI codegen consumes exact wire shapes.
- **Inputs:** `2.1.3`.
- **Outputs:** `include/user/user_api.h`, `src/app/app_api.cpp`, `app/main.cpp`, `CMakeLists.txt` (add `scoped` target + `user_types.h` dependency wiring), `schemas/{common,api,ws_events}.schema.json`, `docs/api_projection.md`.
- **Files touched:** `include/user/user_api.h`, `src/app/app_api.cpp`, `app/main.cpp`, `CMakeLists.txt`, `schemas/common.schema.json`, `schemas/api.schema.json`, `schemas/ws_events.schema.json`, `docs/api_projection.md`.
- **Steps:**
  1. Author `include/user/user_api.h` (`ws::App`, `AppErrorCode`, `AppStatus`, including generated `<user_types.h>`).
  2. Implement `src/app/app_api.cpp` (startup init order, bus wiring, reverse-order drain & stop, aggregated `AppStatus` from bus health events) and `app/main.cpp` (~15–30 lines, linked strictly against `scope_lab::user_headers` so `scoped` compiles with only 3 include roots — `include/user/`, `<build>/generated/include/user/`, and `ws::error` — and cannot resolve `include/system/`, `ws::config`, or `ws::bus`).
  3. Finalize `schemas/*.schema.json` and `docs/api_projection.md` matching every Phase 2 endpoint, error code, `ApiError.severity` (`"recoverable" | "degraded" | "fatal"`, replacing `recoverable: boolean`), `node_id`, `request_id`, `/ws/stream`, `/raw`, and `ws-ticket`.
- **Tests:** `scripts/build.sh debug && scripts/build.sh minimal && scripts/lint.sh && scripts/generate_ui.sh`.
- **Depends on:** `2.1.3`.
- **Handoff note:** Write `tmp/handoff/2.2.1.md` recording `scoped` CLI flags, exit codes, and `scripts/portmap.sh` startup wrapper usage.

### Task `2.2.2`
- **Goal:** Implement `scope-cli` (with `scope` alias, `--unix`/`--url`/`--token`/`--profile`, `SCOPED_*`, `~/.config/scoped/cli.json`, and all subcommands) and the full daemon+CLI integration test suite.
- **Context:** Runs in parallel with `2.2.3` (disjoint file surfaces). Supports HTTP, HTTPS (OpenSSL TLS + optional custom CA cert for LAN self-signed certs), and UDS. `export` streams via `GET /api/v1/captures/<id>/raw`.
- **Inputs:** `2.2.1`.
- **Outputs:** `cli/{CMakeLists.txt,main.cpp,cli_client.h,cli_client.cpp,cli_profile.h,cli_profile.cpp}`, `tests/integration/daemon_cli_e2e_test.cpp`.
- **Files touched:** `cli/CMakeLists.txt`, `cli/main.cpp`, `cli/cli_client.h`, `cli/cli_client.cpp`, `cli/cli_profile.h`, `cli/cli_profile.cpp`, `cli/cli_commands.{h,cpp}`, `cli/cli_error.h`, `tests/integration/daemon_cli_e2e_test.cpp`, `tests/unit/cli/cli_test.cpp`, `tests/support/`.
- **Steps:**
  1. Implement `cli_profile` (precedence: flags > `SCOPED_UNIX`/`SCOPED_URL`/`SCOPED_TOKEN` > `~/.config/scoped/cli.json` > default UDS fallback) and `cli_client` (Boost.Beast UDS/HTTP/HTTPS client with Bearer header).
  2. Implement all `scope-cli` subcommands (`status`, `capabilities`, `config [--check]`, `capture [--request-id]`, `analyze`, `slice`, `export`, `lock status|release-admin`, `hardware release|acquire`) and post-build `scope` symlink.
  3. Write `tests/integration/daemon_cli_e2e_test.cpp` launching real `scoped --driver mock` on ephemeral port + `mktemp -d` UDS/`data_dir`/`PORTMAP_HOME` and testing all subcommands across UDS, loopback HTTP, LAN HTTPS+Bearer+CIDR, `request_id` idempotency, and `lan` fail-closed refusal.
- **Tests:** `scripts/test.sh debug && scripts/test.sh dev-asan && scripts/test.sh dev-tsan`.
- **Depends on:** `2.2.1`.
- **Handoff note:** Write `tmp/handoff/2.2.2.md` listing exact `scope-cli` flags, `~/.config/scoped/cli.json` schema, and integration test CTest labels.

### Task `2.2.3`
- **Goal:** Author repo-local agent skills (`.agents/skills/`), end-user release packaging (`scripts/package_release.sh`, `scripts/install.sh`, `scripts/scoped.service`), clear human installation/CLI/remote-access guides (`docs/user/`), agent operation guides (`docs/agent/`), and `tests/stage_2_2_user_test.md`.
- **Context:** Runs in parallel with `2.2.2` (disjoint file surfaces). End-user release tarballs (`scope-lab-vX.Y.Z-linux-x86_64.tar.gz`) require zero Docker, zero Node.js, and zero `portmap`, and bundle `bin/{scoped,scope-cli,scope}`, `share/scope-lab/{config,ui,scoped.service,skills/scope-ops}`, and `install.sh` (`--user` / `--system` / `--cli-only`). Must include ready-to-use `~/.ssh/config` snippets (`RemoteForward` on `20700` & UDS, `ServerAliveInterval`, `ExitOnForwardFailure`) and LAN TLS + `SCOPED_API_TOKEN` + `allowed_cidrs` setup instructions.
- **Inputs:** `2.2.1`.
- **Outputs:** `.agents/skills/scope-ops/{SKILL.md,references/cli-spec.md,references/ssh-tunnels.md}`, `.agents/skills/scope-plugin-author/SKILL.md`, `scripts/{package_release.sh,install.sh,scoped.service}`, `docs/user/getting-started/{overview,installation,remote-access}.md`, `docs/user/operation/cli-guide.md`, `docs/agent/operation/{workflow,remote-connections}.md`, `tests/stage_2_2_user_test.md`.
- **Files touched:** `.agents/skills/scope-ops/SKILL.md`, `.agents/skills/scope-ops/references/cli-spec.md`, `.agents/skills/scope-ops/references/ssh-tunnels.md`, `.agents/skills/scope-plugin-author/SKILL.md`, `scripts/package_release.sh`, `scripts/install.sh`, `scripts/scoped.service`, `docs/user/getting-started/overview.md`, `docs/user/getting-started/installation.md`, `docs/user/getting-started/remote-access.md`, `docs/user/operation/cli-guide.md`, `docs/agent/operation/workflow.md`, `docs/agent/operation/remote-connections.md`, `tests/stage_2_2_user_test.md`, `tests/integration/install_test.sh`, `CMakePresets.json` (`release` preset).
- **Steps:**
  1. Author `.agents/skills/scope-ops/` (low-token workflow, `cli-spec.md`, `ssh-tunnels.md` with port `20700` & UDS snippets) and `.agents/skills/scope-plugin-author/SKILL.md`.
  2. Author `scripts/package_release.sh`, `scripts/install.sh` (`--user` / `--system` / `--cli-only`), and `scripts/scoped.service` (systemd unit) for standalone no-Docker end-user release tarballs.
  3. Author clear, step-by-step human guides in `docs/user/getting-started/{overview,installation,remote-access}.md` (covering no-Docker tarball install & `--cli-only` remote agent install) and `docs/user/operation/cli-guide.md`.
  4. Author concise agent guides in `docs/agent/operation/{workflow,remote-connections}.md` and write self-contained `tests/stage_2_2_user_test.md` (no Gate-3 CI duplication) covering a real `ssh -R` tunnel walkthrough (including killing the tunnel mid-capture and recovering via `--request-id`), live `scope-cli export` raw `.bin`/`.json` inspection, and an isolated no-Docker packaged tarball `--user` install executed from outside the repo (into `mktemp -d`).
- **Tests:** Verify all links, CLI flags, port `20700`, and env vars (`SCOPED_UNIX`, `SCOPED_URL`, `SCOPED_TOKEN`, `SCOPED_API_TOKEN`) match `docs/project_understanding.md` & `docs/services.md`.
- **Depends on:** `2.2.1`.
- **Handoff note:** Write `tmp/handoff/2.2.3.md` confirming skill paths and doc index updates.

---

# Phase 3 — Browser UI MVP (`ui/`) & Full `lan`/TLS Verification

**Design (approved by the lead, `2026-12-26`):** [`docs/ui-blueprints/scope-workspace/`](ui-blueprints/scope-workspace/scope-workspace-ui-blueprint.md) covers the shell, the live workspace, and saved captures. Where a task below describes another layout (side rail, bottom sheet, `control_rail`, separate capture view), the blueprint wins. Its section 7 lists API gaps to settle first.

**Phase Goal:** Deliver the 4-layer SolidJS + Tailwind v4 + `@tanstack/solid-virtual` browser UI served directly by `scoped`, verify all UI Always-Tested invariants and full `lan` HTTPS/Bearer/`ws-ticket` operation across Chromium & Firefox, and ship the Web UI & Troubleshooting user guides. *(Amended `2026-12-30`: `uPlot`, named in the task texts of Phases 0 and 3, was replaced by our own Canvas drawing and removed; numbers in `docs/worklog.md`, Stage 3.1.)*

## Stage 3.1 — Generated Wire Types, Transport Client, Projection Registry & App Shell

- **Stage ID:** `3.1`
- **Goal:** Generate readonly TS wire types from `schemas/`, build `ui/src/client/`, `ui/src/state/`, `ui/src/ui-kit/`, and `ui/src/shell/` (routing, auth modal, error display map, `config/ui.json` loader), and prove all L1 contract + L2 shell invariants.
- **Delivers:** Generated `ui/src/types/generated/`, transport client + binary `int16_t` WS decoder, SolidJS projection registry, app shell + routes + `ui-kit/`, Vitest L1–L2 suites, and `tests/stage_3_1_user_test.md`.
- **Depends on:** `2.2`.
- **Stage context:**
  - Strict 4-layer boundaries enforced by Biome: `views/` -> `state/`, `types/`, `ui-kit/`; `state/` -> `client/`, `types/`; `client/` -> `types/` only; `ui-kit/` -> `types/` only; `types/` -> nothing. `shell/` owns D22 orientation-aware macro layout & cross-class structural transitions (`1, 2, 3a, 3b, 4, 5`; `100dvh`, `env(safe-area-inset-*)`, `overscroll-behavior: contain`, `scrollbar-gutter: stable`, `scroll-padding`, short-height `<=500px` toolbar unsticking, and `320px` CSS reflow without 2D scrolling per WCAG 1.4.10); `views/` and `ui-kit/` adapt via `@container` + design tokens (zero raw viewport media queries or UA sniffing).
  - Snapshot-then-stream (D8): fetch `/api/v1/ui-config`, `/api/v1/status`, `/api/v1/capabilities`, `/api/v1/config` on load & reconnect, then open `/ws/stream`.
  - Conditional `lan` auth (D9): `401 Unauthorized` opens in-memory token prompt (never `localStorage`, never URL query strings); HTTP sends `Authorization: Bearer <token>`; `/ws/stream` requests a single-use 30 s ticket via `POST /api/v1/auth/ws-ticket`.
  - Pessimistic command tracking (D13): pending table keyed by `correlation_id`, terminal timeout + retry affordance, late responses logged & dropped.
  - `uPlot` CSS-token lesson: isolate Tailwind CSS custom-property reading into one thin helper in `ui/src/ui-kit/canvas_tokens.ts`.
  - Visual reference prerequisite (interactive lead + Main Agent pass before dispatching `3.1.2`): run `/ui-design-blueprint` to lock `docs/ui-blueprints/scope-workspace/` ahead of `3.1.2`.
  - Never run `git` or `gh` inside code tasks.
- **Stage gate:**
  - Gate 1: `scripts/generate_ui.sh` (zero drift), `scripts/lint_ui.sh`, `scripts/build_ui.sh` (`<= 250 KB` gzipped) clean.
  - Gate 2: `scripts/test_ui.sh` passes all L1 contract (consuming `tests/fixtures/wire/*`) and L2 shell/error/config/container-extreme/Tier-2-clamping tests (`vi.useFakeTimers()`).
  - Gate 3: `scoped --driver mock` serves built `ui/dist/` cleanly on `:20700` with SPA fallback and `/api/v1/ui-config`, plus shell min/max edge & narrow-banner verification across active D22 bounds (Class 1 `1600×900`/`2560×1080`, Class 2 `1280×720`/`1599×900`, Class 3a `900×640`/`1279×800`, Class 3b `640×900`/`899×900`/`1080×1920`, Class 4 `360×800`/`639×900` + `320px` reflow, Class 5 `800×480`/`1280×500`).
  - Gate 4: **Pre-4A Pause** (`Hardware required: None (MockDriver / offline)`) → **Gate 4A** (Testing Sub-Agent executes `tests/stage_3_1_user_test.md` without Gate-3 CI duplication) → **Gate 4B** (lead hands-on browser walkthrough across active D22 classes: kill `scoped` → persistent `Stale data — reconnecting...` banner wraps cleanly at `360px`/`<=500px` → restart `scoped` → automatic re-snapshot; `401` in-memory token modal + DevTools check confirming zero token in `localStorage` and `/ws/stream?ticket=`; live-edit `config/ui.json` for valid theme swap + unknown Tier-1 key degraded banner; `not-found` recovery; continuous shell resize/orientation transition check against `docs/ui-blueprints/` & sign-off).

### Task `3.1.1`
- **Goal:** Implement wire-type codegen output, `ui/src/client/` (REST + binary `int16_t` WS decoder + reconnect + `ws-ticket`), `ui/src/state/` (Solid projection registry, pending table, `config/ui.json` loader, error-display map), and Vitest L1 contract tests.
- **Context:** Consumes golden wire fixtures from `tests/fixtures/wire/` produced in `2.1.2`. Uses `ws-error-typescript` for `Result<T, E>` and exhaustive error display map with mandatory fallback arm, consuming `ApiError.severity: "recoverable" | "degraded" | "fatal"` (replacing `recoverable: boolean`). Retains the accepted Phase-0/1 baselines: generated TypeScript wire types stay at `ui/src/types/generated/` and wire timestamps remain `timestamp_ns` (`int64` nanoseconds).
- **Inputs:** `2.1.2` (`tests/fixtures/wire/*`), `2.2.1` (`schemas/*.schema.json`).
- **Outputs:** `ui/src/types/generated/*`, `ui/src/client/{http_client.ts,ws_client.ts,binary_frame_decoder.ts,index.ts}`, `ui/src/state/{projection_store.ts,pending_commands.ts,ui_config.ts,error_map.ts,index.ts}`, `ui/tests/contract/{client_ws.test.ts,projection_state.test.ts}`.
- **Files touched:** `ui/src/types/index.ts`, `ui/src/client/http_client.ts`, `ui/src/client/ws_client.ts`, `ui/src/client/binary_frame_decoder.ts`, `ui/src/client/index.ts`, `ui/src/state/projection_store.ts`, `ui/src/state/pending_commands.ts`, `ui/src/state/ui_config.ts`, `ui/src/state/error_map.ts`, `ui/src/state/index.ts`, `ui/tests/contract/client_ws.test.ts`, `ui/tests/contract/projection_state.test.ts`.
- **Steps:**
  1. Run `scripts/generate_ui.sh` to emit readonly TS types into `ui/src/types/generated/` (including `ApiError.severity: "recoverable" | "degraded" | "fatal"`) and re-export from `ui/src/types/index.ts`.
  2. Implement `ui/src/client/` (typed REST with `AbortSignal`, Bearer header, `ws-ticket` exchange, binary `int16_t` WS `DataView`/`TypedArray` decoder, exponential-backoff reconnect with jitter).
  3. Implement `ui/src/state/` (single projection registry, correlation-id pending table with terminal timeouts, `config/ui.json` Tier 1 degraded-banner + Tier 2 whitelisted `localStorage` reject-and-surface with viewport-safe clamping per D22 display class so saved desktop widths/density never break narrow splits or drop tap targets below `44×44px`, `ws-error-typescript` display map covering every backend error code + fallback and preserving 3-level `ApiError.severity`: `"recoverable" | "degraded" | "fatal"`).
  4. Write L1 Vitest contract tests covering golden binary WS decode, `ApiError.severity` mapping (`recoverable` / `degraded` / `fatal`), timeout -> terminal -> drop-late-response, disconnect -> stale -> reconnect -> re-snapshot, `401` -> in-memory token -> `ws-ticket`, config fail-loud, and viewport-safe Tier-2 clamping.
- **Tests:** `scripts/lint_ui.sh && scripts/test_ui.sh`.
- **Depends on:** `2.1.2`, `2.2.1`.
- **Handoff note:** Write `tmp/handoff/3.1.1.md` listing `ui/src/state/` public Solid accessor API for views.

### Task `3.1.2`
- **Goal:** Implement `ui/src/ui-kit/` (4-state wrapper, error banners/disclosures, theme switcher, Canvas CSS-token reader, auth modal) and `ui/src/shell/` (`@solidjs/router` routes `/`, `/captures/:id`, `not-found`, `fatal-error`), L2 shell tests, and `tests/stage_3_1_user_test.md`.
- **Context:** Serializes after `3.1.1`. Ensures zero blank screens (explicit `loading | empty | error | data`), 3-level `ApiError.severity` presentation (`"recoverable" | "degraded" | "fatal"`, replacing `recoverable: boolean`), Dark-first Light+Dark Tailwind v4 token swap, and WCAG 2.2 AA focus/keyboard accessibility.
- **Inputs:** `3.1.1`, `docs/ui-blueprints/scope-workspace/` (locked via lead + Main Agent `/ui-design-blueprint` pass ahead of `3.1.2`).
- **Outputs:** `ui/src/ui-kit/{four_state.tsx,error_banner.tsx,token_modal.tsx,canvas_tokens.ts,index.ts}`, `ui/src/shell/{app_shell.tsx,routes.tsx,bootstrap.tsx}`, `ui/tests/views/shell.test.tsx`, `tests/stage_3_1_user_test.md`.
- **Files touched:** `ui/src/ui-kit/four_state.tsx`, `ui/src/ui-kit/error_banner.tsx`, `ui/src/ui-kit/token_modal.tsx`, `ui/src/ui-kit/canvas_tokens.ts`, `ui/src/ui-kit/index.ts`, `ui/src/shell/app_shell.tsx`, `ui/src/shell/routes.tsx`, `ui/src/shell/bootstrap.tsx`, `ui/tests/views/shell.test.tsx`, `tests/stage_3_1_user_test.md`.
- **Steps:**
  1. Build `ui-kit/` pure presentational primitives using `@container` + design tokens (4-state renderer, `ApiError.severity`-mapped error banner for `"recoverable" | "degraded" | "fatal"` wrapping cleanly at `360px`/`<=500px` with internally scrollable copyable correlation detail disclosure, Dark/Light theme toggle, in-memory `lan` Bearer token modal with `overscroll-behavior: contain` and `>=44×44px` / `>=16px` controls, `canvas_tokens.ts` reading Tailwind CSS custom properties).
  2. Wire `app_shell.tsx` owning D22 orientation-aware macro layout & cross-class structural transitions (`1, 2, 3a, 3b, 4, 5`: persistent side rail ↔ overlay drawer ↔ `85dvh` bottom sheet, `100dvh`, `env(safe-area-inset-*)`, `scrollbar-gutter: stable`, `scroll-padding`, short-height `<=500px` unsticking, preserving route/overlay/focus across resizes & orientation flips; status header with `node_id` & transport pill, persistent WS stale banner, degraded-config banner, error boundary) and `@solidjs/router` routes (`/`, `/captures/:id`, `not-found`, `fatal-error`).
  3. Write L2 Vitest tests (`ui/tests/views/shell.test.tsx`) verifying all 4 states, unknown-code fallback, degraded banner, auth modal (never writing `localStorage`), and tight/wide container-extreme bounds, and write self-contained `tests/stage_3_1_user_test.md` (no Gate-3 CI duplication) specifying a hands-on browser Gate-4B walkthrough: kill `scoped` → verify persistent `Stale data — reconnecting...` banner wraps cleanly at `360px`/`<=500px` → restart `scoped` → verify automatic re-snapshot; trigger `401` in-memory token modal and confirm in DevTools that `localStorage` stores no token and `/ws/stream` uses `?ticket=`; live-edit `config/ui.json` (valid theme swap + unknown Tier-1 key degraded banner); verify `not-found` route recovery; and sweep continuous shell resize/orientation transitions against `docs/ui-blueprints/`.
- **Tests:** `scripts/lint_ui.sh && scripts/build_ui.sh && scripts/test_ui.sh`.
- **Depends on:** `3.1.1`.
- **Handoff note:** Write `tmp/handoff/3.1.2.md` documenting shell layout slots and `canvas_tokens.ts` palette keys for the waveform views.

---

## Stage 3.2 — Live Oscilloscope Workspace, Rulers, Agent View, E2E (`local` + `lan`/TLS) & UI Docs

- **Stage ID:** `3.2`
- **Goal:** Build the `/` live mixed-signal workspace and `/captures/:id` inspector (`uPlot` analog + D0–D15 digital canvas, rulers, Full Detail/Agent View ghost overlay, capabilities-driven controls, `Observe/Manual`, `Release USB`, `@tanstack/solid-virtual` Agent Activity Log), verify with Playwright L3 E2E across `local` and `lan`/TLS modes, and deliver Web UI & Troubleshooting guides.
- **Delivers:** Complete Phase 3 Browser UI in `ui/dist/`, Playwright L3 E2E suite (Chromium + Firefox), `docs/user/operation/{web-ui-guide,troubleshooting}.md`, and `tests/stage_3_2_user_test.md`.
- **Depends on:** `3.1`.
- **Stage context:**
  - Active D22 display classes & exact min/max bounds: **Class 2** (`1280×720` / `1599×900` landscape) `Primary`; **Class 1** (`1600×900` / `2560×1080` cap), **Class 3a** (`900×640` / `1279×800` landscape), **Class 3b** (`640×900` / `899×900` & `1080×1920` portrait/vertical), **Class 4** (`360×800` / `639×900` mobile portrait — observe/triage & capture-inspection parity, plus `320px` CSS reflow without 2D scrolling per WCAG 1.4.10), and **Class 5** (`800×480` / `1280×500` short-height landscape) `Supported`. Visual reference prerequisite (interactive lead + Main Agent pass before dispatching `3.2.1`): run `/ui-design-blueprint` to lock `docs/ui-blueprints/scope-workspace/`. All views adapt via `@container` + design tokens; coarse-pointer views enforce `>=44×44px` tap targets (`>=8px` spacing), `>=16px` inputs, zero hover-only actions, and single-pointer + keyboard alternatives for ruler drag and zoom/pan (WCAG 2.5.7).
  - High-FPS rendering coalesces incoming binary WS preview frames to `requestAnimationFrame` cadence (`<= 16.6 ms` frame budget); `uPlot` and D0–D15 HTML5 Canvas update imperatively outside Solid's DOM tree (with zero synchronous layout thrash during continuous window resizes/orientation changes) while controls/headers use fine-grained Solid signals.
  - Capabilities-driven rail renders only controls present in `/api/v1/capabilities` (disabled in `Observe`, pessimistic `PUT /api/v1/config` in `Manual`). Always display active probe attenuation (`1x`/`10x`/`100x`) clearly per analog channel.
  - `@tanstack/solid-virtual` virtualizes the bounded 1,000-entry Agent Activity Log.
  - Playwright E2E must verify both `local` (`http://127.0.0.1:<ephemeral>`) and `lan` (`https://127.0.0.1:<ephemeral>` with native OpenSSL self-signed cert + `SCOPED_API_TOKEN` + `ws-ticket` + `allowed_cidrs`) plus `behind_tls_proxy: true`, and execute the full **D22 Viewport Min/Max & Transition Matrix** across `/` and `/captures/:id`.
  - Never run `git` or `gh` inside code tasks.
- **Stage gate:**
  - Gate 1: `scripts/lint_ui.sh`, `scripts/build_ui.sh` (`<= 250 KB` gzipped) clean.
  - Gate 2: `scripts/test_ui.sh` (all L1–L2 Vitest suites incl. container-extreme layout & Tier-2 clamping checks pass).
  - Gate 3: `scripts/test_ui.sh e2e` passes on evergreen Chromium + Firefox (latency `< 100 ms` interaction, `< 2 s` first render, Light & Dark themes, `local` + `lan` HTTPS/Bearer/`ws-ticket`, live `scope-cli slice` ghost overlay, and full D22 Viewport Min/Max & Cross-Class Transition Matrix across `/` and `/captures/:id` with zero overflow or lost state).
  - Gate 4: **Pre-4A Pause** (`Hardware required: None (MockDriver / offline)`) → **Gate 4A** (Testing Sub-Agent executes `tests/stage_3_2_user_test.md` following `docs/user/operation/web-ui-guide.md` without Gate-3 CI duplication) → **Gate 4B** (lead hands-on verification in both Chromium and Firefox: full keyboard-only & WCAG 2.2 AA walkthrough [Tab order, visible focus, no traps, `prefers-reduced-motion`, Light & Dark contrast]; **explicit D22 min & max bound spot-checks against `docs/ui-blueprints/` plus live continuous resize & orientation-flip transitions across Classes `1, 2, 3a, 3b, 4, 5` on `/` and `/captures/:id`**; multi-actor live lock contention across two browser tabs + `scope-cli` incl. `409 ManualLockActive` & closing Tab 1 to trigger `ws_disconnect_grace_s` expiry; DevTools Slow 3G / simulated SSH latency backpressure UX under 30–60 FPS preview verifying responsive controls & ruler dragging; ruler drag + keyboard/tap nudging `T1`/`T2` & `V1`/`V2`, rapid paused wheel-zoom/pan `AbortController` cancellation without flicker, and error recovery UX for `CaptureTimeout`, `HardwareReleased`, and `/captures/bad-id` 404 + copyable `correlation_id`; plus mandatory **Library Lifecycle Review** [pin hygiene, branch-ref register, continued justification, workshop cleanliness] closes Phase 3: PR `dev -> main` + `phase/3` + `v0.2.0`).

### Task `3.2.1`
- **Goal:** Implement the `/` Live Oscilloscope Workspace (`uPlot` analog + D0–D15 canvas, rulers, Full Detail/Agent View ghost overlay, capabilities control rail, `Observe/Manual`, `Release USB`, `@tanstack/solid-virtual` Agent Activity Log) and `/captures/:id` inspector with L2 Vitest tests.
- **Context:** Wire real view components into `ui/src/shell/routes.tsx`. Local view state owns cursors (`T1`/`T2`, `V1`/`V2`), pan/zoom (debounced `AbortController` envelope fetch when paused), and `Full Detail / Agent View` toggle.
- **Inputs:** `3.1.2`, `docs/ui-blueprints/scope-workspace/` (locked via lead + Main Agent `/ui-design-blueprint` pass ahead of `3.2.1`).
- **Outputs:** `ui/src/views/workspace/{workspace_view.tsx,analog_canvas.tsx,digital_lanes_canvas.tsx,rulers_overlay.tsx,control_rail.tsx,activity_log.tsx}`, `ui/src/views/capture/capture_view.tsx`, `ui/src/shell/routes.tsx`, `ui/tests/views/workspace.test.tsx`.
- **Files touched:** `ui/src/views/workspace/workspace_view.tsx`, `ui/src/views/workspace/analog_canvas.tsx`, `ui/src/views/workspace/digital_lanes_canvas.tsx`, `ui/src/views/workspace/rulers_overlay.tsx`, `ui/src/views/workspace/control_rail.tsx`, `ui/src/views/workspace/activity_log.tsx`, `ui/src/views/capture/capture_view.tsx`, `ui/src/shell/routes.tsx`, `ui/tests/views/workspace.test.tsx`.
- **Steps:**
  1. Build `analog_canvas.tsx` (`uPlot` + probe-attenuation badges + Agent View ghost overlay, adapting cleanly via `@container` with batched resize handling), synchronized `digital_lanes_canvas.tsx` (D0–D15 `low/high/toggle` envelopes), and `rulers_overlay.tsx` (`T1`/`T2` `Δt`/`1/Δt` + `V1`/`V2` `ΔV`, including single-pointer tap & keyboard nudge alternatives per WCAG 2.5.7).
  2. Build `control_rail.tsx` (capabilities-driven, read-only in `Observe`, pessimistic submit in `Manual`, `Release/Acquire USB` & `Observe/Manual` header controls, morphing cleanly via `shell/` between side rail, overlay drawer, and `85dvh` bottom sheet with `>=44×44px` / `>=16px` touch parity) and `activity_log.tsx` (`@tanstack/solid-virtual` 1,000-entry ring buffer with click-to-focus).
  3. Build `capture_view.tsx` (`/captures/:id` deep-linkable inspector with on-demand `analyze`, zoom re-decimation, and `/raw` download link), connect in `routes.tsx`, and write L2 Vitest view/a11y/container-extreme tests (`workspace.test.tsx`).
- **Tests:** `scripts/lint_ui.sh && scripts/build_ui.sh && scripts/test_ui.sh`.
- **Depends on:** `3.1.2`.
- **Handoff note:** Write `tmp/handoff/3.2.1.md` recording `data-testid` / ARIA roles for Playwright E2E selectors and measured gzipped bundle size.

### Task `3.2.2`
- **Goal:** Implement the Playwright L3 E2E suite (Chromium + Firefox, `local` + `lan` HTTPS/token modes), author `docs/user/operation/{web-ui-guide,troubleshooting}.md`, and write `tests/stage_3_2_user_test.md`.
- **Context:** Serializes after `3.2.1`. Playwright launches real `scoped --driver mock` on ephemeral ports with `mktemp -d` `data_dir` and tests both `local` HTTP and `lan` HTTPS (`SCOPED_API_TOKEN` + self-signed cert + `ws-ticket`).
- **Inputs:** `3.2.1`, `2.2.2`.
- **Outputs:** `ui/tests/e2e/{local_workspace.spec.ts,lan_auth_tls.spec.ts,helpers.ts}`, `docs/user/operation/{web-ui-guide,troubleshooting}.md`, `tests/stage_3_2_user_test.md`.
- **Files touched:** `ui/tests/e2e/local_workspace.spec.ts`, `ui/tests/e2e/lan_auth_tls.spec.ts`, `ui/tests/e2e/helpers.ts`, `docs/user/operation/web-ui-guide.md`, `docs/user/operation/troubleshooting.md`, `tests/stage_3_2_user_test.md`.
- **Steps:**
  1. Write `local_workspace.spec.ts` verifying live `MockDriver` traces, Light & Dark theme contrast/zero overflow, rulers (drag + keyboard/tap), `Manual` lock blocking `scope-cli capture` (`409`), live `scope-cli slice` rendering the Agent View ghost overlay, WS disconnect -> stale -> reconnect, `/captures/:id` reload, `< 100 ms` / `< 2 s` budgets, and the full **D22 Viewport Min/Max & Transition Matrix** (min/max bounds: Class 1 `1600×900`/`2560×1080`, Class 2 `1280×720`/`1599×900`, Class 3a `900×640`/`1279×800`, Class 3b `640×900`/`899×900`/`1080×1920`, Class 4 `360×800`/`639×900` + `320px` CSS reflow, Class 5 `800×480`/`1280×500`; plus programmatic transition sweep `2560×1080 → 1600×900 → 1599×900 → 1280×720 → 1279×800 → 900×640 → 899×900 → 640×900 → 639×900 → 360×800` and landscape↔portrait flips `1080×1920 ↔ 1920×1080`, `800×480 ↔ 480×800` on `/` and `/captures/:id` preserving active rulers, overlay state, route, and focus with zero overflow or dead-zone errors).
  2. Write `lan_auth_tls.spec.ts` verifying `401` token modal -> in-memory token (assert `localStorage` has no token) -> `ws-ticket` live stream over HTTPS (including narrow `360px` auth modal reachability & focus trap).
  3. Author `docs/user/operation/web-ui-guide.md` and `docs/user/operation/troubleshooting.md`, plus self-contained `tests/stage_3_2_user_test.md` (with Core Scope-Lab Smoke and no Gate-3 CI duplication) covering: (a) full keyboard-only & WCAG 2.2 AA walkthrough (Tab order, visible focus, no traps, `prefers-reduced-motion`, Light & Dark contrast); (b) **D22 min & max bound visual-reference spot-checks (`docs/ui-blueprints/`) and live continuous resize & orientation-flip sweeps across Classes `1, 2, 3a, 3b, 4, 5` on `/` and `/captures/:id`**; (c) multi-actor live lock contention across two browser tabs + `scope-cli` (Tab 1 acquires `Manual`, Tab 2 shows read-only lock + countdown, CLI gets `409 ManualLockActive`, closing Tab 1 triggers `ws_disconnect_grace_s` expiry and unlocks Tab 2 & CLI); (d) slow-wire backpressure UX (DevTools Slow 3G / simulated SSH latency under live 30–60 FPS preview verifying the 1-slot drop-oldest mailbox keeps controls & ruler dragging responsive); (e) ruler drag + keyboard/tap nudging (`T1`/`T2`, `V1`/`V2`), rapid paused wheel-zoom/pan (`AbortController` cancellation without flicker), error recovery UX (`CaptureTimeout`, `HardwareReleased`, `/captures/bad-id` 404 + copyable `correlation_id`), and hands-on verification in both Chromium and Firefox.
- **Tests:** `scripts/test_ui.sh e2e && scripts/ci.sh deep`.
- **Depends on:** `3.2.1`.
- **Handoff note:** Write `tmp/handoff/3.2.2.md` recording Playwright pass times across Chromium & Firefox and bundle/latency metrics.

---

# Phase 4 — Hardware Bring-Up (`PicoDriver` on PicoScope 5444D MSO)

**Phase Goal:** Add the opt-in `PicoDriver` (`libps5000a`) for host-native physical PicoScope 5444D MSO operation, deliver the hardware/udev installation guide, and verify live analog + 16-pin MSO captures and PicoScope 7 USB handoff via host-native HIL.

## Stage 4.0 — Preparation: Trigger, Settings Profiles and Banners (no hardware)

- **Stage ID:** `4.0`
- **Goal:** Settle the backlog items that are due before `PicoDriver` (28–34), and let users keep their oscilloscope settings as profiles. Approved by the lead (`2027-01-02`), including the changes to the protected `hardware` and `acquisition` systems.
- **Delivers:** a live view that waits for its trigger correctly, only triggers that the device has, errors that name the refused field, a log line for each refused request, settings profiles in `scoped`, `scope-cli` and the page, banners above the plot, updated guides, `tests/stage_4_0_user_test.md`.
- **Depends on:** `3.2`.
- **Hardware required:** None (`MockDriver`).
- **Stage context — settings profiles:**
  - **Names.** `profile` already means the description of a device (`config/profiles/`, `profile_id`) and a connection of `scope-cli`. In the API and the code the new thing is a *settings profile*; the page just says "Profile".
  - **`Default`** is built in: channel A on, DC, 1x, ±10 V, triggering by itself, everything else as before. It cannot be changed or deleted.
  - **Use** applies a profile at once. **Save** applies the given settings, stores what the oscilloscope accepted, and makes that profile the active one; it either creates a new name or changes an existing profile, never both by accident. **Delete** of the active profile goes back to `Default`.
  - **The manual lock** covers use, save and delete, as it covers `PUT /api/v1/config`.
  - **`PUT /api/v1/config` leaves profiles alone.** The active profile then differs from the active settings, and the page says so.
  - **At the start** `scoped` applies the profile that was active last, as it was saved, before the API answers. A profile that the oscilloscope refuses, or a broken file, leads to `Default` and a message, never to a daemon that does not start.
  - `scoped` keeps the profiles in one file of its own, written atomically, so all browsers and agents share them.
- **Stage gate:** Gates 1–3 as in Stage `3.2`, then Gate 3.5, Gate 4A (Opus `high` and Opus `medium` side by side, to compare them) and Gate 4B. The phase gate stays with Stage `4.1`.

| Task | Content | Files |
|---|---|---|
| `4.0.1` | Backlog 33: the live view waits for the automatic trigger time as well, and Stop ends a waiting picture at once | `acquisition`, `hardware` |
| `4.0.2` | Backlog 28, 29, 30: no EXT trigger on the 5444D MSO, which has no such input; longest automatic trigger time in the capabilities; optional `field_path` in `ApiError` | `hardware`, `transport`, `schemas/` |
| `4.0.3` | Backlog 34: banners between the readings and the plot | `ui/` |
| `4.0.4` | Backlog 31: log refused requests. Backlog 32: settings profiles in `scoped` and `scope-cli` | `config`, `transport`, `app`, `cli/`, `schemas/` |
| `4.0.5` | Profiles in HW Config; the page uses the new limits and `field_path` | `ui/` |
| `4.0.6` | Review of `4.0.1`–`4.0.2`: an abort is never lost, and the memory of a capture stays taken until the driver is done | `hardware`, `acquisition` |
| `4.0.7` | Review of `4.0.4`: one correlation ID per request, a log without a reader, profiles and the disk | `config`, `transport`, `app`, `cli/` |
| `4.0.8` | Review of `4.0.5` and `4.0.7`: late answers, lost messages, old marks, focus | `ui/` |
| `4.0.9` | User test: **Stop** without a picture, buttons of banners on phones, the profile list and `Escape`, a form that stays in place | `ui/` |
| `4.0.10` | User test: "Restart needed" and a broken profile file are shown while they are true | `config`, `transport`, `schemas/`, `cli/`, `ui/` |
| `4.0.11` | Gate 4B: the plot keeps its size when Discard and Apply come and go | `ui/` |

## Stage 4.1 — `PicoDriver`, Hardware Setup Guide & HIL

- **Stage ID:** `4.1`
- **Goal:** Measure with the real PicoScope 5444D MSO: start without it, find it on **Acquire USB**, capture analog and digital channels, and say plainly what is missing. Approved by the lead (`2027-01-03`), including the changes to the protected `hardware` system.
- **Delivers:** `PicoDriver`, tested against a fake Pico library in every build; `scripts/99-picoscope.rules`, `docs/user/getting-started/hardware-picoscope.md`, `tests/hil/phase4_hil_test.md`, and `tests/stage_4_1_user_test.md`.
- **Depends on:** `4.0`.
- **Stage context:**
  - **The library is loaded when it is needed** (lead decision, `2027-01-03`). `scoped` opens `libps5000a.so` with `dlopen` instead of linking it. The same program from the container then runs with and without the Pico software, no build needs `/opt/picoscope`, and the driver is compiled and tested everywhere. This replaces the host-native build with `SYSTEM` includes and `RPATH`.
  - **Own declarations.** The project declares the few functions and values it uses. A check compares them with the headers of an installed SDK.
  - **Starting without an oscilloscope.** `scoped` starts in the state `disconnected`. Settings and profiles can be read, changed and saved against the description of the device; **Acquire USB** connects and applies them. Losing the oscilloscope leads to the same state.
  - **Power.** Without the power adapter the 5444D MSO has only channels A and B and the digital inputs. C and D are switched off then, and the page and `scope-cli` say why.
  - **Trigger level.** `trigger.threshold_v` is the voltage at the probe tip (lead decision, `2026-12-26`): divide it by the probe attenuation of the source channel. A level outside the range is refused with its `field_path` (backlog 37).
  - **Only the thread of `HardwareWorker` calls the library.** The guide does not promise thread safety, so `abort_capture()` sets a flag, and the capture loop calls `ps5000aStop`.
  - No dynamic allocation while capturing: the library writes into the buffers of the caller.
  - Choosing another profile also asks first when the applied settings differ from the active profile (lead decision, `2027-01-02`).
  - Gate 4A: Opus `high` and Opus `medium` side by side for every stage with a user interface (lead decision, `2027-01-02`).
  - **Equipment of the lead:** power adapter, USB 3 port, 4 analog probes, one set of digital leads, an STM32 board. An ESP32 is ordered.
  - Never run `git` or `gh` inside code tasks.

| Task | Content | Files |
|---|---|---|
| `4.1.3` | Question before loading another profile; the columns of HW Config are packed without gaps (lead, `2027-01-03`) | `ui/` |
| `4.1.4` | Start without an oscilloscope, a lost oscilloscope, refused trigger levels, corrected values of the 5444D MSO | `hardware`, `config`, `schemas/`, `ui/` |
| `4.1.1` | `PicoDriver` and the fake library | `hardware`, `app` |
| `4.1.5` | The page and `scope-cli` say that the power adapter is missing | `transport`, `schemas/`, `cli/`, `ui/` |
| `4.1.2` | Setup guide, udev rule, HIL and user test plans | `docs/`, `scripts/`, `tests/` |

- **Stage gate:**
  - Gate 1: `scripts/build.sh debug`/`minimal` + `scripts/lint.sh` pass with zero warnings; the declarations match the installed SDK headers.
  - Gate 2: Offline `scripts/test.sh debug`, `minimal`, `dev-asan`, `dev-tsan` remain green.
  - Gate 3: Offline `scripts/ci.sh deep` remains green (regression proof that `PicoDriver` adds zero offline regressions).
  - Gate 4: **Pre-4A Token & Hardware-Setup Pause (`Hardware required: YES` — mandatory Hardware Pre-Flight Setup Checklist: host-native `/opt/picoscope/lib/libps5000a.so` present, `lsusb | grep -i 0ce9` detects PicoScope 5444D MSO, PicoScope 7 and any prior `scoped` process closed, stage-specific probe/MSO leads wired with verified `1x`/`10x` attenuation switch positions, safe electrical voltage limits `±20 V` analog / `0–5 V` digital & common ground verified, and explicit `[Human / Gate 4B]` boundary declared)** → **Gate 4A** (Testing Sub-Agent executes all `[Gate 4A -> 4B]` items across the 9 HIL checks via `tests/stage_4_1_user_test.md` & `tests/hil/phase4_hil_test.md`: [1] `[Gate 4A -> 4B]` capabilities `"5444DMSO"` / `profile_matched: true` / 4 FlexRes + 16 MSO + AWG via `hardware-picoscope.md`, [2] `[Gate 4A -> 4B]` 8/12/16-bit FlexRes probe-cal/AWG capture (`basic_voltage` + `timing_edges` accuracy), [3] `[Gate 4A -> 4B]` 16-pin MSO (`PORT0`/`PORT1`) loopback/GPIO capture & threshold switching, [7] `[Gate 4A -> 4B]` unreachable-trigger `ps5000aStop` watchdog abort (`504 CaptureTimeout`) + clean subsequent capture, [8] `[Gate 4A -> 4B]` real analog clipping (`clipped: true` in CLI stats + visible UI clip indicator); no Gate-3 CI duplication) → **Gate 4B** (lead executes all `[Human / Gate 4B]` checks: [4] physical `1x`/`10x` probe attenuation toggle & UI badge scaling, [5] PicoScope 7 USB handoff (`release` -> PicoScope 7 -> `acquire` without restart), [6] physical USB unplug/replug `DeviceNotFound` -> `acquire` recovery, [9] live USB preview + `scope-cli capture`/`slice` smooth pause/resume & accurate ghost overlays; plus mandatory **Library Lifecycle Review** [pin hygiene, branch-ref register, continued justification, workshop cleanliness] signs off Phase 4: PR `dev -> main` + `phase/4` + `v0.3.0`).

### Task `4.1.1`
- **Goal:** Implement `PicoDriver` (`IOscilloscope` over `libps5000a`) and wire it into `HardwareSystem`.
- **Context:** FlexRes 8/12/14/15/16 bit, 4 analog channels, 16 digital channels (`PORT0`/`PORT1`), limits from the connected device, USB handoff with `OpenUnit`/`CloseUnit`, samples straight into the buffers of the caller.
- **Inputs:** `1.1.3`, `1.2.1`, `2.2.1`, `4.1.4`.
- **Files touched:** `src/details/systems/hardware/pico_*.{h,cpp}`, `src/systems/hardware/`, `cmake/Dependencies.cmake`, `CMakePresets.json`, `tests/unit/hardware/pico_*`.
- **Steps:**
  1. A table of the functions in use, filled by `dlopen`/`dlsym`, or by a test.
  2. `PicoDriver` on that table: open with and without power adapter, limits, channels, ports, trigger, timebase, capture, abort, unplugging, close.
  3. Tests against a fake library: unplugged while waiting, missing power, a trigger that never comes, a library that is missing or too old, every error code mapped.
  4. Compare the own declarations with the SDK headers.
- **Tests:** `debug`, `minimal`, `dev-asan`, `dev-tsan`.
- **Depends on:** `4.1.4`.

### Task `4.1.2`
- **Goal:** Author host-native PicoScope installation/udev docs (`docs/user/getting-started/hardware-picoscope.md`, `scripts/99-picoscope.rules`), `tests/hil/phase4_hil_test.md`, and `tests/stage_4_1_user_test.md`.
- **Context:** Runs in parallel with `4.1.1` (disjoint file surfaces). Must explicitly include the full Hardware Pre-Flight Setup Checklist (host-native `/opt/picoscope/lib/libps5000a.so`, `lsusb | grep -i 0ce9`, PicoScope 7 & prior `scoped` closed, stage-specific probe/MSO wiring & attenuation positions, safe electrical voltage limits `±20 V` analog / `0–5 V` digital & common ground, explicit `[Human / Gate 4B]` boundary) and clear `[Gate 4A -> 4B]` vs `[Human / Gate 4B]` tags.
- **Inputs:** `2.2.3`, `3.2.2`.
- **Outputs:** `scripts/99-picoscope.rules`, `docs/user/getting-started/hardware-picoscope.md`, `tests/hil/phase4_hil_test.md`, `tests/stage_4_1_user_test.md`.
- **Files touched:** `scripts/99-picoscope.rules`, `docs/user/getting-started/hardware-picoscope.md`, `tests/hil/phase4_hil_test.md`, `tests/stage_4_1_user_test.md`.
- **Steps:**
  1. Author `scripts/99-picoscope.rules` (VID `0ce9`, group `plugdev`/`scoped`, mode `0660`) and clear step-by-step `docs/user/getting-started/hardware-picoscope.md` (installing `/opt/picoscope`, installing udev rule, starting `scoped --driver pico`, PicoScope 7 USB handoff, referencing PicoScope 5000A Programmer's Guide in `$WS_ROOT/ws-docs/`).
  2. Author `tests/hil/phase4_hil_test.md` and `tests/stage_4_1_user_test.md` (no Gate-3 CI duplication) with copy-paste setup, electrical safety checks (`±20 V` analog / `0–5 V` digital & common ground), and all **9 HIL checks**:
     1. `[Gate 4A -> 4B]` capabilities `"5444DMSO"` / `profile_matched: true` / 4 FlexRes + 16 MSO + AWG via `hardware-picoscope.md`
     2. `[Gate 4A -> 4B]` 8/12/16-bit FlexRes probe-cal/AWG capture (`basic_voltage` + `timing_edges` accuracy)
     3. `[Gate 4A -> 4B]` 16-pin MSO (`PORT0`/`PORT1`) loopback/GPIO capture & threshold switching
     4. `[Human / Gate 4B]` physical `1x`/`10x` probe attenuation toggle & UI badge scaling
     5. `[Human / Gate 4B]` PicoScope 7 USB handoff (`release` -> PicoScope 7 -> `acquire` without restart)
     6. `[Human / Gate 4B]` physical USB unplug/replug `DeviceNotFound` -> `acquire` recovery
     7. `[Gate 4A -> 4B]` unreachable-trigger `ps5000aStop` watchdog abort (`504 CaptureTimeout`) + clean subsequent capture
     8. `[Gate 4A -> 4B]` real analog clipping (`clipped: true` in CLI stats + visible UI clip indicator)
     9. `[Human / Gate 4B]` live USB preview + `scope-cli capture`/`slice` smooth pause/resume & accurate ghost overlays
- **Tests:** Verify all commands, paths, error codes, Hardware Pre-Flight Setup Checklist items, and all 9 HIL checks match `docs/project_understanding.md` and `docs/api_projection.md`.
- **Depends on:** `3.2.2`.
- **Handoff note:** Write `tmp/handoff/4.1.2.md` confirming Pre-4A bench-wiring prompt summary for Stage 4.1.

---

# Phase 5 — Tier 1.5 Embedded Protocol Plugins & UI Annotations

**Phase Goal:** Deliver the embedded protocol decode pack (`diff_channel`, `decode_uart`, `decode_spi`, `decode_can`) operating over `LogicSource`, paired with committed golden fixtures, per-plugin user & agent guides, and time-aligned protocol overlays + searchable virtualized decode table in the Browser UI (`v1.0.0`).

## Stage 5.1 — Tier-1.5 Plugins (`diff_channel`, `decode_uart`, `decode_spi`, `decode_can`), Fixtures & Dual Plugin Docs

- **Stage ID:** `5.1`
- **Goal:** Implement `diff_channel` (`IMathPlugin`) and `decode_uart`, `decode_spi`, `decode_can` (`IDecoderPlugin` over `LogicSource`), commit golden fixtures + ASan/UBSan corrupted-bitstream tests, and deliver all 4 user & agent plugin guides.
- **Delivers:** 4 Tier-1.5 plugins behind `SCOPED_PLUGIN_*` CMake options, golden `.bin`/`.json` fixtures, `tests/unit/analysis/tier15_plugins_test.cpp`, 4 user guides (`docs/user/plugins/`), 4 agent guides (`docs/agent/plugins/`), and `tests/stage_5_1_user_test.md`.
- **Depends on:** `4.1`.
- **Stage context:**
  - All 4 plugins are stateless pure functions registered via CMake `option(SCOPED_PLUGIN_<NAME> ... ON)` + `configure_file()` (all `OFF` in `minimal` preset).
  - Decoders consume `LogicSource` so they decode seamlessly from hardware MSO `D0..D15` pins OR analog/`diff_channel` + software Schmitt thresholds `(v_low, v_high)` (essential for CAN_H − CAN_L differential decoding).
  - Respect `max_decoded_frames_per_call` (`10000` default) so noisy signals cannot blow response size.
  - Mandatory dual docs: `docs/user/plugins/{diff_channel,decode_uart,decode_spi,decode_can}.md` and `docs/agent/plugins/{diff_channel,decode_uart,decode_spi,decode_can}.md`.
  - Never run `git` or `gh` inside code tasks.
- **Stage gate:**
  - Gate 1: `scripts/lint.sh`, `scripts/build.sh debug`, `scripts/build.sh minimal` clean.
  - Gate 2: `scripts/test.sh debug`, `minimal`, `dev-asan` (incl. corrupted UART/SPI/CAN bitstream fuzz corpus), `dev-tsan` pass.
  - Gate 3: `scope-cli analyze` end-to-end integration test against golden fixtures passes for all 4 plugins.
  - Gate 4: **Pre-4A Pause** (`Hardware required: None (MockDriver / golden fixtures)` — optional live target board check only if lead chooses) → **Gate 4A** (Testing Sub-Agent executes `tests/stage_5_1_user_test.md` & audits all 8 Tier-1.5 user/agent plugin docs) → **Gate 4B** (lead sign-off).

### Task `5.1.1`
- **Goal:** Implement `diff_channel`, `decode_uart`, `decode_spi`, and `decode_can` plugins, commit golden `.bin`/`.json` fixtures, and add unit + ASan/UBSan malformed-bitstream tests.
- **Context:** Runs in parallel with `5.1.2` (disjoint file surfaces). `decode_can` supports CAN 2.0A/B IDs, DLC, payload bytes, bit-stuffing, ACK, and CRC error flags over `LogicSource` (including `diff_channel`).
- **Inputs:** `1.3.1`, `1.2.1` (`LogicSource`).
- **Outputs:** `src/plugins/{diff_channel.cpp,decode_uart.cpp,decode_spi.cpp,decode_can.cpp}`, `src/plugins/CMakeLists.txt`, `tests/fixtures/{diff_signal,uart_115200,spi_mode0,can_20a}.{bin,json}`, `tests/unit/analysis/tier15_plugins_test.cpp`.
- **Files touched:** `src/plugins/diff_channel.cpp`, `src/plugins/decode_uart.cpp`, `src/plugins/decode_spi.cpp`, `src/plugins/decode_can.cpp`, `src/plugins/CMakeLists.txt`, `tests/fixtures/diff_signal.bin`, `tests/fixtures/diff_signal.json`, `tests/fixtures/uart_115200.bin`, `tests/fixtures/uart_115200.json`, `tests/fixtures/spi_mode0.bin`, `tests/fixtures/spi_mode0.json`, `tests/fixtures/can_20a.bin`, `tests/fixtures/can_20a.json`, `tests/unit/analysis/tier15_plugins_test.cpp`.
- **Steps:**
  1. Implement `diff_channel` (`IMathPlugin`), `decode_uart` (baud, data/parity/stop bits, framing/parity errors), `decode_spi` (CS/CLK/MOSI/MISO modes 0–3, word width), and `decode_can` (CAN 2.0A/B, bit-stuffing, CRC/ACK flags) enforcing `max_decoded_frames_per_call`.
  2. Wire all 4 into `src/plugins/CMakeLists.txt` (`SCOPED_PLUGIN_*` options, disabled in `minimal`).
  3. Commit golden `.bin`/`.json` fixtures and write `tier15_plugins_test.cpp` verifying nominal MSO + analog-Schmitt + `diff_channel` decodes, error flags, truncation cap, and ASan/UBSan corrupted-bitstream corpus.
- **Tests:** `scripts/test.sh debug && scripts/test.sh minimal && scripts/test.sh dev-asan && scripts/test.sh dev-tsan`.
- **Depends on:** `4.1.1`.
- **Handoff note:** Write `tmp/handoff/5.1.1.md` documenting exact `DecodedPacket` JSON schema fields for Stage 5.2 UI overlays.

### Task `5.1.2`
- **Goal:** Author all Tier-1.5 human plugin guides (`docs/user/plugins/`) and AI agent plugin references (`docs/agent/plugins/`), plus `tests/stage_5_1_user_test.md`.
- **Context:** Runs in parallel with `5.1.1` (disjoint file surfaces).
- **Inputs:** `1.3.3`.
- **Outputs:** `docs/user/plugins/{diff_channel,decode_uart,decode_spi,decode_can}.md`, `docs/agent/plugins/{diff_channel,decode_uart,decode_spi,decode_can}.md`, `tests/stage_5_1_user_test.md`.
- **Files touched:** `docs/user/plugins/diff_channel.md`, `docs/user/plugins/decode_uart.md`, `docs/user/plugins/decode_spi.md`, `docs/user/plugins/decode_can.md`, `docs/agent/plugins/diff_channel.md`, `docs/agent/plugins/decode_uart.md`, `docs/agent/plugins/decode_spi.md`, `docs/agent/plugins/decode_can.md`, `tests/stage_5_1_user_test.md`.
- **Steps:**
  1. Author clear human guides for `diff_channel`, `decode_uart`, `decode_spi`, and `decode_can` (wiring MSO pins or differential probes, configuring parameters, interpreting errors).
  2. Author concise agent references with exact JSON param schemas, `scope-cli analyze` examples, and output fields.
  3. Author self-contained `tests/stage_5_1_user_test.md` (no Gate-3 CI duplication — live `scope-cli analyze` decode checks over golden fixtures, corrupted-bitstream error inspection, and full Tier-1.5 dual plugin doc audit).
- **Tests:** Verify all relative links and param/output schemas match `5.1.1` handoff.
- **Depends on:** `4.1.2`.
- **Handoff note:** Write `tmp/handoff/5.1.2.md` confirming doc index consistency.

---

## Stage 5.2 — Browser UI Protocol Overlays, Virtualized Decode Table & v1.0 Closure

- **Stage ID:** `5.2`
- **Goal:** Render time-aligned UART/SPI/CAN protocol frame overlays synchronized with the analog/digital canvas and a searchable `@tanstack/solid-virtual` decode table in `ui/`, update Web UI & CLI docs, and close `v1.0.0`.
- **Delivers:** Protocol annotation overlay + virtualized decode table in `ui/`, Vitest L2 + Playwright L3 E2E protocol tests, updated `docs/user/operation/{web-ui-guide,cli-guide}.md`, and `tests/stage_5_2_user_test.md`.
- **Depends on:** `5.1`.
- **Stage context:**
  - Protocol overlays share the exact time axis `[t_start_ns, t_end_ns]` with the analog traces and the digital lanes; clicking any row in the `@tanstack/solid-virtual` decode table centers/highlights that packet on the waveform canvas.
  - Active D22 display classes & exact min/max bounds: **Class 2** (`1280×720`/`1599×900`) `Primary`; **Class 1** (`1600×900`/`2560×1080` cap), **Class 3a** (`900×640`/`1279×800`), **Class 3b** (`640×900`/`899×900`/`1080×1920`), **Class 4** (`360×800`/`639×900` + `320px` reflow), and **Class 5** (`800×480`/`1280×500`) `Supported`, plus programmatic cross-class transition sweep (`2560×1080 → … → 360×800` and `1080×1920 ↔ 1920×1080`, `800×480 ↔ 480×800`). Visual reference prerequisite (interactive lead + Main Agent pass before dispatching `5.2.1`): run `/ui-design-blueprint` to update/lock `docs/ui-blueprints/protocol-overlays/`. `decode_table.tsx` adapts via `@container` (reflowing to stacked/compact decode rows on Class 4 with zero horizontal scroll).
  - Maintain `<= 250 KB` initial gzipped JS bundle ceiling and `<= 16.6 ms` frame budget with 10,000 decoded packets loaded.
  - Never run `git` or `gh` inside code tasks.
- **Stage gate:**
  - Gate 1: `scripts/generate_ui.sh`, `scripts/lint_ui.sh`, `scripts/build_ui.sh` (`<= 250 KB` gzipped) clean.
  - Gate 2: `scripts/test_ui.sh` passes all L1–L2 tests (including 10,000-row virtualized decode table and container-extreme layout checks).
  - Gate 3: `scripts/ci.sh deep` (all C++ presets, benchmarks, Clang 21, and Playwright Chromium + Firefox protocol E2E + D22 Viewport Min/Max & Transition Matrix on `/` & `/captures/:id`) passes.
  - Gate 4: **Pre-4A Pause** (`Hardware required: None for golden/MockDriver pass; optional YES with full Hardware Pre-Flight Setup Checklist [host-native /opt/picoscope/lib/libps5000a.so, lsusb | grep -i 0ce9, PicoScope 7 & prior scoped closed, MCU/differential probe & MSO wiring + attenuation positions, safe ±20 V analog / 0–5 V digital limits & common ground, explicit [Human / Gate 4B] boundary] if lead wants live MCU UART/SPI/CAN hardware pass`) → **Gate 4A** (Testing Sub-Agent executes `tests/stage_5_2_user_test.md` incl. 10,000-packet virtualized decode table scroll/search/filter + click-to-jump canvas alignment, corrupted UART framing / CAN CRC error visual check in Dark & Light themes, D22 min/max edge & continuous resize/orientation sweeps across Classes `1, 2, 3a, 3b, 4, 5`, and Core Scope-Lab Smoke carry-forward; no Gate-3 CI duplication) → **Gate 4B** (lead hands-on browser verification incl. D22 min/max visual fidelity & dynamic transition feel + optional `[Human / Gate 4B — Optional Bench]` real MCU/differential `diff_channel` bus wiring pass + mandatory **Library Lifecycle Review** [pin hygiene, branch-ref register, continued justification, workshop cleanliness] closes Phase 5: PR `dev -> main` + `phase/5` + `v1.0.0`).

### Task `5.2.1`
- **Goal:** Implement time-aligned protocol annotation overlays and searchable `@tanstack/solid-virtual` decode table in `ui/`, plus Vitest L2 and Playwright L3 protocol E2E tests.
- **Context:** Consumes `DecodedPacket` from `POST /api/v1/analyze` via `ui/src/state/` projection store (never fetching directly from views).
- **Inputs:** `5.1.1`, `3.2.2`, `docs/ui-blueprints/protocol-overlays/` (locked via lead + Main Agent `/ui-design-blueprint` pass ahead of `5.2.1`).
- **Outputs:** `ui/src/views/workspace/{protocol_overlays.tsx,decode_table.tsx,workspace_view.tsx}`, `ui/src/views/capture/capture_view.tsx`, `ui/tests/views/protocol.test.tsx`, `ui/tests/e2e/protocol.spec.ts`.
- **Files touched:** `ui/src/views/workspace/protocol_overlays.tsx`, `ui/src/views/workspace/decode_table.tsx`, `ui/src/views/workspace/workspace_view.tsx`, `ui/src/views/capture/capture_view.tsx`, `ui/tests/views/protocol.test.tsx`, `ui/tests/e2e/protocol.spec.ts`.
- **Steps:**
  1. Build `protocol_overlays.tsx` (Canvas/SVG time-aligned UART/SPI/CAN frame bubbles with error highlighting synced to viewport `[t_start_ns, t_end_ns]`) and `decode_table.tsx` (searchable, filterable `@tanstack/solid-virtual` table supporting 10,000 packets with click-to-jump-to-timestamp, adapting via `@container` to stacked narrow rows on Class 4 with zero horizontal overflow).
  2. Integrate both cleanly into `workspace_view.tsx` and `capture_view.tsx`.
  3. Write L2 Vitest tests (`protocol.test.tsx`, incl. 10,000-row fixture, 4 states, and tight/wide container-extreme checks) and Playwright L3 E2E test (`protocol.spec.ts`) running UART/SPI/CAN decode against `scoped --driver mock` and verifying overlay + table interaction in Light & Dark themes across the D22 Viewport Min/Max & Transition Matrix on `/` and `/captures/:id` (preserving active filter/selection across class crossings).
- **Tests:** `scripts/lint_ui.sh && scripts/build_ui.sh && scripts/test_ui.sh && scripts/test_ui.sh e2e`.
- **Depends on:** `5.1.1`.
- **Handoff note:** Write `tmp/handoff/5.2.1.md` recording final gzipped bundle size and protocol decode table scroll perf.

### Task `5.2.2`
- **Goal:** Update `docs/user/operation/{web-ui-guide,cli-guide}.md` with Tier-1.5 protocol decode & overlay usage and author the final cumulative `tests/stage_5_2_user_test.md` (with Core Scope-Lab Smoke carry-forward).
- **Context:** Serializes after `5.2.1`.
- **Inputs:** `5.1.2`, `5.2.1`.
- **Outputs:** `docs/user/operation/{web-ui-guide,cli-guide}.md`, `docs/user/README.md`, `docs/agent/README.md`, `tests/stage_5_2_user_test.md`.
- **Files touched:** `docs/user/operation/web-ui-guide.md`, `docs/user/operation/cli-guide.md`, `docs/user/README.md`, `docs/agent/README.md`, `tests/stage_5_2_user_test.md`.
- **Steps:**
  1. Add protocol overlay & decode table walkthroughs to `docs/user/operation/web-ui-guide.md` and Tier-1.5 CLI examples to `docs/user/operation/cli-guide.md`; ensure `docs/user/README.md` and `docs/agent/README.md` index every shipped guide cleanly.
  2. Author `tests/stage_5_2_user_test.md` (no Gate-3 CI duplication) combining: (a) 10,000-packet virtualized decode table scroll/search/filter + click-to-jump canvas alignment check; (b) corrupted UART framing and CAN CRC error visual check in both Dark & Light themes; (c) **D22 min & max bound spot-checks (`docs/ui-blueprints/`) and live continuous resize & orientation-flip checks across Classes `1, 2, 3a, 3b, 4, 5`** on protocol overlays & decode table; (d) Tier-1.5 UI/CLI verification and full Core Scope-Lab Smoke carry-forward; and (e) a concrete `[Human / Gate 4B — Optional Bench]` wiring section for real MCU / differential (`diff_channel`) bus capture.
- **Tests:** Run `scripts/ci.sh deep` and verify zero broken relative links across `docs/user/` and `docs/agent/`.
- **Depends on:** `5.2.1`.
- **Handoff note:** Write `tmp/handoff/5.2.2.md` confirming final doc inventory and `v1.0.0` release readiness.

---

## Tech Debt & Follow-Up Backlog

> **Mandatory Holistic Planning Rule — Do not execute deferred debt items piecemeal.** Before starting any debt-paydown pass, perform a **holistic review and re-planning pass across all open backlog items and upcoming phase work** (treating it like a mini project-planning step):
> 1. **See the full picture first:** Inspect all open debt items alongside the next planned stage(s) so overlapping changes are spotted upfront.
> 2. **Sequence to avoid wasted work:** Never refactor, split, or polish code that an upcoming feature or rewrite is about to replace or reshape — order dependency-enabling cleanups first and fold structural splits into the phase that touches those files.
> 3. **Prioritize by impact vs. churn:** Group into (a) quick, zero-risk wins, (b) prerequisite deduplication/abstractions that stop debt from spreading, (c) larger structural splits or code compaction, and (d) stripping redundant/unnecessary tests while preserving invariant coverage.
> 4. **Produce a short sequenced plan for lead approval** before modifying code.

### Resolved

1. ~~**Duplicated internal utility helpers**~~ — **Resolved (`2026-12-18`, Pre-Phase-2 Tech Debt Step 1):** Extracted header-only internal utilities under `src/details/common/` (`string_helpers.h`, `json_helpers.h`, `config_helpers.h` in `ws::details::common`), migrated all 7 Phase 1 call sites with zero edits to `include/user/` or `include/system/`, and added focused unit tests + compile-time `ws::config` isolation guardrail.
2. ~~**CI dependency duplication & floating container tag**~~ — **Resolved (`2026-12-18`, Pre-Phase-2 Tech Debt Step 2):** Added local composite actions `.github/actions/{checkout-ws-libs,setup-ccache}`, pinned all 8 CI jobs in `.github/workflows/ci.yml` to `ghcr.io/ws-workspaces/cpp23-web:sha-30292ff` with `ccache` + `pnpm` store caching, added `app/` lint coverage to `scripts/lint.sh`, and aligned `pnpm_config_store_dir` across all 5 `scripts/*_ui.sh` wrappers via `resolve_pnpm_store_dir()` in `scripts/_in_workspace.sh`.

### Open

3. **Monolithic Phase 1 source & header files (>1,000 lines)**
   - **Location:** `src/systems/acquisition/acquisition_system.cpp` (~3,300 L), `src/details/systems/acquisition/capture_store.cpp` (~2,100 L), `src/systems/config/config_system.cpp` (~1,850 L), `src/systems/hardware/hardware_system.cpp` (~1,700 L), `src/details/systems/hardware/device_profile.cpp` (~1,340 L), `src/details/systems/hardware/hardware_worker.cpp` (~1,180 L), `src/details/systems/transport/beast_server.cpp` (~1,070 L), `include/system/systems/acquisition/acquisition_types.h` (~1,020 L), `tests/security/transport_security_fuzz_test.cpp` (~1,950 L).
   - **Order:** Do items 8 and 13–15 first; they delete code these splits would otherwise move.
   - **Starting-Point Ideas:** Split by cohesive responsibility (e.g., config/hot-reload glue, `ws::Bus` handler registration, sidecar/binary I/O, driver lifecycle) to improve `clang-tidy`/LTO build times and narrow `CODEOWNERS` diffs.
   - **Trigger:** Opportunistic — only when a later phase needs substantial edits to that subsystem (e.g., `hardware` during Phase 4 `PicoDriver`).

4. **Test suite compaction & signal-to-noise audit**
   - **Location:** `tests/unit/`, `tests/integration/`, `tests/stage_*_user_test.md`.
   - **Starting-Point Ideas:** Audit for duplicated assertions across unit/integration suites and prune low-value or superseded tests whenever a subsystem is refactored, keeping edge-case, concurrency (TSan/ASan), and contract coverage intact.
   - **Trigger:** During any major subsystem split or Phase 2/3 milestone review.

#### Added by the Pre-Gate-4B Audit (`2026-12-25`)

Line savings are estimates from reading the code.

**Settle in Task `2.2.1`, before `scope-cli` depends on them**

5. ~~**Envelope responses are dominated by digital transitions**~~ — **Resolved (`2026-12-25`):** `digital_rle` is returned only with `?transitions=true`, together with `digital_rle_truncated`. Live preview no longer computes the list.
6. ~~**Live preview has no owner**~~ — **Resolved (`2026-12-25`):** `TransportSystem` runs the preview stream while at least one WS client has subscribed with `preview_enabled: true`. The ignored `preview_bins` and `channels` fields are gone from the schema.
7. ~~**`num_samples` on a capture permanently changes the active config**~~ — **Resolved (`2026-12-25`):** `num_samples` and `config` on a capture apply to that capture only. `CapturedBlockMetadata` carries `config_revision`.
8. ~~**Superseded hardware preview loop**~~ — **Resolved (`2026-12-25`):** Removed. `preview_target_fps` moved from the hardware to the acquisition config, where it sets the rate of the real stream.
9. ~~**Slow captures occupy the shared API workers**~~ — **Resolved (`2026-12-25`):** At most 4 captures may run or wait across TCP and UDS; the excess gets `503 QueueFull` at once. The 5 s start limit counts from request arrival. `POST /api/v1/capture/cancel` stops a queued or running capture by `request_id`.
10. ~~**Captures accumulate without limit, and idle memory is high**~~ — **Resolved (`2026-12-25`):** `capture_storage_limit_mb` (default 10 GiB, `0` = unlimited) deletes the oldest persisted captures first. `SlabPool` maps anonymous pages instead of zero-filling them, so memory is used only as captures fill it.
11. ~~**Mock captures carry 2023 timestamps**~~ — **Resolved (`2026-12-25`):** `MockDriver` uses the system clock unless a test sets `base_timestamp_ns`.
12. ~~**`scripts/test.sh` can run stale binaries**~~ — **Resolved (`2026-12-25`):** It always runs the incremental build first.

**Code reduction**

13. ~~**Capture config is parsed twice**~~ — **Resolved (`2026-12-25`):** One parser in `src/details/common/hardware_config_json.h` serves the REST layer, `AcquisitionSystem`, and the device profile enums. `config_override_json` stays JSON text, so `acquisition_types.h` remains self-contained.
14. ~~**TCP and UDS servers duplicate connection handling**~~ — **Resolved (`2026-12-27`):** Both servers use one connection class (`http_connection.h`) and one listener (`http_listener.h`).
15. **Repeated system lifecycle code** (~400 L)
    - **Location:** `publish_event`, `HotConfigRejection`, start rollback, `infer_project_root_from_system_config`, and viewport slicing, copied across up to 5 systems.
    - **Trigger:** With item 3.

**Later phases**

16. ~~**Static UI serving**~~ — **Resolved (`2026-12-26`):** A missing file below `/assets/` is `404`. Hashed assets are sent as `immutable`, other UI files as `no-cache`, API responses stay `no-store`. `.woff2` is served as `font/woff2`.
17. ~~**Oversized uploads can drop the connection**~~ — **Resolved (`2026-12-27`):** After refusing a request the server reads the rest away (up to 16 MiB or 2 s) before closing, so the `400` arrives. Larger or slower uploads can still see a reset.
18. ~~**Capture buffer lifetime**~~ — **Resolved (`2027-01-02`):** Each capture request carries an owner that keeps its memory taken until the driver has returned (`CaptureBufferTarget::owner`).
19. ~~**Error code derived from message text**~~ — **Resolved (`2026-12-25`):** `translate_hardware_error()` no longer reads the message. `AcquisitionSystem` validates `timeout_ms` itself, and the hardware code stays in `upstream_code`.

**From the Stage `2.1` Gate 4A report**

20. **Linking outside the main build needs internal archive paths** — Export CMake targets. The Stage `2.2` checklist no longer needs it. **Trigger:** The first consumer that links the libraries from another project.
21. ~~**`force-release` 401 could mention the local socket**~~ — **Resolved (`2026-12-26`):** Without a daemon token the message names the Unix socket and `SCOPED_API_TOKEN`.

**From the Stage `2.1` Gate 4A rerun (`2026-12-25`)**

22. ~~**Clients waiting on a capture at shutdown get no useful answer**~~ — **Resolved (`2026-12-25`):** TCP and UDS clients receive `499 CaptureAborted` before the connection closes.
23. ~~**Smaller configuration and checklist gaps**~~ — **Resolved (`2026-12-26`):** The unused `app.log_level` and `app.data_dir` are gone (old files still load). The Stage 2.1 harness passes absolute paths, drains the bus at the end and reports certificate generation failures.

**From the Stage `2.2` Gate 3.5 review (`2026-12-26`)**

24. **`scope-cli` accepts token files that other users can read** — Decide whether to refuse them, as `ssh` does with private keys. A refusal must still allow secrets mounted for a group. **Trigger:** Before the first release used on shared servers.

**From Stage `3.1` (`2026-12-26`)**

25. **License texts for the C++ libraries** — The package contains the license texts of the UI libraries and fonts, but none for the libraries linked into `scoped` and `scope-cli`, and the project itself has no `LICENSE`. **Trigger:** Before the first release.
26. **Replacing a capture ID while it is being saved** — `CaptureStore` finds the record of a finished write by ID only, so a replaced capture could get the state of the old one. `scoped` never reuses IDs, so only direct callers can reach this. **Trigger:** The next change to the persistence worker.
27. ~~**No limit on idle connections**~~ — **Resolved (`2026-12-27`):** `allowed_cidrs` is checked on accept, TCP and Unix socket connections are limited, and the first request header must arrive within 10 s. Limits are in `docs/api_projection.md`.


**From Stage `3.2` (`2026-12-27`)**

28. ~~**No level limit for the EXT trigger**~~ — **Resolved (`2027-01-02`):** The 5444D MSO has no EXT input, so neither it nor a device without a description offers EXT. A model that has one needs its range in the profile first.
29. ~~**Capabilities do not name the longest automatic trigger time**~~ — **Resolved (`2027-01-02`):** `CapabilitiesResponse` has `auto_trigger_ms_max`.
30. ~~**Refused settings name no field**~~ — **Resolved (`2027-01-02`):** `ApiError` has an optional `field_path`, set when one field alone is to blame.
31. ~~**Refused requests are not logged**~~ — **Resolved (`2027-01-02`):** Each answer with status 400 or higher gets a line on stderr with its correlation ID, at most 20 in 10 s. A `401` without any token is left out, because every page asks that way first.
32. ~~**Oscilloscope settings are lost at a restart**~~ — **Resolved (`2027-01-02`):** Settings profiles: `scoped` starts with the one that was active last.
33. ~~**A live view that waits for its trigger waits in 5 s pieces**~~ — **Resolved (`2027-01-02`):** The hardware adds `auto_trigger_ms` to the time of a preview, and Stop ends a waiting preview with `EndPreviewStream`.
34. ~~**A banner can swallow a click**~~ — **Resolved (`2027-01-02`):** Banners stand directly above the plot, and only the plot gives way.
35. **Three ways to write a file safely** — `capture_store.cpp` has two atomic writers of its own; `src/details/common/atomic_file.h` is the third. Use the shared one. **Trigger:** The next change to `capture_store.cpp`.
36. **The raw download serves files that are not captures** — `GET /api/v1/captures/{id}/raw?part=json` sends any `<id>.json` in the capture folder, whether the daemon knows that capture or not. Serve known captures only. **Trigger:** With item 35.
37. **A trigger level outside the range is accepted without a word** — `PUT /api/v1/config` takes `threshold_v: 99` at ±10 V; only the page corrects such a level. Add a warning or refuse it. **Trigger:** Stage `4.1`, when the limits of the real oscilloscope are known.
38. **The speed test of the resize line fails now and then in Firefox** — "dragging the seam during live view" wants 40 pictures per second, and single recordings give 33 to 55 on the same version, so two slow ones in a row fail the test. Judge several recordings together. **Trigger:** The next false alarm, or the next change to that test.
