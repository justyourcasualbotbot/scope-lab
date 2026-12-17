# `gpio_events` — Agent Schema Reference

- **ID:** `gpio_events`
- **Kind:** `measurement` (`PluginKind::Measurement`)
- **Version:** `0.1.0`
- **Description:** Detects edge counts, pulse widths, duty cycle, and compact RLE transitions across MSO digital pins (D0..D15) or a Schmitt-triggered analog channel.
- **CMake Toggle:** `SCOPED_ENABLE_PLUGINS=ON` + `SCOPED_PLUGIN_GPIO_EVENTS=ON` (`SCOPED_PLUGIN_IMPL_GPIO_EVENTS=1`)
- **Runtime Allowlist Key:** `analysis.enabled_plugins` (`config/systems/analysis.json`)
- **Related:** [Agent Index](../README.md) | [Authoring Guide](authoring-guide.md) | [Human Guide](../../user/plugins/gpio_events.md)

---

## `params_schema` (Draft-07, Verbatim)

```json
{
  "type": "object",
  "additionalProperties": false,
  "properties": {
    "source": {
      "type": "string",
      "enum": ["digital", "analog"],
      "default": "digital",
      "description": "Logic source mode: hardware MSO digital pins or Schmitt-triggered analog channel."
    },
    "pins": {
      "type": "array",
      "items": { "type": "integer", "minimum": 0, "maximum": 15 },
      "minItems": 1,
      "uniqueItems": true,
      "description": "Digital pins 0..15 to inspect when source is digital (defaults to all enabled MSO ports)."
    },
    "channel": {
      "type": "string",
      "enum": ["A", "B", "C", "D"],
      "description": "Analog channel to Schmitt-trigger (required when source is analog)."
    },
    "v_low": {
      "type": "number",
      "description": "Lower Schmitt threshold in volts (required when source is analog; must be < v_high)."
    },
    "v_high": {
      "type": "number",
      "description": "Upper Schmitt threshold in volts (required when source is analog; must be > v_low)."
    },
    "max_rle_events": {
      "type": "integer",
      "minimum": 1,
      "maximum": 100000,
      "default": 1024,
      "description": "Maximum RLE transitions emitted per channel before truncating with a warning."
    }
  }
}
```

