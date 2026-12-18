# `basic_voltage` — Agent Schema Reference

- **ID:** `basic_voltage`
- **Kind:** `measurement` (`PluginKind::Measurement`)
- **Version:** `0.1.0`
- **Description:** Computes min, max, peak-to-peak, mean, RMS, AC-RMS voltage statistics and ADC clip counts for an analog channel.
- **CMake Toggle:** `SCOPED_ENABLE_PLUGINS=ON` + `SCOPED_PLUGIN_BASIC_VOLTAGE=ON` (`SCOPED_PLUGIN_IMPL_BASIC_VOLTAGE=1`)
- **Runtime Allowlist Key:** `analysis.enabled_plugins` (`config/systems/analysis.json`)
- **Related:** [Agent Index](../README.md) | [Authoring Guide](authoring-guide.md) | [Human Guide](../../user/plugins/basic_voltage.md)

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
      "description": "Analog channel to measure (defaults to A)."
    }
  }
}
```

- Empty string / `{}` defaults to `{"channel":"A"}`.
- Probe attenuation (`1x`/`10x`/`100x`) and `offset_v` are pre-applied via `ChannelScale`.

---

## Invocation Examples

### Current `dev` C++23 Invocation

```cpp
// In-process via ws::Bus (AnalysisSystem):
auto res = ws::systems::analysis::run_analysis_sync(bus, ws::systems::analysis::RunAnalysis{
    .request = {.capture_id = cap_id, .plugin = "basic_voltage", .params_json = R"({"channel":"A"})"}});
// Or direct plugin execution: auto ctx = ws::systems::analysis::PluginExecutionContext::for_full_capture(view);
```

### `scope-cli analyze` *(Planned CLI Syntax)*

```bash
scope-cli analyze <capture_id> --plugin basic_voltage --params '{"channel":"A"}'
```

### `POST /api/v1/analyze` *(Planned / Upcoming Wire Contract — not yet live on `127.0.0.1:20700`; `schemas/api.schema.json#/definitions/AnalyzeRequest`)*

```json
{"capture_id":"analog_sine_clipped","plugin":"basic_voltage","params":{"channel":"A"}}
```

With optional viewport slice (`t_start_ns < t_end_ns`, ns relative to trigger `t = 0`):

```json
{"capture_id":"analog_sine_clipped","plugin":"basic_voltage","params":{"channel":"B"},"t_start_ns":0,"t_end_ns":2000000}
```

---

## Output Schema (`measurements` Object)

### Example Payload (`tests/fixtures/analog_sine_clipped`, Ch A)

```json
{
  "channel": "A",
  "sample_count": 4000,
  "v_min": -1.0,
  "v_max": 1.0,
  "v_pp": 2.0,
  "v_mean": 0.0,
  "v_rms": 0.707107,
  "v_ac_rms": 0.707107,
  "clipped": false,
  "clipped_samples": 0
}
```

### Field Reference

| Field | JSON Type | Unit | Semantics |
|---|---|---|---|
| `channel` | `string` | — | `"A"`, `"B"`, `"C"`, or `"D"` |
| `sample_count` | `integer` (`uint64`) | samples | Samples in analyzed slice (`>= 1`) |
| `v_min` | `number` (`double`) | `V` | Minimum sample voltage |
| `v_max` | `number` (`double`) | `V` | Maximum sample voltage |
| `v_pp` | `number` (`double`) | `V` | `v_max - v_min` |
| `v_mean` | `number` (`double`) | `V` | Arithmetic mean (DC offset) |
| `v_rms` | `number` (`double`) | `V` | `sqrt(mean(v^2))` |
| `v_ac_rms` | `number` (`double`) | `V` | `sqrt(mean((v - v_mean)^2))` (two-pass) |
| `clipped` | `boolean` | — | `true` iff `clipped_samples > 0` (`raw <= clip_low \|\| raw >= clip_high`) |
| `clipped_samples` | `integer` (`uint64`) | samples | Exact count of saturated raw ADC samples |

---

## Warnings & Error Codes

### Warnings
- `clipped == true`: `"Channel <ch> clipped on <clipped_samples> of <sample_count> samples; voltage metrics may be inaccurate"`

### Error Codes

| `wire_code` | `wire_domain` | HTTP | Trigger |
|---|---|---|---|
| `InvalidPluginParams` | `analysis` | `400` | Non-object JSON, unknown key, non-string `channel`, or `channel` not in `A..D`. |
| `MissingInputChannel` | `analysis` | `400` | Requested analog channel absent from capture or missing `ChannelScale`. |
| `PluginDisabled` | `analysis` | `403` | Compiled in, but `"basic_voltage"` absent from `analysis.enabled_plugins`. |
| `PluginNotFound` | `analysis` | `404` | Not compiled into binary (e.g. `minimal` preset). |
| `PluginExecutionFailed` | `analysis` | `500` | Analyzed viewport slice contains `0` samples (direct `PluginExecutionContext` only; `RunAnalysis` rejects invalid or non-overlapping viewports upstream with `400 InvalidViewport`). |
| `QueueFull` | `analysis` | `503` | `analysis.work` queue saturated. |
| `CaptureNotFound` / `InvalidCaptureId` / `InvalidViewport` | `acquisition` | `404` / `400` | Upstream capture lookup or viewport validation failure (preserved via `AnalyzeError::is_upstream_error()`). |
