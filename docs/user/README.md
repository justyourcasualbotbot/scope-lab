# scope-lab — User Documentation

Task-oriented guides for embedded firmware engineers installing, configuring, and operating `scope-lab` (`scoped`, `scope-cli`, and the browser UI).

For compact, token-efficient references designed for AI coding agents, see [Agent Documentation](../agent/README.md). For build commands and repository setup, see the project [README](../../README.md).

> **Note (Phase 0 Scaffold):** Guides marked **Planned** below are delivered alongside their owning feature stages and exercised at Gate 4. Planned paths are shown in code formatting until authored so this index contains zero broken links.

## Getting Started (`docs/user/getting-started/`)

| Guide | Status | Scope |
|---|---|---|
| `getting-started/overview.md` | Planned (Phase 2 / Stage `2.2`) | What `scope-lab` does, architecture at a glance, and typical mixed-signal workflows |
| `getting-started/installation.md` | Planned (Phase 2 / Stage `2.2`) | Installing `scoped` & `scope-cli`, systemd service setup, and `~/.config/scoped/cli.json` profiles |
| `getting-started/hardware-picoscope.md` | Planned (Phase 4 / Stage `4.1`) | Host-native `/opt/picoscope` (`libps5000a`), `99-picoscope.rules` udev setup, `pico-release`, and PicoScope 7 USB handoff |
| `getting-started/remote-access.md` | Planned (Phase 2 / Stage `2.2`) | SSH reverse tunnels (TCP `20700` & UDS), `~/.ssh/config` snippets, LAN HTTPS/TLS, and `allowed_cidrs` |

## Operation (`docs/user/operation/`)

| Guide | Status | Scope |
|---|---|---|
| `operation/web-ui-guide.md` | Planned (Phase 3 / Stage `3.2`) | Analog & D0–D15 traces, rulers, `Full Detail / Agent View` ghost overlays, `Observe / Manual` lock, and LAN token sign-in |
| `operation/cli-guide.md` | Planned (Phase 2 / Stage `2.2`) | Every `scope-cli` subcommand, examples, viewport slicing, and remote `/raw` export |
| `operation/troubleshooting.md` | Planned (Phase 3 / Stage `3.2`) | Common wire error codes, USB busy recovery, lock timeouts, probe attenuation, and clipping diagnostics |

## Analysis & Protocol Plugins (`docs/user/plugins/`)

Every plugin ships with both a human user guide here and a matching AI agent reference under `docs/agent/plugins/`.

| Guide | Tier | Status | Scope |
|---|---|---|---|
| `plugins/overview.md` | Core | Planned (Phase 1 / Stage `1.3`) | Enabling/disabling plugins at build (`SCOPED_PLUGIN_*`) and runtime (`enabled_plugins`) |
| `plugins/basic_voltage.md` | Tier 1 | Planned (Phase 1 / Stage `1.3`) | Analog rail measurements (`v_min`, `v_max`, `v_pp`, `v_mean`, `v_rms`, clipping) |
| `plugins/timing_edges.md` | Tier 1 | Planned (Phase 1 / Stage `1.3`) | Frequency, period, duty cycle, rise/fall times, and 2-channel `delta_t_ns` phase/skew |
| `plugins/gpio_events.md` | Tier 1 | Planned (Phase 1 / Stage `1.3`) | 16-channel MSO & analog Schmitt edge counts, pulse widths, and RLE summaries |
| `plugins/diff_channel.md` | Tier 1.5 | Planned (Phase 5 / Stage `5.1`) | Differential math channel (`A - B`) for CAN, RS-485, and floating signals |
| `plugins/decode_uart.md` | Tier 1.5 | Planned (Phase 5 / Stage `5.1`) | UART serial protocol decoder (baud, data/parity/stop bits, framing & parity errors) |
| `plugins/decode_spi.md` | Tier 1.5 | Planned (Phase 5 / Stage `5.1`) | SPI Modes 0–3 multi-byte decoder (`CS`, `CLK`, `MOSI`, `MISO`) |
| `plugins/decode_can.md` | Tier 1.5 | Planned (Phase 5 / Stage `5.1`) | CAN 2.0A/B decoder (IDs, DLC, payload bytes, bit-stuffing, ACK & CRC flags) |

## Available Reference Docs

- [Project README](../../README.md) — prerequisites, `portmap` port reservations, and canonical build/test scripts
- [API Projection](../api_projection.md) — REST endpoints, binary WebSocket frame layout, and wire error codes
- [Services & Resources Register](../services.md) — ports (`20700`/`20710`), UDS paths, auth env vars, and hardware allocations
