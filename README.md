# scope-lab

Offline-buildable C++23 PicoScope 5444D MSO mixed-signal oscilloscope daemon (`scoped`), token-efficient CLI (`scope-cli`), and SolidJS browser UI (`ui/`).

> **Project Status:** Current status: Phase 0 scaffold — build, test, and CI infrastructure are in place; the `scoped` daemon, `scope-cli`, browser UI, and PicoScope 5444D MSO driver are delivered in upcoming milestones.

## Documentation Map

- **End Users:** [`docs/user/README.md`](docs/user/README.md) — installation, PicoScope hardware setup, SSH/LAN remote access, Web UI, CLI, and analysis plugins
- **AI Agents:** [`docs/agent/README.md`](docs/agent/README.md) — token-efficient agent workflows, remote connections, and plugin schema references
- **Developers & Contributors:** [`docs/dev/README.md`](docs/dev/README.md) — Docker workspace (`cpp23-web`), `$WS_ROOT`, `ws-libs`, and `portmap` bootstrap, CMake presets, CI parity, and architecture/planning specs

## Quick Start & Running `scope-lab`

### Build & Verify the Current Phase 0 Checkout

First set up the Docker build workspace and shared libraries described in the [Developer & Contributor Guide](docs/dev/README.md), then run:

```bash
export WS_ROOT="${WS_ROOT:-$HOME/ws}"
scripts/build.sh debug
scripts/test.sh debug
scripts/ci.sh fast
```

### How `scoped`, `scope-cli`, and the Browser UI Will Run

Once implemented across the upcoming milestones, `scope-lab` will run in three progressive setups:

- **Phase 2 (Daemon & CLI with simulated hardware):** Run `scoped --driver mock` to start the daemon listening on `127.0.0.1:20700` (HTTP/WebSocket) and a `0660` Unix domain socket (`/run/scoped/scoped.sock`, with `$XDG_RUNTIME_DIR` and `/tmp` fallbacks), and interact with it via `scope-cli`.
- **Phase 3 (Browser UI):** Open the bundled SolidJS UI served directly by `scoped` at `http://127.0.0.1:20700`, or run the hot-reload (HMR) dev server via `scripts/dev_ui.sh` on `127.0.0.1:20710` (proxying `/api` and `/ws` to `127.0.0.1:20700`).
- **Phase 4 (Physical PicoScope 5444D MSO):** Build the host-native `pico-release` preset linked against `/opt/picoscope` (`libps5000a`) and run `scoped --driver pico` on the Linux host connected to the USB instrument.

## Canonical Command Set

Use these repository wrapper scripts for all build, test, lint, UI, and port-reservation tasks (all offline C++23 and UI commands automatically run inside the `cpp23-web` container when invoked on the host):

```bash
# C++23 daemon, CLI & benchmarks
scripts/build.sh <preset>                           # debug | minimal | dev-asan | dev-tsan | clang-tidy | bench-release | pico-release
scripts/test.sh <preset>                            # unit/component test suites for <preset>
scripts/lint.sh                                     # dependency & path checks + code formatting & static analysis (clang-format, clang-tidy)
scripts/bench.sh                                    # builds bench-release and runs benchmarks in tests/bench/
scripts/clean.sh [preset]                           # removes build/<preset>/ (or all build/)
scripts/portmap.sh <claim|release|list|get|check>   # host portmap 1.2+ port reservation wrapper

# Browser UI
scripts/generate_ui.sh                              # generates TypeScript wire types from schemas/*.schema.json -> ui/src/types/generated/
scripts/lint_ui.sh                                  # dependency & path checks + Biome formatting/linting + TypeScript typecheck
scripts/test_ui.sh [e2e]                            # UI unit/component tests (Vitest); pass `e2e` for browser end-to-end tests (Playwright)
scripts/build_ui.sh                                 # generates types, typechecks, and builds production UI -> ui/dist/ (<= 250 KB gzipped JS)
scripts/dev_ui.sh                                   # claims port 20710 via portmap and starts the Vite HMR dev server proxied to 127.0.0.1:20700

# Local CI check (matches .github/workflows/ci.yml)
scripts/ci.sh [fast|deep]                           # fast (quick build/lint/test suite, default) | deep (full cross-compiler, benchmark & E2E suite)
```

## Additional References

- [API Projection](docs/api_projection.md) — REST `/api/v1/*` routes, binary WebSocket framing, and error codes
- [Services & Resources Register](docs/services.md) — reserved local ports (`20700` / `20710`), Unix socket paths, and auth environment variables
- [Agent Guide](AGENTS.md) — repository conventions, C++23 build rules, and feature toggles
- [CODEOWNERS](CODEOWNERS) — review ownership for hardware and acquisition components
