# scope-lab — Developer & Contributor Guide

Contributor onboarding, offline workspace bootstrap, CMake presets, canonical scripts, CI parity, and architecture/planning specifications for `scope-lab`.

For end-user documentation, see [User Documentation](../user/README.md). For AI agent operational references, see [Agent Documentation](../agent/README.md). For the project overview, see the root [README](../../README.md).

## Current Architecture & C++23 Library Usage on `dev`

- **What builds today:**
  - C++23 system libraries: `ws::sys::config`, `ws::sys::hardware` (`MockDriver` only), `ws::sys::acquisition`, `ws::sys::analysis`, and `ws::sys::transport` (HTTP/HTTPS/WebSocket + `0660` UDS) plus the 3 Tier-1 measurement plugins under `src/plugins/` (`basic_voltage`, `timing_edges`, `gpio_events`).
  - The `scoped` daemon at `build/<preset>/scoped`: `app/main.cpp` uses only `ws::App` from `include/user/user_api.h`, implemented in `src/app/`. After `scripts/build.sh debug`, run `build/debug/scoped --driver mock` from the project root (`--help` lists the flags).
  - The command-line client `build/<preset>/scope-cli` (alias `scope`) from `cli/`. It uses only the wire API and shares no code with the systems. `tests/integration/daemon_cli_e2e_test.cpp` runs both real binaries and checks every reply against `schemas/`.
  - Benchmark binaries: `acquisition_bench` and `ws_encode_bench` (`build/<preset>/bench/`).
  - The browser UI in `ui/`: client, state, plot engine, and app shell with the live view, captures with zoom, cursors and Agent view, settings form, Measure, command palette, and download. `scoped` serves it from `ui/dist`.
- **Not yet implemented:** `PicoDriver` and Tier-1.5 plugins (`diff_channel`, `decode_uart`, `decode_spi`, `decode_can`).
- **Minimal 5-system wiring pattern on `ws::Bus`** (what `src/app/app_api.cpp` does; use it directly only in tests and harnesses):
  1. **Startup order:** Construct and initialize/start systems in order: `ConfigSystem` -> `HardwareSystem` -> `AcquisitionSystem` -> `AnalysisSystem` -> `TransportSystem`.
  2. **Tier-1 vs. Tier-2 overrides:** Load `config/app.config.json` (or `config/ci.config.json`) via `ConfigSystem::load_app_config(...)`. Pass Tier-1 system overrides via `*SystemOptions::tier1_overrides_json = config_sys.extract_tier1_overrides("<system>")` at construction, and pass Tier-2 user overrides via `sys.initialize(manifest->systems.at("<system>").config_path, config_sys.extract_system_overrides("<system>"))`.
  3. **In-process capture & analysis helpers:** Use `ws::systems::acquisition::request_capture_sync(bus, RequestCapture{...})` and `ws::systems::analysis::run_analysis_sync(bus, RunAnalysis{...})` (preserves structured upstream error domains/codes via `is_upstream_error()`, `wire_domain()`, `wire_code()`).
  4. **Reverse-order teardown:** Stop in strict reverse order — `TransportSystem::stop()` (aborts captures its clients are waiting on) -> `AnalysisSystem::stop()` -> `AcquisitionSystem::stop()` -> `HardwareSystem::stop()` -> `ConfigSystem::stop()` -> `bus.stop_and_drain()`.
  - **Canonical runnable examples:** See the harness in [`tests/stage_2_1_user_test.md`](../../tests/stage_2_1_user_test.md) for all 5 systems serving live sockets, and [`tests/integration/stage_1_3_phase1_pipeline_test.cpp`](../../tests/integration/stage_1_3_phase1_pipeline_test.cpp) for the in-process 4-system startup, capture, analysis, hot-reload, and reverse-order teardown flow.

## Prerequisites & Workspace Bootstrap

All offline C++23 builds, sanitizers, static analysis, benchmarks, and UI commands execute inside the shared `cpp23-web` Docker workspace container (`WS_WORKSPACE=cpp23-web`) rather than requiring compilers and Node toolchains on the host.

### 1. Docker on the Linux Host

Install and start Docker on your Linux host so your user can run `docker build` and `docker run` without `sudo`.

### 2. Shared `$WS_ROOT` Workspace (`~/ws` by Default)

Set `WS_ROOT` (defaults to `$HOME/ws` when unset):

```bash
export WS_ROOT="${WS_ROOT:-$HOME/ws}"
mkdir -p "$WS_ROOT/ws-workspaces" "$WS_ROOT/ws-libs"
```

#### Containerized Build & Test Workspace (`ws-workspaces/cpp23-web`)

