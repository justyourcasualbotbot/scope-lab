# `gpio_events` — Digital MSO & Analog Schmitt-Trigger Edge Analysis

`gpio_events` summarizes logic activity — edge counts, shortest and longest HIGH/LOW pulse widths, duty cycle, and a compact run-length-encoded (RLE) transition log — across either hardware MSO digital pins (`D0–D15`) or a software Schmitt-triggered analog channel (`A–D`).

- **Plugin ID:** `gpio_events`
- **Category:** Measurement (`measurement`)
- **Version:** `0.1.0`
- **Related:** [Plugins Overview](overview.md) | [Agent Reference](../../agent/plugins/gpio_events.md)

---

## When to Use `gpio_events`

- **Multi-pin GPIO & control-line audits:** Inspect reset lines, chip selects, interrupt strobes, and handshake pins across `PORT0` (`D0–D7`) and `PORT1` (`D8–D15`) in one call.
- **Glitch & pulse-width verification:** Catch unexpected short pulses via `min_high_pulse_ns` / `min_low_pulse_ns` or verify watchdog/debounce timing via `max_high_pulse_ns` / `max_low_pulse_ns`.
- **Noisy analog logic lines:** When MSO digital probes are not connected — or when an analog signal has ringing, slow edges, or ground bounce — switch to `source: "analog"` with explicit `(v_low, v_high)` Schmitt hysteresis to extract clean digital transitions.

---

## Two Input Modes

### 1. Hardware MSO Digital Mode (`source: "digital"`, default)

Reads hardware-sampled 1-bit digital streams directly from enabled MSO ports:
- `PORT0` provides pins `0`–`7` (`D0`–`D7`).
- `PORT1` provides pins `8`–`15` (`D8`–`D15`).

If you omit `pins`, `gpio_events` automatically inspects every pin on all MSO ports enabled in the capture (`D0–D7` if only `PORT0` is enabled, `D8–D15` if only `PORT1` is enabled, or `D0–D15` if both are enabled). Pass `pins: [0, 3, 8]` to inspect only the specific pins you care about.

### 2. Analog Schmitt-Trigger Mode (`source: "analog"`)

Converts an analog channel (`"A"`, `"B"`, `"C"`, or `"D"`) into a clean logic stream using software Schmitt-trigger hysteresis:
- Transitions **LOW -> HIGH** when voltage reaches or exceeds `v_high`.
- Transitions **HIGH -> LOW** when voltage drops to or below `v_low`.
- Ignores mid-band noise and chatter between `v_low` and `v_high` (for example, `v_low: 1.0`, `v_high: 2.0` on a `3.3 V` GPIO line).

---

## Parameters

Pass a JSON object in `params`. Unknown keys and mismatched mode parameters (such as passing `pins` in `"analog"` mode, or `v_low`/`v_high`/`channel` in `"digital"` mode) are rejected with `InvalidPluginParams`.

| Parameter | Type | Mode | Required | Default | Constraints |
|---|---|---|---|---|---|
| `source` | `string` | Both | No | `"digital"` | `"digital"` or `"analog"` |
| `pins` | `integer[]` | `digital` only | No | All pins on enabled MSO ports | Non-empty array of unique integers `0..15` |
| `channel` | `string` | `analog` only | Yes (analog) | — | `"A"`, `"B"`, `"C"`, or `"D"` |
| `v_low` | `number` | `analog` only | Yes (analog) | — | Finite voltage; must satisfy `v_low < v_high` |
| `v_high` | `number` | `analog` only | Yes (analog) | — | Finite voltage; must satisfy `v_high > v_low` |
| `max_rle_events` | `integer` | Both | No | `1024` | Integer in `1..100000` (caps `rle_summary` per channel) |

---

## Example Usage

> **Note:** HTTP and CLI endpoints below reflect the [API Projection](../../api_projection.md); the `scoped` HTTP server and `scope-cli` executable are coming soon.

### Hardware MSO Pins (`POST /api/v1/analyze`)

Inspect `D0`, `D3` (on `PORT0`), and `D8` (on `PORT1`):

```json
{
  "capture_id": "gpio_burst",
  "plugin": "gpio_events",
  "params": {
    "source": "digital",
    "pins": [0, 3, 8],
    "max_rle_events": 1024
  }
}
```

### Analog Schmitt-Trigger Mode (`POST /api/v1/analyze`)

Extract noise-immune logic events from analog channel `A` with `1.0 V` / `2.0 V` hysteresis:

```json
{
  "capture_id": "gpio_burst",
  "plugin": "gpio_events",
  "params": {
    "source": "analog",
    "channel": "A",
    "v_low": 1.0,
    "v_high": 2.0
  }
}
```

### CLI *(Upcoming Syntax)*

```bash
# Inspect specific MSO pins
scope-cli analyze gpio_burst --plugin gpio_events \
  --params '{"pins":[0,3,8]}'

# Schmitt-trigger noisy 3.3 V signal on Channel A
scope-cli analyze gpio_burst --plugin gpio_events \
  --params '{"source":"analog","channel":"A","v_low":1.0,"v_high":2.0}'
```

---

## Reading the Output

### Example Response (Digital MSO Mode)

