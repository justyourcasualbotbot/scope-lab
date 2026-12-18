# Analysis & Protocol Plugins Overview

Analysis plugins let you extract calibrated voltage statistics, edge timing, digital GPIO transitions, derived math channels, and protocol frames from any captured waveform in `scope-lab` — without re-arming the oscilloscope or disturbing live acquisition.

For the full list of user guides, see [User Documentation](../README.md). If you are a developer or AI coding agent adding a new plugin, see the [Plugin Authoring Guide](../../agent/plugins/authoring-guide.md).

---

## How Plugins Work

Every `scope-lab` plugin is **read-only and stateless**:

- **Operates on stored captures:** Plugins read directly from a capture in the RAM ring buffer or transparently reload an older persisted `.bin` + `.json` capture from disk. Running a plugin never modifies capture data or interrupts oscilloscope hardware.
- **Optional time-window slicing:** Every analysis request accepts optional `[t_start_ns, t_end_ns]` bounds (in nanoseconds relative to the trigger at `t = 0`) so you can isolate a single burst, power-up ramp, or protocol packet inside a longer capture.
- **Three plugin categories:**
  - **Measurement (`measurement`):** Computes structured numeric metrics and summaries (voltage rails, frequency, duty cycle, rise/fall times, phase skew, GPIO pulse widths and edge counts).
  - **Math (`math`):** Produces a derived analog waveform channel (such as `A - B` differential voltage) for further inspection or decoding.
  - **Protocol Decoder (`decoder`):** Parses serial bus transitions into timestamped frames with error flags (such as UART, SPI, and CAN).

---

## Two-Level Opt-In: Build-Time & Runtime Control

`scope-lab` controls plugin availability at **two independent levels** so lightweight builds can omit unused code completely while operators can still enable or restrict compiled plugins on the fly.

### Level 1 — Build-Time CMake Toggles

Each built-in plugin has a dedicated CMake option (`SCOPED_PLUGIN_<NAME>`), gated by the master switch `SCOPED_ENABLE_PLUGINS` (default `ON`):

| CMake Option | Plugin ID | Default (`debug` / standard) | `minimal` Preset |
|---|---|---|---|
| `SCOPED_PLUGIN_BASIC_VOLTAGE` | `basic_voltage` | `ON` | `OFF` |
| `SCOPED_PLUGIN_TIMING_EDGES` | `timing_edges` | `ON` | `OFF` |
| `SCOPED_PLUGIN_GPIO_EVENTS` | `gpio_events` | `ON` | `OFF` |
| `SCOPED_PLUGIN_DIFF_CHANNEL` | `diff_channel` | `ON` *(coming soon)* | `OFF` |
| `SCOPED_PLUGIN_DECODE_UART` | `decode_uart` | `ON` *(coming soon)* | `OFF` |
| `SCOPED_PLUGIN_DECODE_SPI` | `decode_spi` | `ON` *(coming soon)* | `OFF` |
| `SCOPED_PLUGIN_DECODE_CAN` | `decode_can` | `ON` *(coming soon)* | `OFF` |

- In the `minimal` build preset (`SCOPED_ENABLE_PLUGINS=OFF`), zero built-in plugins are compiled or linked.
- Requesting a plugin that was not compiled into the binary returns **`PluginNotFound`** (HTTP `404`).
- Until the 4 upcoming plugins (`diff_channel`, `decode_uart`, `decode_spi`, `decode_can`) are implemented, `ListPlugins` only returns the 3 implemented plugins (`basic_voltage`, `timing_edges`, `gpio_events`), and requesting any of the 4 upcoming IDs returns **`PluginNotFound`** (not `PluginDisabled`).

### Level 2 — Runtime Allowlist (Hot-Reloadable, No Restart Required)

Even when a plugin is compiled in, `scoped` only executes plugins listed in the `analysis` configuration's `enabled_plugins` allowlist.

Defaults live in `config/systems/analysis.json`:

```json
{
  "values": {
    "enabled_plugins": [
      "basic_voltage",
      "timing_edges",
      "gpio_events",
      "diff_channel",
      "decode_uart",
      "decode_spi",
      "decode_can"
    ],
    "max_decoded_frames_per_call": 10000
  }
}
```