### Mode Exclusivity Constraints (`InvalidPluginParams` on Violation)
- `source == "digital"` *(default)*:
  - `pins`: optional (`0..7` = `PORT0`, `8..15` = `PORT1`; defaults to all pins on enabled MSO ports; `MissingInputChannel` if no MSO port is enabled or requested pin's port is disabled).
  - `channel`, `v_low`, `v_high`: **forbidden**.
- `source == "analog"`:
  - `channel`, `v_low`, `v_high`: **all required**, with finite `v_low < v_high`.
  - `pins`: **forbidden**.
- `max_rle_events`: integer in `[1, 100000]`, default `1024`. Caps only `rle_summary` length; edge counts, pulse widths, and `duty_cycle_pct` always reflect the full slice.

---

## Invocation Examples

### Current `dev` C++23 Invocation

```cpp
// In-process via ws::Bus (AnalysisSystem):
auto res = ws::systems::analysis::run_analysis_sync(bus, ws::systems::analysis::RunAnalysis{
    .request = {.capture_id = cap_id, .plugin = "gpio_events", .params_json = R"({"source":"digital","pins":[0,3,8]})"}});
// Or direct plugin execution: auto ctx = ws::systems::analysis::PluginExecutionContext::for_full_capture(view);
```

### `scope-cli analyze` *(Planned CLI Syntax)*

```bash
# Hardware MSO pins D0, D3, D8
scope-cli analyze gpio_burst --plugin gpio_events --params '{"source":"digital","pins":[0,3,8]}'

# Analog Schmitt-triggered Ch A (v_low=1.0 V, v_high=2.0 V)
scope-cli analyze gpio_burst --plugin gpio_events --params '{"source":"analog","channel":"A","v_low":1.0,"v_high":2.0}'
```

### `POST /api/v1/analyze` *(Planned / Upcoming Wire Contract — not yet live on `127.0.0.1:20700`; `schemas/api.schema.json#/definitions/AnalyzeRequest`)*

Digital MSO mode:

```json
{"capture_id":"gpio_burst","plugin":"gpio_events","params":{"source":"digital","pins":[0,3,8],"max_rle_events":1024}}
```

Analog Schmitt mode:

```json
{"capture_id":"gpio_burst","plugin":"gpio_events","params":{"source":"analog","channel":"A","v_low":1.0,"v_high":2.0}}
```

---

## Output Schema (`measurements` Object)

### Example Payload (`tests/fixtures/gpio_burst`, Analog Schmitt `Ch A`, `v_low=1.0`, `v_high=2.0`)

```json
{
  "source": "analog",
  "sample_count": 2048,
  "max_rle_events": 1024,
  "channels": [
    {
      "name": "A",
      "channel": "A",
      "v_low": 1.0,
      "v_high": 2.0,
      "initial_level": false,
      "final_level": false,
      "rising_edges": 4,
      "falling_edges": 4,
      "total_edges": 8,
      "min_high_pulse_ns": 10000.0,
      "max_high_pulse_ns": 20000.0,
      "min_low_pulse_ns": 20000.0,
      "max_low_pulse_ns": 25000.0,
      "duty_cycle_pct": 26.85546875,
      "rle_truncated": false,
      "rle_summary": [
        {"timestamp_ns": 0, "level": false},
        {"timestamp_ns": 10000, "level": true},
        {"timestamp_ns": 20000, "level": false},
        {"timestamp_ns": 40000, "level": true},
        {"timestamp_ns": 55000, "level": false},
        {"timestamp_ns": 80000, "level": true},
        {"timestamp_ns": 100000, "level": false},
        {"timestamp_ns": 120000, "level": true},
        {"timestamp_ns": 130000, "level": false}
      ]
    }
  ]
}
```

### Top-Level Fields

| Field | JSON Type | Semantics |
|---|---|---|
| `source` | `string` | `"digital"` or `"analog"` |
| `sample_count` | `integer` (`uint64`) | Samples in analyzed slice (`>= 1`) |
| `max_rle_events` | `integer` (`uint64`) | Effective per-channel RLE cap |
| `channels` | `array<object>` | Per-pin (digital) or single-channel (analog) summaries |

### Per-Channel Fields (`channels[]`)

| Field | JSON Type | Unit | Semantics |
|---|---|---|---|
| `name` | `string` | — | `"D0".."D15"` (digital) or `"A".."D"` (analog) |
| `pin` | `integer` (`0..15`) | — | Digital mode only |
| `channel` | `string` (`"A".."D"`) | — | Analog mode only |
| `v_low` / `v_high` | `number` (`double`) | `V` | Analog mode only (Schmitt thresholds used) |
| `initial_level` | `boolean` | — | Logic level at sample `0` (`false` = LOW, `true` = HIGH) |
| `final_level` | `boolean` | — | Logic level at last sample |
| `rising_edges` | `integer` (`uint64`) | count | Full-slice LOW -> HIGH count |
| `falling_edges` | `integer` (`uint64`) | count | Full-slice HIGH -> LOW count |
| `total_edges` | `integer` (`uint64`) | count | `rising_edges + falling_edges` |
| `min_high_pulse_ns` | `number \| null` | `ns` | Shortest complete HIGH pulse (rise -> fall); else `null` |
| `max_high_pulse_ns` | `number \| null` | `ns` | Longest complete HIGH pulse (rise -> fall); else `null` |
| `min_low_pulse_ns` | `number \| null` | `ns` | Shortest complete LOW pulse (fall -> rise); else `null` |
| `max_low_pulse_ns` | `number \| null` | `ns` | Longest complete LOW pulse (fall -> rise); else `null` |
| `duty_cycle_pct` | `number` (`double`) | `%` | Fraction of slice spent HIGH (`0.0..100.0`) |
| `rle_truncated` | `boolean` | — | `true` iff `1 + total_edges > max_rle_events` |
| `rle_summary` | `array<{timestamp_ns: integer, level: boolean}>` | `ns` | Initial state at `slice_t_start_ns` + transitions up to `max_rle_events` entries |

---

## Warnings & Error Codes

### Warnings (Exact Strings)
- Digital truncation: `"RLE summary for D<pin> truncated to max_rle_events (<N>); total events: <M>"`
- Analog truncation: `"RLE summary for channel <ch> truncated to max_rle_events (<N>); total events: <M>"`

### Error Codes

| `wire_code` | `wire_domain` | HTTP | Trigger |
|---|---|---|---|
| `InvalidPluginParams` | `analysis` | `400` | Unknown key, invalid `source`, cross-mode params, duplicate/out-of-range `pins`, missing analog params, `v_low >= v_high`, or `max_rle_events` outside `[1, 100000]`. |
| `MissingInputChannel` | `analysis` | `400` | No MSO ports enabled (default digital), requested pin's port disabled, or analog `channel` absent from capture. |
| `PluginDisabled` | `analysis` | `403` | Compiled in, but `"gpio_events"` absent from `analysis.enabled_plugins`. |
| `PluginNotFound` | `analysis` | `404` | Not compiled into binary (e.g. `minimal` preset). |
| `PluginExecutionFailed` | `analysis` | `500` | Analyzed viewport slice contains `0` samples (direct `PluginExecutionContext` only; `RunAnalysis` rejects invalid or non-overlapping viewports upstream with `400 InvalidViewport`). |
| `QueueFull` | `analysis` | `503` | `analysis.work` queue saturated. |
| `CaptureNotFound` / `InvalidCaptureId` / `InvalidViewport` | `acquisition` | `404` / `400` | Upstream capture lookup or viewport validation failure. |
