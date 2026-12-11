# scope-lab

Offline-buildable C++23 PicoScope 5444D MSO mixed-signal oscilloscope daemon (`scoped`), token-efficient CLI (`scope-cli`), and SolidJS browser UI (`ui/`).

## Prerequisites

### 1. Offline Workspace Container (`cpp23-web`)

All offline C++23 builds, sanitizers, benchmarks, and UI commands execute inside the shared `cpp23-web` workspace container (`WS_WORKSPACE=cpp23-web`) rather than installing toolchains on the host:

```bash
export WS_ROOT="${WS_ROOT:-$HOME/ws}"
```

Required `$WS_ROOT` layout:
- `$WS_ROOT/ws-workspaces/cpp23-web/run.sh` (Docker image `ws-workspaces-cpp23-web:latest`: GCC 15.2.0, Clang 21.1.8, CMake 4.5, Ninja, Boost 1.90, OpenSSL 3, `nlohmann_json` 3.11.3, Catch2 3.7.1, Node 24 LTS, `pnpm` 12.25.1, Playwright Chromium + Firefox at `/opt/pw-browsers`).
- `$WS_ROOT/ws-libs/` pinned in [`deps.json`](deps.json): `ws-error-cpp23` (`v0.2.0`), `ws-config-cpp23` (`v0.2.0`), `ws-bus-cpp23` (`v0.2.0`), and `ws-error-typescript` (`v0.1.0`).

Every canonical wrapper in `scripts/` automatically delegates into `$WS_ROOT/ws-workspaces/cpp23-web/run.sh` when invoked from the host. The sole exception is the host-native `pico-release` preset (Phase 4 hardware), which links directly against `/opt/picoscope` (`libps5000a`) on the Linux host attached to a physical PicoScope 5444D MSO.

### 2. Persistent `portmap` Reservations

`scope-lab` coordinates host-published TCP ports through the thin [`scripts/portmap.sh`](scripts/portmap.sh) wrapper (delegating to host `portmap`, never vendored):

| Service | `--app` | Bind Address & Port | Purpose |
|---|---|---|---|
| `scoped` | `scope-lab-api` | `127.0.0.1:20700` | Daemon HTTP/HTTPS API, binary WebSocket `/ws/stream`, and static `ui/dist/` serving |
| Vite dev server | `scope-lab-dev-ui` | `127.0.0.1:20710` | Browser UI HMR dev server (proxies `/api` and `/ws` to `127.0.0.1:20700`) |

Inspect reservations on the host:

```bash
scripts/portmap.sh list --app scope-lab-api
scripts/portmap.sh list --app scope-lab-dev-ui
```

When testing `portmap` claims or collisions, always isolate the registry with `PORTMAP_HOME="$(mktemp -d)"` so `~/.portmap/registry.json` is never polluted.

## Canonical Command Set

Invoke only these canonical wrappers (never raw `cmake`, `ctest`, `vite`, or `biome` flags):

```bash
# C++23 daemon, CLI & benchmarks (offline presets auto-delegate into cpp23-web)
scripts/build.sh <preset>           # debug | minimal | dev-asan | dev-tsan | clang-tidy | bench-release | pico-release
scripts/test.sh <preset>            # CTest / Catch2 suites for <preset>
scripts/lint.sh                     # deps.json hygiene + clang-format --dry-run --Werror + clang-tidy preset
scripts/bench.sh                    # builds bench-release and runs tests/bench/
scripts/clean.sh [preset]           # removes build/<preset>/ (or all build/)
scripts/portmap.sh <claim|release|status> ...   # host portmap wrapper (use `list`/`get`/`check` on portmap 1.2+)

# Browser UI (delegates into cpp23-web when run on host)
scripts/generate_ui.sh              # schemas/*.schema.json -> ui/src/types/generated/
scripts/lint_ui.sh                  # pin/path hygiene + Biome (format, lint, layer rules) + tsc --noEmit
scripts/test_ui.sh [e2e]            # Vitest (L1-L2); with `e2e`, runs Playwright L3 smoke
scripts/build_ui.sh                 # generate_ui + tsc --noEmit + Vite build -> ui/dist/ (<= 250 KB gzipped JS)
scripts/dev_ui.sh                   # portmap claim 20710 + Vite dev server proxied to 127.0.0.1:20700

# Local CI parity (matches .github/workflows/ci.yml)
scripts/ci.sh [fast|deep]           # fast (Gates 1-2, default) | deep (full Gate 3 parity)
```