To customize which plugins are active on your bench without editing repository defaults, place an override in `config/user.config.json`:

```json
{
  "analysis": {
    "enabled_plugins": ["basic_voltage", "timing_edges"],
    "max_decoded_frames_per_call": 5000
  }
}
```

- **Hot-reloadable:** Both `enabled_plugins` and `max_decoded_frames_per_call` (`1` to `1,000,000`, default `10,000`) apply live when edited — **no daemon restart is required**.
- **Strict validation:** Invalid types or out-of-range values are rejected atomically while keeping your previously active settings intact.
- **Disabled vs. missing:** Requesting a compiled plugin that you removed from `enabled_plugins` returns **`PluginDisabled`** (HTTP `403`), making it easy to distinguish a runtime policy block from a missing build feature (`PluginNotFound`, HTTP `404`).

---

## Discovering & Running Plugins

> **Availability note:** The analysis engine and built-in measurement plugins below are implemented and ready. The HTTP/WebSocket daemon (`scoped`) and command-line client (`scope-cli`) are coming soon; examples below show the target REST and CLI syntax from the [API Projection](../../api_projection.md).

- **Discover compiled & enabled plugins (including live parameter schemas):**
  - REST API *(upcoming)*: `GET /api/v1/capabilities` (includes every compiled plugin's `id`, `kind`, `version`, `compiled`, `enabled`, `description`, and JSON Schema `params_schema`).
  - CLI *(upcoming)*: `scope-cli capabilities`
- **Run a plugin on a capture:**
  - REST API *(upcoming)*: `POST /api/v1/analyze` with `{ "capture_id", "plugin", "params", "t_start_ns", "t_end_ns" }`.
  - CLI *(upcoming)*: `scope-cli analyze <capture_id> --plugin <id> --params '<json>'`

Every successful analysis returns a JSON response with `capture_id`, `plugin`, `kind`, `duration_us`, `measurements` (or `packets` for protocol decoders), and a `warnings` array (for non-fatal issues such as clipped ADC samples or truncated summaries).

---

## Available & Upcoming Plugins

| Plugin | Category | Status | Human Guide | Agent Reference | Summary |
|---|---|---|---|---|---|
| `basic_voltage` | Measurement | **Available** | [Basic Voltage Guide](basic_voltage.md) | [Agent Reference](../../agent/plugins/basic_voltage.md) | Min, max, peak-to-peak, DC mean, true RMS, AC-RMS ripple, and ADC clip counts |
| `timing_edges` | Measurement | **Available** | [Timing & Edges Guide](timing_edges.md) | [Agent Reference](../../agent/plugins/timing_edges.md) | Frequency, period, duty cycle, rise/fall times, and 2-channel `delta_t_ns` / `phase_deg` skew |
| `gpio_events` | Measurement | **Available** | [GPIO Events Guide](gpio_events.md) | [Agent Reference](../../agent/plugins/gpio_events.md) | MSO digital pins (`D0–D15`) or Schmitt-triggered analog edge counts, pulse widths, duty cycle, and RLE timeline |
| `diff_channel` | Math | Coming soon | `diff_channel.md` | `diff_channel.md` | Software differential math channel (`A - B`) for CAN, RS-485, and floating signals |
| `decode_uart` | Protocol Decoder | Coming soon | `decode_uart.md` | `decode_uart.md` | Asynchronous UART serial decoder with framing and parity error detection |
| `decode_spi` | Protocol Decoder | Coming soon | `decode_spi.md` | `decode_spi.md` | SPI Modes 0–3 multi-byte transaction decoder (`CS`, `CLK`, `MOSI`, `MISO`) |
| `decode_can` | Protocol Decoder | Coming soon | `decode_can.md` | `decode_can.md` | CAN 2.0A/B frame decoder with bit-stuffing, ACK, and CRC checks |

---

## Writing a New Plugin

Want to add a custom measurement, math channel, or protocol decoder? Start with the [Plugin Authoring Guide](../../agent/plugins/authoring-guide.md) for the stateless C++23 plugin interfaces, CMake registration macros, golden-fixture test expectations, and documentation checklist. For workspace setup and build instructions, see the [Developer & Contributor Guide](../../dev/README.md).
