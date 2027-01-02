# scope-lab — Agent Guide

`scope-lab` is an offline-buildable C++23 PicoScope MSO oscilloscope daemon (`scoped`) and SolidJS browser UI (`ui/`).

## Current State on `dev`

- **Implemented today:** Core C++23 system libraries (`ws::sys::config`, `ws::sys::hardware` with `MockDriver` only, `ws::sys::acquisition`, `ws::sys::analysis`, `ws::sys::transport` — HTTP/HTTPS/WebSocket + `0660` UDS), the `scoped` daemon (`app/main.cpp` on `ws::App` from `include/user/user_api.h`, implemented in `src/app/`; built to `build/<preset>/scoped`), its command-line client `scope-cli` (`cli/`, alias `scope`), portable OS shims under `src/details/platform/`, 3 Tier-1 stateless measurement plugins under `src/plugins/` (`basic_voltage`, `timing_edges`, `gpio_events`), `acquisition_bench`, `ws_encode_bench`, and the browser UI in `ui/` (client, state, plot engine, app shell with live view, captures with zoom, cursors and Agent view, settings form with trigger marker, Measure, command palette and download; served by `scoped` and part of the release package).
- **Not yet implemented:** `PicoDriver` and Tier-1.5 plugins (`diff_channel`, `decode_uart`, `decode_spi`, `decode_can`).

## Build, Test & Lint (Canonical Scripts Only)

All offline C++23 and UI commands run inside the `cpp23-web` workspace container (`${WS_ROOT:-$HOME/ws}/ws-workspaces/cpp23-web/run.sh`). Every canonical script in `scripts/` automatically delegates into `cpp23-web` when invoked on the host (except `pico-release`, which is host-native for PicoSDK `/opt/picoscope`).

- `scripts/build.sh [preset]` — configure & build (`debug` default; presets: `debug`, `minimal`, `dev-asan`, `dev-tsan`, `clang-tidy`, `bench-release`, `release`, `pico-release`). Outputs to `build/<preset>/`. Note: `pico-release` (`SCOPED_DRIVER_PICO=ON`) does **not** yet have a wired `PicoDriver` implementation (`"driver": "pico"` fails `initialize()` until Phase 4).
- `scripts/test.sh [preset] [ctest-args...]` — incrementally build, then run CTest for the given preset (`debug` default).
- `scripts/lint.sh` — validate `deps.json`, check `clang-format`, and run Clang 21 + `clang-tidy` (`clang-tidy` preset).
- `scripts/bench.sh [preset]` — build and run benchmarks (`bench-release` default).
- `scripts/package_release.sh` — build the end-user archive `build/package/scope-lab-v<version>-linux-x86_64.tar.gz` (`release` preset, `ui/dist/`, `scripts/install.sh`, `scripts/scoped.service`, `scope-ops` skill).
- `scripts/clean.sh [preset|--all]` — remove build outputs.
- `scripts/portmap.sh <args...>` — thin wrapper delegating to host `portmap`. Never vendor `portmap.py`.
- `scripts/generate_ui.sh` — generate TypeScript wire types from `schemas/*.schema.json` into `ui/src/types/generated/`.
- `scripts/lint_ui.sh` — check UI pin/path hygiene, Biome formatting/lint/layer rules, and `tsc --noEmit`.
- `scripts/test_ui.sh [e2e]` — run Vitest L1–L2 unit tests (or Playwright L3 E2E with `e2e`, which needs `scripts/build.sh debug` and `scripts/build_ui.sh` first).
- `scripts/build_ui.sh` — regenerate wire types, typecheck, build `ui/dist/`, and enforce the `<= 250 KB` gzipped JS budget.
- `scripts/dev_ui.sh` — claim `scope-lab-dev-ui` (`127.0.0.1:20710`) via `portmap` and run the Vite dev server.
- `scripts/demo.sh start|stop|restart|status|logs` — run `build/debug/scoped` with the simulator and `ui/dist/` on `127.0.0.1:20710` as the systemd user unit `scope-lab-demo` (not at the same time as `dev_ui.sh`).
- `scripts/guarded.sh <memory> <jobs> <command>` — run a heavy command through memory-guard if it is installed. `t3.json` (the T3 Code actions) uses both.
- `scripts/ci.sh [fast|deep]` — local CI parity runner (`fast` = Gates 1–2 default; `deep` = full Gate 3 parity).

## C++23 Architecture & Rules

- **Toolchains:** GCC 15.2.0 (`libstdc++`) primary; Clang 21.1.8 for `clang-tidy`, `clang-format`, and CI cross-check; CMake 4.5 + Ninja.
- **Warnings:** `-Wall -Wextra -Wpedantic -Werror` on all project targets. Third-party and base-lib includes are `SYSTEM`.
- **Headers:** Plain `.h` extension everywhere with named include guards (`SCOPE_LAB_<PATH>_H_`); never use `#pragma once` in project headers.
- **Two Include Roots:**
  - `scope_lab::user_headers` exposes `include/user/` and generated `user_types.h` (public DTOs, commands, events). Must NEVER depend on `include/system/`.
  - `scope_lab::system_headers` exposes `include/system/` (`isystem.h`), generated `plugin_registry.h`, and `scope_lab::user_headers`.