## CMake Presets

All presets output to gitignored `build/<preset>/`:

| Preset | Compiler / Flags | Plugins / Driver | Environment |
|---|---|---|---|
| `debug` | GCC 15.2.0, `-O0 -g`, `-Wall -Wextra -Wpedantic -Werror` | All 7 MVP plugins `ON`, `MockDriver` | `cpp23-web` |
| `minimal` | GCC 15.2.0, `-O0 -g` | `SCOPED_ENABLE_PLUGINS=OFF` (0 plugins), `MockDriver` | `cpp23-web` |
| `dev-asan` | GCC 15.2.0, ASan + UBSan + LSan | All 7 MVP plugins `ON` | `cpp23-web` |
| `dev-tsan` | GCC 15.2.0, TSan (strictly separate from ASan) | All 7 MVP plugins `ON` | `cpp23-web` |
| `clang-tidy` | Clang 21.1.8 + `clang-tidy` warnings-as-errors | All 7 MVP plugins `ON` | `cpp23-web` |
| `bench-release` | GCC 15.2.0, `-O3 -flto=auto -DNDEBUG` | All 7 MVP plugins `ON` + benchmarks | `cpp23-web` |
| `pico-release` | Host GCC/C++23, `-O2 -DNDEBUG` | `SCOPED_DRIVER_PICO=ON` (`/opt/picoscope`) | Host-native Linux |

## Tiered CI Pipeline

GitHub Actions ([`.github/workflows/ci.yml`](.github/workflows/ci.yml)) and local [`scripts/ci.sh`](scripts/ci.sh) execute the exact same canonical commands inside `cpp23-web`:

- **Fast Gate (`scripts/ci.sh fast`, every push & PR):** `scripts/lint.sh`, `scripts/build.sh debug`, `scripts/build.sh minimal`, `scripts/test.sh debug`, `scripts/test.sh minimal`, `scripts/test.sh dev-asan`, `scripts/test.sh dev-tsan`, `scripts/generate_ui.sh` (deterministic clean-diff check), `scripts/lint_ui.sh`, `scripts/build_ui.sh` (`<= 250 KB` gzipped JS budget), and `scripts/test_ui.sh` (Vitest L1–L2).
- **Deep Gate (`scripts/ci.sh deep`, PR to `main`, `phase/*` tags, nightly & manual dispatch):** All Fast Gate checks plus `scripts/test.sh clang-tidy` (Clang 21 cross-compile + test pass), `scripts/bench.sh`, C++ integration suite (when present), Playwright L3 E2E (`scripts/test_ui.sh e2e`, when specs exist), and isolated `PORTMAP_HOME` verification.
- **Host-native HIL (`pico-release`):** Runs strictly on the Linux host connected to the physical PicoScope 5444D MSO — never on GitHub-hosted CI.

## Documentation & Governance

- [User Documentation Index](docs/user/README.md) — human installation, Web UI, CLI, hardware, remote-access, and per-plugin guides
- [Agent Documentation Index](docs/agent/README.md) — token-efficient agent workflow, remote connection, and plugin schema references
- [API Projection](docs/api_projection.md) — REST `/api/v1/*` routes, binary WebSocket framing, and error codes
- [Services & Resources Register](docs/services.md) — `portmap` claims (`20700`/`20710`), UDS paths, and auth env vars
- [Agent Guide](AGENTS.md) — repository rules, include-root boundaries, and feature toggles
- [CODEOWNERS](CODEOWNERS) — protected-core review boundaries (`hardware` and `acquisition`)
