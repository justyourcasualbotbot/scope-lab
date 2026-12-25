# scope-lab

Offline-buildable C++23 PicoScope 5444D MSO mixed-signal oscilloscope daemon (`scoped`), token-efficient CLI (`scope-cli`), and SolidJS browser UI (`ui/`).

> **Project Status:** The core C++23 mixed-signal engine (configuration, simulated hardware driver, high-throughput acquisition, analysis pipeline, and HTTP/WebSocket/Unix-socket transport) and built-in measurement plugins (`basic_voltage`, `timing_edges`, `gpio_events`) are complete and run in the `scoped` daemon; `scope-cli`, browser UI, standalone release tarballs, and physical PicoScope 5444D MSO driver are arriving next.
>
> **What You Can Try Today:** `scope-cli` and release packages do not exist yet, but developers can build and run the daemon with simulated hardware: `scripts/build.sh debug`, then `build/debug/scoped --driver mock` serves the API on `127.0.0.1:20700`. Evaluators with the developer workspace configured can try the engine today: call the live REST and WebSocket API with `curl` by following [`tests/stage_2_1_user_test.md`](tests/stage_2_1_user_test.md), run the measurement plugins interactively with [`tests/stage_1_3_user_test.md`](tests/stage_1_3_user_test.md), or run `scripts/test.sh debug -L integration` and `scripts/bench.sh`.

## Documentation Map

- **End Users:** [`docs/user/README.md`](docs/user/README.md) — installation, PicoScope hardware setup, SSH/LAN remote access, Web UI, CLI, and analysis plugins
- **AI Agents:** [`docs/agent/README.md`](docs/agent/README.md) — token-efficient agent workflows, remote connections, and plugin schema references
- **Developers & Contributors:** [`docs/dev/README.md`](docs/dev/README.md) — Docker workspace (`cpp23-web`), `$WS_ROOT`, `ws-libs`, and `portmap` bootstrap, CMake presets, CI parity, and architecture/planning specs

## End-User Quick Start (No Docker Required)

End users and their AI agents do **not** need Docker, Node.js, CMake, `$WS_ROOT`, or `portmap` to install or run `scope-lab`.

Standalone Linux release tarballs (`scope-lab-vX.Y.Z-linux-x86_64.tar.gz`) begin publishing on GitHub Releases at **`v0.1.0`**. Each tarball bundles:

- `scoped` daemon and `scope-cli` (with `scope` symlink)
- Pre-built static browser UI assets (bundled starting at `v0.2.0`)
- Default configs and the `ps5444d_mso.json` profile
- `99-picoscope.rules` (USB udev rule) and `scoped.service` (optional systemd unit)
- `skills/scope-ops/` (drop-in skill folder for AI agents)
- `./install.sh [--user|--system|--cli-only]` installer

> **Not Yet Published:** Release tarballs are not yet published. The 3-line snippet below previews the planned `v0.1.0+` install and run flow after extracting a release tarball:

```bash
./install.sh --user             # Install daemon, CLI, UI assets, configs, and skills/scope-ops/ into ~/.local
./install.sh --cli-only --user  # Remote agent servers: install only scope-cli/scope and skills/scope-ops/
scoped --driver mock            # Start scoped with simulated hardware on 127.0.0.1:20700 (no portmap required)
```

### How `scoped`, `scope-cli`, and the Browser UI Will Run

Once implemented across the upcoming release milestones, `scope-lab` will run in three progressive setups:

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
scripts/build.sh <preset>                           # debug | minimal | dev-asan | dev-tsan | clang-tidy | bench-release | pico-release
scripts/test.sh <preset> [ctest-args...]            # unit/component test suites for <preset>
scripts/lint.sh                                     # dependency & path checks + code formatting & static analysis (clang-format, clang-tidy)
scripts/bench.sh                                    # builds bench-release and runs benchmarks in tests/bench/
scripts/clean.sh [preset]                           # removes build/<preset>/ (or all build/)
scripts/portmap.sh <claim|release|list|get|check>   # host portmap 1.2+ port reservation wrapper

# Browser UI
scripts/generate_ui.sh                              # generates TypeScript wire types from schemas/*.schema.json -> ui/src/types/generated/
scripts/lint_ui.sh                                  # dependency & path checks + Biome formatting/linting + TypeScript typecheck
scripts/test_ui.sh [e2e]                            # UI unit/component tests (Vitest); pass `e2e` for browser end-to-end tests (Playwright)
scripts/build_ui.sh                                 # generates types, typechecks, and builds production UI -> ui/dist/ (<= 250 KB gzipped JS)
scripts/dev_ui.sh                                   # claims port 20710 via portmap and starts the Vite HMR placeholder scaffold

# Local CI check (matches .github/workflows/ci.yml)
scripts/ci.sh [fast|deep]                           # fast (quick build/lint/test suite, default) | deep (full cross-compiler, benchmark & E2E suite)
```

## Additional References

- [API Projection](docs/api_projection.md) — REST `/api/v1/*` routes, binary WebSocket framing, and error codes
- [Services & Resources Register](docs/services.md) — reserved local ports (`20700` / `20710`), Unix socket paths, and auth environment variables
- [Agent Guide](AGENTS.md) — repository conventions, C++23 build rules, and feature toggles
- [CODEOWNERS](CODEOWNERS) — review ownership for hardware and acquisition components
