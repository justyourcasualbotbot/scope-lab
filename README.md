# scope-lab

Offline-buildable C++23 PicoScope 5444D MSO mixed-signal oscilloscope daemon (`scoped`), token-efficient CLI (`scope-cli`), and SolidJS browser UI (`ui/`).

> **Work in progress:** `scope-lab` is still being built and is not ready for general use. There are no releases, it works with a simulated oscilloscope only, and anything may change.
>
> **Project Status:** The `scoped` daemon, its browser UI and the `scope-cli` client work with simulated hardware: live view, captures, measurement plugins (`basic_voltage`, `timing_edges`, `gpio_events`), HTTP/WebSocket/Unix-socket API, and remote access. The PicoScope 5444D MSO driver comes next.
>
> **Try it:** build with `scripts/build.sh debug`, start `build/debug/scoped --driver mock`, then run `build/debug/scope-cli capture`. The [Overview](docs/user/getting-started/overview.md) explains the parts and shows a first session.

## Documentation Map

- **End Users:** [`docs/user/README.md`](docs/user/README.md) — installation, PicoScope hardware setup, SSH/LAN remote access, Web UI, CLI, and analysis plugins
- **AI Agents:** [`docs/agent/README.md`](docs/agent/README.md) — token-efficient agent workflows, remote connections, and plugin schema references
- **Developers & Contributors:** [`docs/dev/README.md`](docs/dev/README.md) — Docker workspace (`cpp23-web`), `$WS_ROOT`, `ws-libs`, and `portmap` bootstrap, CMake presets, CI parity, and architecture/planning specs

## End-User Quick Start (No Docker Required)

End users and their AI agents do **not** need Docker, Node.js, CMake, `$WS_ROOT`, or `portmap` to install or run `scope-lab`.

`scripts/package_release.sh` builds a standalone Linux tarball (`scope-lab-vX.Y.Z-linux-x86_64.tar.gz`) that bundles:

- `scoped` daemon and `scope-cli` (with `scope` symlink)
- The pre-built browser UI, which `scoped` serves itself ([guide](docs/user/operation/web-ui-guide.md))
- Default configs and the `ps5444d_mso.json` profile
- `scoped.service` (optional systemd unit); the USB udev rule `99-picoscope.rules` follows at `v0.3.0`
- `skills/scope-ops/` (drop-in skill folder for AI agents)
- `./install.sh [--user|--system|--cli-only]` installer

No tarballs are published. After building and extracting one (full steps in the [installation guide](docs/user/getting-started/installation.md)):

```bash
./install.sh --user             # Install daemon, CLI, UI assets, configs, and skills/scope-ops/ into ~/.local
./install.sh --cli-only --user  # Remote agent servers: install only scope-cli/scope and skills/scope-ops/
scoped --driver mock            # Start scoped with simulated hardware on 127.0.0.1:20700 (no portmap required)
```

### Version Milestones

- **`v0.1.0` — Daemon & CLI with simulated hardware:** Run `scoped --driver mock` to start the daemon listening on `127.0.0.1:20700` (HTTP/WebSocket) and a `0660` Unix domain socket (`/run/scoped/scoped.sock`, with `$XDG_RUNTIME_DIR` and `/tmp` fallbacks), and interact with it via `scope-cli`.
- **`v0.2.0` — Browser UI:** Open the bundled static SolidJS UI served directly by `scoped` at `http://127.0.0.1:20700` (or, for UI contributors, run the hot-reload dev server via `scripts/dev_ui.sh` on `127.0.0.1:20710`, proxying `/api` and `/ws` to `127.0.0.1:20700`).
- **`v0.3.0` — Physical PicoScope 5444D MSO:** Install the Linux PicoSDK 5000A runtime (`/opt/picoscope`, `libps5000a`) and `99-picoscope.rules` on the host connected to the USB instrument, then run `scoped --driver pico` (from the hardware-enabled release binary or host-native `pico-release` build).

## Developer Quick Start (Building From Source — Requires Docker Workspace)

This section is for **developers and contributors** building, testing, or extending `scope-lab` from source. First follow the [Developer & Contributor Guide](docs/dev/README.md) to set up Docker, `$WS_ROOT`, `ws-workspaces/cpp23-web`, `ws-libs`, and `portmap` (`>= 1.2.0`), then build and verify the current checkout:

```bash
export WS_ROOT="${WS_ROOT:-$HOME/ws}"
scripts/build.sh debug
scripts/test.sh debug
scripts/ci.sh fast
```

### Canonical Command Set

Use these repository wrapper scripts for all build, test, lint, UI, and port-reservation tasks (all offline C++23 and UI commands automatically run inside the `cpp23-web` container when invoked on the host):

```bash
# C++23 daemon, CLI & benchmarks
scripts/build.sh <preset>                           # debug | minimal | dev-asan | dev-tsan | clang-tidy | bench-release | release | pico-release
scripts/test.sh <preset> [ctest-args...]            # unit/component test suites for <preset>
scripts/lint.sh                                     # dependency & path checks + code formatting & static analysis (clang-format, clang-tidy)
scripts/bench.sh                                    # builds bench-release and runs benchmarks in tests/bench/
scripts/package_release.sh                          # builds the end-user tarball -> build/package/
scripts/clean.sh [preset]                           # removes build/<preset>/ (or all build/)
scripts/portmap.sh <claim|release|list|get|check>   # host portmap 1.2+ port reservation wrapper

# Browser UI
scripts/generate_ui.sh                              # generates TypeScript wire types from schemas/*.schema.json -> ui/src/types/generated/
scripts/lint_ui.sh                                  # dependency & path checks + Biome formatting/linting + TypeScript typecheck
scripts/test_ui.sh [e2e]                            # UI unit/component tests (Vitest); pass `e2e` for browser end-to-end tests (Playwright)
scripts/build_ui.sh                                 # generates types, typechecks, and builds production UI -> ui/dist/ (<= 250 KB gzipped JS)
scripts/dev_ui.sh                                   # claims port 20710 via portmap and starts the Vite dev server
scripts/demo.sh start|stop|logs                     # built page with a simulated oscilloscope on port 20710 (instead of dev_ui.sh)

# Local CI check (matches .github/workflows/ci.yml)
scripts/ci.sh [fast|deep]                           # fast (quick build/lint/test suite, default) | deep (full cross-compiler, benchmark & E2E suite)
```

## Additional References

- [API Projection](docs/api_projection.md) — REST `/api/v1/*` routes, binary WebSocket framing, and error codes
- [Services & Resources Register](docs/services.md) — reserved local ports (`20700` / `20710`), Unix socket paths, and auth environment variables
- [Agent Guide](AGENTS.md) — repository conventions, C++23 build rules, and feature toggles
- [CODEOWNERS](CODEOWNERS) — review ownership for hardware and acquisition components
