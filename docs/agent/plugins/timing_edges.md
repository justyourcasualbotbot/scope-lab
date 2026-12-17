# `timing_edges` — Agent Schema Reference

- **ID:** `timing_edges`
- **Kind:** `measurement` (`PluginKind::Measurement`)
- **Version:** `0.1.0`
- **Description:** Measures edge counts, frequency, period, duty cycle, rise/fall times, and optional two-channel phase skew using sub-sample linear interpolation.
- **CMake Toggle:** `SCOPED_ENABLE_PLUGINS=ON` + `SCOPED_PLUGIN_TIMING_EDGES=ON` (`SCOPED_PLUGIN_IMPL_TIMING_EDGES=1`)
- **Runtime Allowlist Key:** `analysis.enabled_plugins` (`config/systems/analysis.json`)
- **Related:** [Agent Index](../README.md) | [Authoring Guide](authoring-guide.md) | [Human Guide](../../user/plugins/timing_edges.md)

---

## `params_schema` (Draft-07, Verbatim)

```json
{
  "type": "object",
  "additionalProperties": false,
  "properties": {
    "channel": {
      "type": "string",
      "enum": ["A", "B", "C", "D"],
      "default": "A",
      "description": "Primary analog channel to measure."
    },
    "reference_channel": {
      "type": "string",
      "enum": ["A", "B", "C", "D"],
      "description": "Optional reference analog channel for two-channel delta_t_ns and phase_deg."
    },
    "threshold_v": {
      "type": "number",
      "description": "Edge crossing threshold in volts (defaults to channel mid-level)."
    },
    "hysteresis_v": {
      "type": "number",
      "minimum": 0,
      "description": "Total symmetric hysteresis band in volts (defaults to 5% of v_pp when v_pp > 0, else 0)."
    },
    "low_pct": {
      "type": "number",
      "exclusiveMinimum": 0,
      "exclusiveMaximum": 100,
      "default": 10,
      "description": "Lower amplitude percentage for rise/fall time measurement."
    },
    "high_pct": {
      "type": "number",
      "exclusiveMinimum": 0,
      "exclusiveMaximum": 100,
      "default": 90,
      "description": "Upper amplitude percentage for rise/fall time measurement."
    },
    "ref_threshold_v": {
      "type": "number",
      "description": "Edge crossing threshold in volts for reference_channel (defaults to reference mid-level)."
    }
  }
}
```

### Defaults & Extra Constraints
- `threshold_v`: defaults to `(v_min + v_max) / 2` of `channel`.
- `hysteresis_v`: defaults to `0.05 * v_pp` if `v_pp > 0`, else `0.0`. Symmetric arming band `[T - H/2, T + H/2]`; crossing timestamp is linearly interpolated at exact `threshold_v` (zero hysteresis duty/skew bias).
- `low_pct`, `high_pct`: finite numbers satisfying `0 < low_pct < high_pct < 100` (defaults `10.0`, `90.0`).
- `ref_threshold_v`: defaults to `(v_min + v_max) / 2` of `reference_channel`.

---

## Invocation Examples

### Current `dev` C++23 Invocation

```cpp
// In-process via ws::Bus (AnalysisSystem):
auto res = ws::systems::analysis::run_analysis_sync(bus, ws::systems::analysis::RunAnalysis{
    .request = {.capture_id = cap_id, .plugin = "timing_edges", .params_json = R"({"channel":"B","reference_channel":"A"})"}});
// Or direct plugin execution: auto ctx = ws::systems::analysis::PluginExecutionContext::for_full_capture(view);
```

### `scope-cli analyze` *(Planned CLI Syntax)*

```bash
# Single-channel PWM (10%-90% default)
scope-cli analyze pwm_dual_ch --plugin timing_edges --params '{"channel":"A"}'

# Two-channel skew (Ch B relative to Ch A)
scope-cli analyze pwm_dual_ch --plugin timing_edges --params '{"channel":"B","reference_channel":"A"}'
```

### `POST /api/v1/analyze` *(Planned / Upcoming Wire Contract — not yet live on `127.0.0.1:20700`; `schemas/api.schema.json#/definitions/AnalyzeRequest`)*

Single-channel custom `20%–80%` transition bounds:

```json
{"capture_id":"pwm_dual_ch","plugin":"timing_edges","params":{"channel":"A","low_pct":20,"high_pct":80}}
```

Two-channel `delta_t_ns` & `phase_deg`:

```json
{"capture_id":"pwm_dual_ch","plugin":"timing_edges","params":{"channel":"B","reference_channel":"A"}}
```

---

## Output Schema (`measurements` Object)