- **Peer-System Isolation:** Systems may include sibling `*_types.h` headers only — **NEVER** sibling `*_system.h` headers. All cross-system interaction flows through `ws::Bus`.
- **Codegen:**
  - `cmake/generate_user_types.cmake` validates named include guards & self-containment for `SCOPED_USER_TYPE_HEADERS` (`include/system/systems/<name>/<name>_types.h`, relative to `include/system/`) and concatenates them verbatim (preserving guards) into `user_types.h`.
  - `cmake/generate_plugin_registry.cmake` generates `plugin_registry.h` from `SCOPED_ENABLED_PLUGINS` via `configure_file()`.
- **Feature Toggles & Plugin Registry Nuance:** `SCOPED_DRIVER_PICO` (`OFF` by default; `ON` in `pico-release`, `PicoDriver` not yet implemented) and 7 declared `SCOPED_PLUGIN_<NAME>` toggles (`SCOPED_PLUGIN_ENABLED_*`; all `OFF` in `minimal` via `SCOPED_ENABLE_PLUGINS=OFF`). Only the 3 Tier-1 plugins are currently implemented (`SCOPED_PLUGIN_IMPL_*`); `ListPlugins` only returns implemented plugins and requesting the 4 upcoming Tier-1.5 IDs returns `PluginNotFound`.
- **Structured Upstream Errors:** `CaptureError` and `AnalyzeError` preserve originating domains and machine-readable codes via `is_upstream_error()`, `wire_domain()`, and `wire_code()` — **never** scrape human-readable `message` strings.
- **Zero Hot-Path Heap Allocations:** `SlabPool`, `MockDriver`, `LogicSource`, the SIMD analog decimator, and digital RLE/envelope compression must perform `0` heap allocations on the hot path after warmup.
- **Base Libraries (`deps.json` & `ui/package.json`):** C++23 base libraries (`ws-error-cpp23`, `ws-config-cpp23`, `ws-bus-cpp23`) are pinned in `deps.json` and reused from `$WS_ROOT/ws-libs/` — never vendored. `deps.json` indexes `native_manifests.ui -> ui/package.json`, which is the sole authoritative manifest for TypeScript dependencies (`ws-error-typescript`).

## Documentation Pointers

- [`scope-ops`](.agents/skills/scope-ops/SKILL.md) and [`scope-plugin-author`](.agents/skills/scope-plugin-author/SKILL.md) skills — using the oscilloscope; writing plugins
- [AI Agent Documentation Index](docs/agent/README.md) — operational guides and per-plugin schema references
- [Plugin Authoring Guide](docs/agent/plugins/authoring-guide.md) — stateless C++23 plugin interfaces, CMake toggles, and golden-fixture checklist
- [Developer & Contributor Guide](docs/dev/README.md) — workspace bootstrap, 5-system `ws::Bus` wiring pattern, CMake presets, and CI parity
- [API Projection](docs/api_projection.md) — planned REST `/api/v1/*` routes, binary WS framing, and wire error catalog
- [Agent Workflow](docs/agent_workflow.md) — multi-agent execution protocol, handoffs, and review gates

## Maintainability & CI Hygiene (Going Forward)

- **Modular TUs from day one:** Aim to keep new `.cpp` files focused and cohesive (~400–800 lines). Split new Phase 2/3 components (`TransportSystem`, `ApiDispatcher`, `AuthMiddleware`, UI modules) by responsibility upfront instead of letting single files grow past ~1,000+ lines.
- **Rule of Three for internal helpers:** When a non-trivial helper (string trimming, JSON validation, config extraction, error formatting) is needed in 3+ places, promote it to `src/details/common/` rather than copy-pasting. Never leak internal helpers into `include/user/` or `include/system/`.
- **Single source of truth for CI & deps:** Do not hardcode dependency versions across multiple CI jobs or scripts — derive from `deps.json` and avoid floating `:latest` tags when updating CI workflows.
- **Lean, high-signal tests:** Test public contracts, invariants, failure modes, and concurrency boundaries; avoid duplicating identical happy-path checks across multiple test layers, and remove obsolete tests when behavior changes.
- **Log intentional debt immediately:** If a pragmatic shortcut is taken to finish a stage cleanly, append it to [`docs/project_plan.md`](docs/project_plan.md#tech-debt--follow-up-backlog)'s Tech Debt Backlog with a concrete trigger instead of leaving untracked debt.

## Hygiene & Governance

- Never commit host absolute paths into project files.
- Persistent `portmap` claims: `scope-lab-api` = `127.0.0.1:20700`, `scope-lab-dev-ui` = `127.0.0.1:20710`. Always isolate tests with `PORTMAP_HOME="$(mktemp -d)"` so `~/.portmap/registry.json` is never polluted.
- `CODEOWNERS` protects `hardware` and `acquisition` paths; do not bypass review boundaries.
- Never run `git` or `gh` commands from implementation tasks; version control is handled separately.
