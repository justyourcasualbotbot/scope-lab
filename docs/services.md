# scope-lab — Services & Resources Register

**Status:** finalized for Doc 2 (`docs/project_understanding.md`) — update as new services/hardware are added.
**Current state on `dev`:** `scoped` (`scope-lab-api`) builds and serves the API with the mock driver: `build/debug/scoped --driver mock`. It also serves the browser UI from `ui/dist/`. `scripts/demo.sh start` runs both with a moving simulated signal on `127.0.0.1:20710`. `scope-cli` (`scope-lab-cli`) is built next to it: `build/debug/scope-cli status`.
**Scope:** single source of truth for services, network bindings, and hardware/device resource allocations.
**Port manager:** `portmap` (`justyourcasualbotbot/ops-toolkit`) — mandatory for all host/Docker-published/tunnel TCP ports; wrapper at `scripts/portmap.sh` (never vendored).
**Secrets rule:** never record passwords, API keys, or tokens here — name the env var or secret key only.

## 1. Services

| Service | Kind | Runtime / Host | Purpose | Depends on | Status |
|---|---|---|---|---|---|
| `scope-lab-api` (`scoped`) | C++23 daemon (Boost.Asio/Beast HTTP/HTTPS + binary WS + UDS) | Always on USB scope host (Host Linux for Phase 4 hardware; `$WS_ROOT/ws-workspaces/cpp23-web` for offline/CI `MockDriver`) | Owns exclusive USB oscilloscope access, capture/decimation engine, plugin execution, transport-agnostic `ApiDispatcher`, `AuthMiddleware`, static browser UI serving | `picoscope-hw` (when `PicoDriver` enabled) | implemented with `MockDriver` (real hardware in Phase 4) |
| `scope-lab-cli` (`scope-cli`, alias `scope`) | C++23 CLI executable | Scope host OR remote agent server / `cpp23-web` | Token-efficient agent/human CLI via `--unix` (`SCOPED_UNIX`), `--url` (`SCOPED_URL`), or `~/.config/scoped/cli.json` profiles | `scope-lab-api` | implemented |
| `scope-lab-dev-ui` | Vite + TypeScript + SolidJS dev server | `$WS_ROOT/ws-workspaces/cpp23-web` | Hot-reload browser UI development server (production UI is built to static assets served directly by `scope-lab-api`) | `scope-lab-api` | implemented (`scripts/dev_ui.sh`) |
| `scope-lab-demo` | systemd user unit (`scoped` with `MockDriver` and the built page) | Host Linux | Try the page without an oscilloscope: `scripts/demo.sh start\|stop\|restart\|status\|logs`. Uses the port and the `portmap` entry of `scope-lab-dev-ui`, so only one of the two can run | `build/debug/scoped`, `ui/dist/` | implemented |
| `picoscope-hw` | USB hardware instrument | Host USB (`/dev/bus/usb`, `/opt/picoscope/lib/libps5000a`) | PicoScope 5444D MSO (4 analog FlexRes ch + 16 MSO digital ch + AWG) | Host USB + `/opt/picoscope/lib` + udev rule | planned (Phase 4) |

## 2. Network, IPs & Ports

| Service / Container | Portmap `--app` | Host / IP / Subnet | Host Port | Container / Bind Port | Protocol | Exposure | Notes |
|---|---|---|---|---|---|---|---|
| `scope-lab-api` (`local` default / `lan` opt-in) | `scope-lab-api` | `127.0.0.1` (`local`) or LAN/VPN IP (`lan`) | `20700` | `20700` | TCP (HTTP/WS in `local`; HTTPS/WSS or `behind_tls_proxy: true` in `lan`) | localhost (`local`) / LAN-VPN CIDR allowlist (`lan`) | Reserved via `portmap claim --persistent --no-prompt` (`state=reserved, static`). SSH tunnels: forward `ssh -L 20700:127.0.0.1:20700 <user>@<host>`, reverse TCP `ssh -R 127.0.0.1:20700:127.0.0.1:20700 <user>@<server>`, or reverse UDS `ssh -o StreamLocalBindUnlink=yes -R /tmp/scoped.sock:/run/scoped/scoped.sock <user>@<server>`. `lan` refuses to bind without `SCOPED_API_TOKEN` + TLS/`behind_tls_proxy: true`. |
| `scope-lab-dev-ui` | `scope-lab-dev-ui` | `127.0.0.1` | `20710` | `20710` | TCP (HTTP/HMR) | localhost | Reserved via `portmap claim --persistent --no-prompt` (`state=reserved, static`); Docker bind `127.0.0.1:20710:20710` when running Vite inside `cpp23-web`; SSH tunnel: `ssh -L 20710:127.0.0.1:20710 <user>@<host>` |