### Example Payload (`tests/fixtures/pwm_dual_ch`, `channel="B"`, `reference_channel="A"`)

```json
{
  "channel": "B",
  "sample_count": 4096,
  "threshold_v": 1.650006,
  "hysteresis_v": 0.165001,
  "rising_edges": 5,
  "falling_edges": 4,
  "period_ns": 100000.0,
  "frequency_hz": 10000.0,
  "duty_cycle_pct": 30.0,
  "low_pct": 10.0,
  "high_pct": 90.0,
  "rise_time_ns": 400.0,
  "fall_time_ns": 400.0,
  "reference_channel": "A",
  "ref_threshold_v": 1.650006,
  "delta_t_ns": 2500.0,
  "phase_deg": 9.0
}
```

### Field Reference (17 Fields; Never Emits `NaN`/`Inf`)

| Field | JSON Type | Unit | Semantics |
|---|---|---|---|
| `channel` | `string` | — | Primary channel (`"A".."D"`) |
| `sample_count` | `integer` (`uint64`) | samples | Samples in analyzed slice (`>= 1`) |
| `threshold_v` | `number` (`double`) | `V` | Effective crossing threshold on `channel` |
| `hysteresis_v` | `number` (`double`) | `V` | Effective total hysteresis band on `channel` |
| `rising_edges` | `integer` (`uint64`) | count | Confirmed rising crossings |
| `falling_edges` | `integer` (`uint64`) | count | Confirmed falling crossings |
| `period_ns` | `number \| null` | `ns` | Mean period across consecutive same-polarity edges (`>= 2` rising, else `>= 2` falling); else `null` |
| `frequency_hz` | `number \| null` | `Hz` | `1e9 / period_ns`; `null` when `period_ns` is `null` |
| `duty_cycle_pct` | `number \| null` | `%` | Mean high-time percentage across complete cycles (`[0, 100]`); else `null` |
| `low_pct` | `number` (`double`) | `%` | Lower transition percentage used |
| `high_pct` | `number` (`double`) | `%` | Upper transition percentage used |
| `rise_time_ns` | `number \| null` | `ns` | Mean interpolated `low_pct` -> `high_pct` duration; else `null` |
| `fall_time_ns` | `number \| null` | `ns` | Mean interpolated `high_pct` -> `low_pct` duration; else `null` |
| `reference_channel` | `string \| null` | — | `"A".."D"` when supplied, else `null` |
| `ref_threshold_v` | `number \| null` | `V` | Effective threshold on `reference_channel`, else `null` |
| `delta_t_ns` | `number \| null` | `ns` | Signed mean lag `t_channel_rise - t_ref_rise` (`+` = `channel` lags `reference_channel`); else `null` |
| `phase_deg` | `number \| null` | `deg` | `(delta_t_ns / period_ns) * 360.0` when both known; else `null` |

---

## Warnings & Error Codes

### Warnings (Exact Strings)
- `< 2` samples: `"Insufficient samples (< 2) to detect signal edges"`
- `v_pp <= 0`: `"Signal is constant (v_pp == 0 V); no edges detected"`
- `< 2` same-polarity edges: `"Insufficient edges (< 2 same-polarity edges) to compute period, frequency, and duty cycle"`
- No complete rise/fall: `"No complete rising edge for rise_time_ns"` / `"No complete falling edge for fall_time_ns"`
- Missing ref/primary rising edges: `"Cannot compute delta_t_ns: missing rising edges on primary or reference channel"`

### Error Codes

| `wire_code` | `wire_domain` | HTTP | Trigger |
|---|---|---|---|
| `InvalidPluginParams` | `analysis` | `400` | Unknown key, invalid channel, non-finite number, `hysteresis_v < 0`, or `!(0 < low_pct < high_pct < 100)`. |
| `MissingInputChannel` | `analysis` | `400` | `channel` or `reference_channel` absent from capture. |
| `PluginDisabled` | `analysis` | `403` | Compiled in, but `"timing_edges"` absent from `analysis.enabled_plugins`. |
| `PluginNotFound` | `analysis` | `404` | Not compiled into binary (e.g. `minimal` preset). |
| `PluginExecutionFailed` | `analysis` | `500` | Analyzed viewport slice contains `0` samples (direct `PluginExecutionContext` only; `RunAnalysis` rejects invalid or non-overlapping viewports upstream with `400 InvalidViewport`). |
| `QueueFull` | `analysis` | `503` | `analysis.work` queue saturated. |
| `CaptureNotFound` / `InvalidCaptureId` / `InvalidViewport` | `acquisition` | `404` / `400` | Upstream capture lookup or viewport validation failure. |
