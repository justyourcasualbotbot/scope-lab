# scope-lab — User Documentation

Task-oriented guides for embedded firmware engineers installing, configuring, and operating `scope-lab` (`scoped`, `scope-cli`, and the browser UI).

- Looking to build from source or contribute? See the [Developer & Contributor Guide](../dev/README.md).
- Looking for compact, token-efficient references for AI coding agents? See [Agent Documentation](../agent/README.md).
- For the project overview and quick start, return to the [Project README](../../README.md).

> **Status:** `scoped` can be built from source and run with simulated hardware; `scope-cli`, release packages, and the live browser UI are coming soon. Evaluators with the developer workspace configured can call the live REST and WebSocket API today by following [`tests/stage_2_1_user_test.md`](../../tests/stage_2_1_user_test.md), or try the measurement plugins with [`tests/stage_1_3_user_test.md`](../../tests/stage_1_3_user_test.md) — see the [Project README](../../README.md) for the full overview.
>
> **Note:** Guides marked **Planned — coming soon** below will be published as their corresponding features arrive. Planned file paths are shown in code formatting until available so this index contains zero broken links.

## Getting Started (`docs/user/getting-started/`)

| Guide | Status | Scope |
|---|---|---|
| `getting-started/overview.md` | Planned — coming soon | What `scope-lab` does, architecture at a glance, and typical mixed-signal workflows |
| `getting-started/installation.md` | Planned — coming soon | Installing `scoped` & `scope-cli`, systemd service setup, and `~/.config/scoped/cli.json` profiles |
| `getting-started/hardware-picoscope.md` | Planned — coming soon | Host-native `/opt/picoscope` (`libps5000a`), `99-picoscope.rules` udev setup, `pico-release`, and PicoScope 7 USB handoff |
| `getting-started/remote-access.md` | Planned — coming soon | SSH reverse tunnels (TCP `20700` & UDS), `~/.ssh/config` snippets, LAN HTTPS/TLS, and `allowed_cidrs` |

## Operation (`docs/user/operation/`)

| Guide | Status | Scope |
|---|---|---|
| `operation/web-ui-guide.md` | Planned — coming soon | Analog & D0–D15 traces, rulers, `Full Detail / Agent View` ghost overlays, `Observe / Manual` lock, and LAN token sign-in |
| `operation/cli-guide.md` | Planned — coming soon | Every `scope-cli` subcommand, examples, viewport slicing, and remote `/raw` export |
| `operation/troubleshooting.md` | Planned — coming soon | Common wire error codes, USB busy recovery, lock timeouts, probe attenuation, and clipping diagnostics |

## Analysis & Protocol Plugins (`docs/user/plugins/`)

Every plugin ships with both a human user guide here and a matching AI agent reference under `docs/agent/plugins/`.

| Guide | Category | Status | Scope |
|---|---|---|---|
| [`plugins/overview.md`](plugins/overview.md) | Core | **Available** | Enabling/disabling plugins at build (`SCOPED_PLUGIN_*`) and runtime (`enabled_plugins`) |
| [`plugins/basic_voltage.md`](plugins/basic_voltage.md) | Measurement | **Available** | Analog rail measurements (`v_min`, `v_max`, `v_pp`, `v_mean`, `v_rms`, `v_ac_rms`, clipping) |
| [`plugins/timing_edges.md`](plugins/timing_edges.md) | Measurement | **Available** | Frequency, period, duty cycle, rise/fall times, and 2-channel `delta_t_ns` phase/skew |
| [`plugins/gpio_events.md`](plugins/gpio_events.md) | Measurement | **Available** | 16-channel MSO & analog Schmitt edge counts, pulse widths, and RLE summaries |
| `plugins/diff_channel.md` | Math | Planned — coming soon | Differential math channel (`A - B`) for CAN, RS-485, and floating signals |
| `plugins/decode_uart.md` | Protocol Decoder | Planned — coming soon | UART serial protocol decoder (baud, data/parity/stop bits, framing & parity errors) |
| `plugins/decode_spi.md` | Protocol Decoder | Planned — coming soon | SPI Modes 0–3 multi-byte decoder (`CS`, `CLK`, `MOSI`, `MISO`) |
| `plugins/decode_can.md` | Protocol Decoder | Planned — coming soon | CAN 2.0A/B decoder (IDs, DLC, payload bytes, bit-stuffing, ACK & CRC flags) |

## Available Reference Docs

- [Project README](../../README.md) — project status, documentation map, quick start, and canonical commands
- [Developer & Contributor Guide](../dev/README.md) — building from source, Docker workspace setup, CMake presets, and CI checks
- [API Projection](../api_projection.md) — REST endpoints, binary WebSocket frame layout, and wire error codes
- [Services & Resources Register](../services.md) — local ports (`20700` / `20710`), Unix socket paths, auth env vars, and hardware allocations