### Portmap integration contract (required in `project_understanding.md` / `project_plan.md`)

- Wrapper: `scripts/portmap.sh` (installed via `~/.ops-toolkit/portmap/install.sh --into-project`; never vendor `portmap.py` into the repo).
- Claim before bind: run `./scripts/portmap.sh claim --app <app> --port <N> --pid $$ --no-prompt` before binding the HTTP/WS socket or launching a container with published host ports (promotes `reserved -> active` while preserving `persistent=true`).
- Collision & missing-tool handling: collision (exit `1`/`2`) is **fatal** (refuse to start and print `portmap`'s owner message); missing `portmap` (exit `3`) is **non-fatal** (warn loudly on stderr that the port is unregistered).
- Release on exit: run `./scripts/portmap.sh release --app <app>` on clean shutdown and error paths (reverts persistent ports to `state=reserved, pid=0`; use `--unreserve` only when permanently retiring/moving a port).
- Test isolation: any automated test exercising port claims MUST point `$PORTMAP_HOME` at a temporary directory (`mktemp -d`) so tests never pollute `~/.portmap/registry.json`.

## 3. MCU / Hardware Resources

MCU / hardware resources: none (host-side Linux instrument software; no custom MCU firmware or custom PCB).

## 4. Bus Addresses, Storage & Other Allocated Resources

| Category | Resource / Address | Assigned To | Scope / Bus | Notes |
|---|---|---|---|---|
| Unix domain socket | `/run/scoped/scoped.sock` (fallback `$XDG_RUNTIME_DIR/scoped/scoped.sock` → `/tmp/scoped-<uid>/scoped.sock`, mode `0660`) | `scope-lab-api` (`scoped`) <-> `scope-lab-cli` (`scope-cli`) | host local (or forwarded via `ssh -R`) | Default transport for `scope-cli`; overridable via `--unix`, `SCOPED_UNIX`, `~/.config/scoped/cli.json`, or `config/systems/transport.json` |
| CLI connection profiles | `~/.config/scoped/cli.json` | `scope-cli` | client host | Optional named connection profiles (`unix` / `url` / `token_env` / `tls_ca_cert`); never store plaintext tokens in shared files |
| Auth & connection env vars | `SCOPED_API_TOKEN` (daemon), `SCOPED_TOKEN` / `SCOPED_UNIX` / `SCOPED_URL` (CLI) | `AuthMiddleware` & `scope-cli` | runtime env | Names only — never commit token values; `SCOPED_API_TOKEN` mandatory in `transport.mode = "lan"` |
| USB device | VID `0x0CE9` (`PICO_VARIANT_INFO` = `"5444DMSO"`) | `PicoDriver` (`libps5000a`) | host USB | Exclusive USB ownership with runtime `release_hardware` / `acquire_hardware` handoff for PicoScope 7 |
| Vendor SDK path | `/opt/picoscope/include`, `/opt/picoscope/lib` (`libps5000a`) | `PicoDriver` (opt-in `-DSCOPED_DRIVER_PICO=ON`) | host-native | Host-native for Phase 4 hardware bring-up; CMake marks includes `SYSTEM` + configures `RPATH` |
| Capture storage dir | `var/captures` (default project-relative; overridable via `config/systems/acquisition.json` or `SCOPED_DATA_DIR`) | `CaptureStore` persistence queue; oldest captures deleted beyond `capture_storage_limit_mb` (10 GiB default) | host filesystem | Strict `data_dir` confinement (`/` and `..` forbidden over HTTP) |
| Workspace & libs cache | `$WS_ROOT/ws-libs`, `$WS_ROOT/ws-workspaces/cpp23-web` | Build / CI / test scripts | local `$WS_ROOT` | Shared libs linked via `deps.json` (never vendored into project source tree) |
| Reference SDK docs | `$WS_ROOT/ws-docs/` (PicoScope 5000A Series Programmer's Guide PDF — pending in `$WS_ROOT/ws-docs/TO_COLLECT.md`) | Hardware/driver developers | local `$WS_ROOT` | Tracked by reference only; never copied into repository |

## 5. Open Allocations (`TBD`)

None — all initial allocations settled in `docs/project_understanding.md`.