Clone the `ws-workspaces/cpp23-web` workspace repository into `$WS_ROOT/ws-workspaces/cpp23-web/` and build the local `ws-workspaces-cpp23-web:latest` image:

> **GitHub clone URLs:** The `git@github.com:` bootstrap commands below require SSH keys configured for GitHub; substitute `https://github.com/...` HTTPS URLs if cloning without SSH keys.

```bash
git clone git@github.com:ws-workspaces/cpp23-web.git "$WS_ROOT/ws-workspaces/cpp23-web"
(cd "$WS_ROOT/ws-workspaces/cpp23-web" && docker build -t ws-workspaces-cpp23-web:latest .)
```

The `ws-workspaces-cpp23-web:latest` image provides the pinned offline toolchain: GCC 15.2.0 (`libstdc++`), Clang 21.1.8 (`clang-tidy`, `clang-format`), CMake 4.5, Ninja, Boost 1.90, OpenSSL 3, `nlohmann_json` 3.11.3, Catch2 3.7.1, Node 24 LTS, `pnpm` 12.25.1, and Playwright Chromium + Firefox at `/opt/pw-browsers`.

Every offline wrapper in `scripts/*.sh` automatically delegates into `$WS_ROOT/ws-workspaces/cpp23-web/run.sh` when invoked from the host.

#### Shared Base Libraries (`$WS_ROOT/ws-libs/`)

Clone or sync the C++23 shared libraries from the `ws-base-libs` organization into `$WS_ROOT/ws-libs/` at the exact tags pinned in [`deps.json`](../../deps.json) (never vendored into this repository):

| Library | Pinned Tag | Target Path | Purpose |
|---|---|---|---|
| `ws-error-cpp23` | `v0.2.0` | `$WS_ROOT/ws-libs/ws-error-cpp23` | C++23 `ws::error` structured error types |
| `ws-config-cpp23` | `v0.2.0` | `$WS_ROOT/ws-libs/ws-config-cpp23` | C++23 `ws::config` three-tier config loader |
| `ws-bus-cpp23` | `v0.2.0` | `$WS_ROOT/ws-libs/ws-bus-cpp23` | C++23 `ws::bus` internal message bus |

```bash
git clone --branch v0.2.0 git@github.com:ws-base-libs/ws-error-cpp23.git "$WS_ROOT/ws-libs/ws-error-cpp23"
git clone --branch v0.2.0 git@github.com:ws-base-libs/ws-config-cpp23.git "$WS_ROOT/ws-libs/ws-config-cpp23"
git clone --branch v0.2.0 git@github.com:ws-base-libs/ws-bus-cpp23.git "$WS_ROOT/ws-libs/ws-bus-cpp23"
```

> **`ws-error-typescript` & `ui/node_modules` note:** [`deps.json`](../../deps.json) indexes `native_manifests.ui -> ui/package.json` without duplicating TypeScript pins; [`ui/package.json`](../../ui/package.json) is the sole authoritative manifest and pins `ws-error-typescript` directly to tag `#v0.1.0` (`git+https://github.com/ws-base-libs/ws-error-typescript.git#v0.1.0`, locked to commit `6125847da2e3b09c8d0ee5c4a945d7641cc53d9d` in `ui/pnpm-lock.yaml`). All five `scripts/*_ui.sh` wrappers automatically run `pnpm --dir ui install --frozen-lockfile` inside `cpp23-web` whenever `ui/node_modules` is missing (requiring network access once on a fresh checkout; subsequent runs are offline).

### 3. Host `portmap` (`>= 1.2.0`)

`scope-lab` coordinates host-published TCP ports through the thin [`scripts/portmap.sh`](../../scripts/portmap.sh) wrapper (delegating to host `portmap`, never vendored). Install `portmap` (`>= 1.2.0`) once per host from `justyourcasualbotbot/ops-toolkit`:

```bash
git clone git@github.com:justyourcasualbotbot/ops-toolkit.git ~/.ops-toolkit
~/.ops-toolkit/portmap/install.sh
```

Persistent port reservations registered for `scope-lab` (see [`docs/services.md`](../services.md)):

| Service | `--app` | Bind Address & Port | Lifecycle |
|---|---|---|---|
| `scoped` | `scope-lab-api` | `127.0.0.1:20700` | `scoped` (Phase 2+) automatically claims `20700` before binding and releases it on exit |
| Vite dev server | `scope-lab-dev-ui` | `127.0.0.1:20710` | [`scripts/dev_ui.sh`](../../scripts/dev_ui.sh) automatically claims `20710` before startup and releases it on exit |

Inspect host reservations with `portmap 1.2+` subcommands:

```bash
scripts/portmap.sh list --app scope-lab-api
scripts/portmap.sh list --app scope-lab-dev-ui
```

**Test isolation rule:** `PORTMAP_HOME="$(mktemp -d)"` is strictly for automated tests and collision checks so `~/.portmap/registry.json` is never polluted. Normal interactive runs (`scripts/dev_ui.sh` and `scoped`) use the default host registry so collisions are caught across projects.

### 4. Host-Native PicoSDK (Phase 4 Hardware Only — Not Yet Implemented)

Hardware builds and host-native HIL tests for a physical PicoScope 5444D MSO are optional and only needed for Phase 4 (`pico-release`). **`PicoDriver` is not yet implemented on `dev`:** configuring `"driver": "pico"` currently fails `HardwareSystem::initialize()`.

- Install the Linux PicoSDK 5000A runtime and headers under `/opt/picoscope` (`libps5000a`).
- Install the USB udev rule (`99-picoscope.rules`) for non-root access to VID `0x0CE9`.
- Build with `scripts/build.sh pico-release` (runs natively on the host Linux toolchain rather than inside `cpp23-web`).

## CMake Presets

All presets output to gitignored `build/<preset>/`:

| Preset | Compiler / Flags | Plugins / Driver | Environment |
|---|---|---|---|
| `debug` | GCC 15.2.0, `-O0 -g`, `-Wall -Wextra -Wpedantic -Werror` | All 7 MVP plugins `ON` (3 Tier-1 implemented), `MockDriver` | `cpp23-web` |
| `minimal` | GCC 15.2.0, `-O0 -g` | `SCOPED_ENABLE_PLUGINS=OFF` (0 plugins), `MockDriver` | `cpp23-web` |
| `dev-asan` | GCC 15.2.0, ASan + UBSan + LSan (`RelWithDebInfo`) | All 7 MVP plugins `ON` (3 Tier-1 implemented) | `cpp23-web` |
| `dev-tsan` | GCC 15.2.0, TSan (`-O1`, strictly separate from ASan) | All 7 MVP plugins `ON` (3 Tier-1 implemented) | `cpp23-web` |
| `clang-tidy` | Clang 21.1.8 + `clang-tidy` warnings-as-errors | All 7 MVP plugins `ON` (3 Tier-1 implemented) | `cpp23-web` |
| `bench-release` | GCC 15.2.0, `-O3 -flto=auto -DNDEBUG` | All 7 MVP plugins `ON` (3 Tier-1 implemented) + benchmarks | `cpp23-web` |
| `release` | GCC 15.2.0, `-O3 -flto=auto -DNDEBUG`, static C++ runtime, stripped, no tests | All 7 MVP plugins `ON` (3 Tier-1 implemented); used by `scripts/package_release.sh` | `cpp23-web` |
| `pico-release` | Host GCC/C++23, `-O3 -flto=auto -DNDEBUG` | `SCOPED_DRIVER_PICO=ON` (`/opt/picoscope`; **`PicoDriver` not yet implemented on `dev`** — `"driver": "pico"` fails `initialize()`) | Host-native Linux |

## Canonical Command Set

Invoke only these canonical wrappers (never raw `cmake`, `ctest`, `vite`, or `biome` invocations):

```bash
# C++23 daemon, CLI & benchmarks (offline presets auto-delegate into cpp23-web)
scripts/build.sh <preset>                           # debug | minimal | dev-asan | dev-tsan | clang-tidy | bench-release | release | pico-release
scripts/test.sh <preset> [ctest-args...]            # incremental build, then CTest / Catch2 suites for <preset>
scripts/lint.sh                                     # deps.json & path hygiene + clang-format --dry-run --Werror + clang-tidy preset
scripts/bench.sh                                    # builds bench-release and runs tests/bench/
scripts/package_release.sh                          # end-user archive -> build/package/ (preset release)
scripts/clean.sh [preset]                           # removes build/<preset>/ (or all build/)
scripts/portmap.sh <claim|release|list|get|check>   # host portmap 1.2+ wrapper

# Browser UI (delegates into cpp23-web when run on host)
scripts/generate_ui.sh                              # schemas/*.schema.json -> ui/src/types/generated/
scripts/lint_ui.sh                                  # pin/path hygiene + Biome (format, lint, layer rules) + tsc --noEmit
scripts/test_ui.sh [e2e]                            # Vitest (L1-L2); `e2e` runs Playwright L3; build the debug preset and the UI first
scripts/build_ui.sh                                 # generate_ui + tsc --noEmit + Vite build -> ui/dist/ (<= 250 KB gzipped JS)
scripts/dev_ui.sh                                   # portmap claim 20710 + Vite dev server; needs a scoped on :20700 (or SCOPED_PROXY_TARGET)
scripts/demo.sh start|stop|restart|status|logs      # built page with a simulated oscilloscope on :20710, as a systemd user unit

# Local CI parity (matches .github/workflows/ci.yml)
scripts/ci.sh [fast|deep]                           # fast (Gates 1-2, default) | deep (full Gate 3 parity)
```