```json
{
  "capture_id": "gpio_burst",
  "plugin": "gpio_events",
  "kind": "measurement",
  "duration_us": 29.5,
  "measurements": {
    "source": "digital",
    "sample_count": 2048,
    "max_rle_events": 1024,
    "channels": [
      {
        "name": "D3",
        "pin": 3,
        "initial_level": false,
        "final_level": false,
        "rising_edges": 3,
        "falling_edges": 3,
        "total_edges": 6,
        "min_high_pulse_ns": 2000.0,
        "max_high_pulse_ns": 8000.0,
        "min_low_pulse_ns": 8000.0,
        "max_low_pulse_ns": 10000.0,
        "duty_cycle_pct": 7.32421875,
        "rle_truncated": false,
        "rle_summary": [
          { "timestamp_ns": 0, "level": false },
          { "timestamp_ns": 20000, "level": true },
          { "timestamp_ns": 22000, "level": false },
          { "timestamp_ns": 30000, "level": true },
          { "timestamp_ns": 35000, "level": false },
          { "timestamp_ns": 45000, "level": true },
          { "timestamp_ns": 53000, "level": false }
        ]
      }
    ]
  },
  "warnings": []
}
```

### Top-Level `measurements` Fields

| Field | Type | Meaning |
|---|---|---|
| `source` | `string` | `"digital"` or `"analog"`. |
| `sample_count` | `integer` | Number of samples analyzed in the slice. |
| `max_rle_events` | `integer` | Effective RLE transition limit applied per channel. |
| `channels` | `object[]` | One summary object per inspected pin (digital mode) or for the single analog channel (analog mode). |

### Per-Channel Entry Fields (`channels[]`)

| Field | Type | Unit | Meaning |
|---|---|---|---|
| `name` | `string` | — | `"D0"`–`"D15"` in digital mode, or `"A"`–`"D"` in analog mode. |
| `pin` | `integer` | — | Digital mode only: MSO pin index (`0..15`). |
| `channel` | `string` | — | Analog mode only: analog channel (`"A"`–`"D"`). |
| `v_low` / `v_high` | `number` | `V` | Analog mode only: Schmitt lower and upper thresholds used. |
| `initial_level` | `boolean` | — | Logic level at the first sample of the slice (`false` = LOW, `true` = HIGH). |
| `final_level` | `boolean` | — | Logic level at the last sample of the slice. |
| `rising_edges` | `integer` | count | Total LOW -> HIGH transitions across the **entire** slice. |
| `falling_edges` | `integer` | count | Total HIGH -> LOW transitions across the **entire** slice. |
| `total_edges` | `integer` | count | `rising_edges + falling_edges`. |
| `min_high_pulse_ns` | `number \| null` | `ns` | Shortest complete HIGH pulse (rising -> falling); `null` if no complete HIGH pulse occurred. |
| `max_high_pulse_ns` | `number \| null` | `ns` | Longest complete HIGH pulse (rising -> falling); `null` if none. |
| `min_low_pulse_ns` | `number \| null` | `ns` | Shortest complete LOW pulse (falling -> rising); `null` if no complete LOW pulse occurred. |
| `max_low_pulse_ns` | `number \| null` | `ns` | Longest complete LOW pulse (falling -> rising); `null` if none. |
| `duty_cycle_pct` | `number` | `%` | Percentage of samples spent HIGH across the slice (`0.0–100.0`). |
| `rle_truncated` | `boolean` | — | `true` if `1 + total_edges > max_rle_events` (so `rle_summary` was capped). |
| `rle_summary` | `array<{timestamp_ns, level}>` | `ns` | Compact event timeline starting with the initial state at `t_start_ns`, followed by transitions up to `max_rle_events` entries. |

---

## Tuning `max_rle_events`

`max_rle_events` (default `1024`, valid `1..100000`) bounds the size of each channel's `rle_summary` array so high-frequency clocks do not flood JSON responses:

- **Metrics stay exact even when truncated:** When a fast pin exceeds `max_rle_events`, `rle_truncated` becomes `true` and a warning is emitted (`RLE summary for D0 truncated to max_rle_events (1024); total events: ...`), but `rising_edges`, `falling_edges`, `total_edges`, `min_*`/`max_*` pulse widths, and `duty_cycle_pct` **always reflect every sample in the slice**.
- **Want the full transition list?** Either raise `max_rle_events` (up to `100000`) or pass a narrower `[t_start_ns, t_end_ns]` viewport window around the burst of interest.
- **Only need counts and pulse widths?** Lower `max_rle_events` (e.g. `1` or `16`) for minimal response size.

---

## Common Errors

| Error Code | HTTP | Cause | How to Fix |
|---|---|---|---|
| `MissingInputChannel` | `400` | No MSO digital ports were enabled (digital mode), a pin's port (`PORT0` for `0..7`, `PORT1` for `8..15`) was disabled, or the requested analog `channel` was disabled. | Enable the required MSO port or analog channel in your capture config and re-capture. |
| `InvalidPluginParams` | `400` | Mixing `digital` and `analog` parameters, missing `channel`/`v_low`/`v_high` in analog mode, `v_low >= v_high`, duplicate/out-of-range `pins`, or `max_rle_events` outside `1..100000`. | Follow the mode rules in the [Parameters](#parameters) table above. |
| `InvalidViewport` | `400` | The requested `[t_start_ns, t_end_ns]` window is invalid (`t_start_ns >= t_end_ns`) or does not overlap the capture's recorded time span. | Ensure `t_start_ns < t_end_ns` and widen `[t_start_ns, t_end_ns]` to overlap the capture. |
| `PluginDisabled` | `403` | `gpio_events` is compiled in but excluded from `enabled_plugins`. | Add `"gpio_events"` to `enabled_plugins` in `config/systems/analysis.json` or `config/user.config.json`. |
| `PluginNotFound` | `404` | `scoped` was built without `gpio_events`. | Rebuild with `-DSCOPED_ENABLE_PLUGINS=ON -DSCOPED_PLUGIN_GPIO_EVENTS=ON`. |
| `CaptureNotFound` | `404` | The given `capture_id` does not exist. | Check `GET /api/v1/captures` or take a new capture. |
| `PluginExecutionFailed` | `500` | An unexpected internal error occurred while running the plugin. | Inspect the error message, verify the capture data is valid, and retry. |
