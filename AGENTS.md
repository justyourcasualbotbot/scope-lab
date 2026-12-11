# scope-lab — Agent Guide

`scope-lab` is an offline-buildable C++23 PicoScope MSO oscilloscope daemon (`scoped`) and SolidJS browser UI (`ui/`).

## Build, Test & Lint (Canonical Scripts Only)

All offline C++23 and UI commands run inside the `cpp23-web` workspace container (`${WS_ROOT:-$HOME/ws}/ws-workspaces/cpp23-web/run.sh`). Every canonical script in `scripts/` automatically delegates into `cpp23-web` when invoked on the host (except `pico-release`, which is host-native for PicoSDK `/opt/picoscope`).

- `scripts/build.sh [preset]` — configure & build (`debug` default; presets: `debug`, `minimal`, `dev-asan`, `dev-tsan`, `clang-tidy`, `bench-release`, `pico-release`). Outputs to `build/<preset>/`.
- `scripts/test.sh [preset] [ctest-args...]` — run CTest for the given preset (`debug` default).
- `scripts/lint.sh` — validate `deps.json`, check `clang-format`, and run Clang 21 + `clang-tidy` (`clang-tidy` preset).
- `scripts/bench.sh [preset]` — build and run benchmarks (`bench-release` default).
- `scripts/clean.sh [preset|--all]` — remove build outputs.
- `scripts/portmap.sh <args...>` — thin wrapper delegating to host `portmap`. Never vendor `portmap.py`.

## C++23 Architecture & Rules

- **Toolchains:** GCC 15.2.0 (`libstdc++`) primary; Clang 21.1.8 for `clang-tidy`, `clang-format`, and CI cross-check; CMake 4.5 + Ninja.
- **Warnings:** `-Wall -Wextra -Wpedantic -Werror` on all project targets. Third-party and base-lib includes are `SYSTEM`.
- **Headers:** Plain `.h` extension everywhere with named include guards (`SCOPE_LAB_<PATH>_H_`); never use `#pragma once` in project headers.
- **Two Include Roots:**
  - `scope_lab::user_headers` exposes `include/user/` and generated `user_types.h` (public DTOs, commands, events). Must NEVER depend on `include/system/`.
  - `scope_lab::system_headers` exposes `include/system/` (`isystem.h`), generated `plugin_registry.h`, and `scope_lab::user_headers`.
- **Codegen:**
  - `cmake/generate_user_types.cmake` validates named include guards & self-containment for `SCOPED_USER_TYPE_HEADERS` (`include/system/systems/<name>/<name>_types.h`, relative to `include/system/`) and concatenates them verbatim (preserving guards) into `user_types.h`.
  - `cmake/generate_plugin_registry.cmake` generates `plugin_registry.h` from `SCOPED_ENABLED_PLUGINS` via `configure_file()`.
- **Feature Toggles:** `SCOPED_DRIVER_PICO` (`OFF` by default; `ON` in `pico-release`) and `SCOPED_PLUGIN_<NAME>` toggles (all `OFF` in `minimal` via `SCOPED_ENABLE_PLUGINS=OFF`).
- **Base Libraries (`deps.json`):** Reused from `$WS_ROOT/ws-libs/` (`ws-error-cpp23`, `ws-config-cpp23`, `ws-bus-cpp23`, `ws-error-typescript`) — never vendored.

## Hygiene & Governance

- Never commit host absolute paths into project files.
- Persistent `portmap` claims: `scope-lab-api` = `127.0.0.1:20700`, `scope-lab-dev-ui` = `127.0.0.1:20710`. Always isolate tests with `PORTMAP_HOME="$(mktemp -d)"` so `~/.portmap/registry.json` is never polluted.
- `CODEOWNERS` protects `hardware` and `acquisition` paths; do not bypass review boundaries.
- Never run `git` or `gh` commands from implementation tasks; version control is handled separately.