## Browser Tests

```bash
scripts/build.sh debug && scripts/build_ui.sh       # the browser tests use both
scripts/test_ui.sh e2e [spec]                       # Playwright, Chromium and Firefox, about 4 minutes
```

- The specs in `ui/tests/e2e/` start their own `scoped` with the simulator, on a free port with their own folder. `SCOPED_BIN` and `SCOPE_CLI_BIN` select other binaries (default `build/debug/`); pass them into the container with `WS_DOCKER_ARGS="-e SCOPED_BIN=..."`.
- `lan_tls.spec.ts` needs `openssl`, which the container has; it makes its own certificate.
- Helpers are in `ui/tests/e2e/support/`: `daemon.ts` (start, stop, call the API), `proxy.ts` (TLS proxy, slow connection), `contrast.ts`.
- Run one at a time (`workers: 1`): frame times are measured.

## CI Parity (`scripts/ci.sh fast|deep`)

GitHub Actions ([`.github/workflows/ci.yml`](../../.github/workflows/ci.yml)) and local [`scripts/ci.sh`](../../scripts/ci.sh) run the exact same canonical commands inside `cpp23-web`:

- **Fast Gate (`scripts/ci.sh fast`, default — every push & PR):** `scripts/lint.sh`, `scripts/build.sh debug`, `scripts/build.sh minimal`, `scripts/test.sh debug`, `scripts/test.sh minimal`, `scripts/build.sh dev-asan`, `scripts/test.sh dev-asan`, `scripts/build.sh dev-tsan`, `scripts/test.sh dev-tsan`, `scripts/generate_ui.sh` (deterministic clean-diff check), `scripts/lint_ui.sh`, `scripts/build_ui.sh` (`<= 250 KB` gzipped JS budget), and `scripts/test_ui.sh` (Vitest L1–L2).
- **Deep Gate (`scripts/ci.sh deep` — PR to `main`, `phase/*` tags, nightly & manual dispatch):** All Fast Gate checks plus `scripts/test.sh clang-tidy` (Clang 21 cross-compile + test pass), `scripts/bench.sh`, C++ integration suite (`tests/integration/`, when present), Playwright L3 E2E (`scripts/test_ui.sh e2e`), and isolated `PORTMAP_HOME` claim/collision/release verification.
- **Host-Native HIL (`pico-release`):** Runs strictly on the Linux host connected to the physical PicoScope 5444D MSO — never on GitHub-hosted CI.

## Planning & Architecture Docs Index

> **Spec precedence:** `docs/*_tech_spec.md` are reusable baseline template specs (which mention generic examples such as `#pragma once`, `FetchContent`, or React); [`AGENTS.md`](../../AGENTS.md), [`docs/project_understanding.md`](../project_understanding.md), and [`CMakeLists.txt`](../../CMakeLists.txt) are authoritative for `scope-lab` (`SCOPE_LAB_*_H_` named guards, `$WS_ROOT/ws-libs/`, SolidJS).

- [Project Understanding](../project_understanding.md) — system architecture, domain model, Multi-Mode Dual Communication (`local` / `lan` / `relay_client`), and design decisions
- [Testing Spec](../testing_spec.md) — Four-Gate verification model, performance/memory budgets, and HIL strategy
- [Git Workflow](../git_workflow.md) — `main`/`dev` branching model, commit conventions, and `CODEOWNERS` governance
- [Project Plan](../project_plan.md) — phased delivery roadmap (`Phase 0–5`), stages, and task breakdown
- [Tech Debt & Follow-Up Backlog](../project_plan.md#tech-debt--follow-up-backlog) — tracked deferred debt items and mandatory holistic re-planning rule
- [Agent Workflow](../agent_workflow.md) — multi-agent execution protocol, handoffs, and review gates
- [API Projection](../api_projection.md) — REST `/api/v1/*` routes, binary WebSocket framing, and wire error codes
- [Services & Resources Register](../services.md) — `portmap` claims (`20700` / `20710`), UDS paths, auth env vars, and hardware allocations
- [Execution Worklog](../worklog.md) — append-only task and gate audit trail
- [Agent Guide](../../AGENTS.md) — repository rules, include-root boundaries, and feature toggles
- [CODEOWNERS](../../CODEOWNERS) — protected-core review boundaries (`hardware` and `acquisition`)
