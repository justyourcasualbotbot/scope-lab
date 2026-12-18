# `basic_voltage` — Analog Voltage & Clipping Measurements

`basic_voltage` measures the core amplitude and DC/AC statistics of any captured analog channel (`A`, `B`, `C`, or `D`) and checks raw ADC samples for clipping.

- **Plugin ID:** `basic_voltage`
- **Category:** Measurement (`measurement`)
- **Version:** `0.1.0`
- **Related:** [Plugins Overview](overview.md) | [Agent Reference](../../agent/plugins/basic_voltage.md)

---

## When to Use `basic_voltage`

- **Power-rail verification:** Confirm a `3.3 V`, `5 V`, or `1.8 V` supply rail's mean voltage (`v_mean`) and peak-to-peak droop (`v_pp`).
- **Switching-regulator ripple:** Measure AC ripple independently of the DC offset using `v_ac_rms` (standard deviation around `v_mean`) alongside `v_pp`.
- **Signal swing & RMS power:** Check true RMS (`v_rms`) and excursion bounds (`v_min`, `v_max`) on sine, PWM, or sensor signals.
- **ADC headroom sanity check:** Verify `clipped: false` (`clipped_samples: 0`) before trusting downstream timing or waveform measurements.

---

## Probe & Channel Setup Notes

- **Probe attenuation is applied automatically:** Every returned voltage (`v_min`, `v_max`, `v_pp`, `v_mean`, `v_rms`, `v_ac_rms`) is already scaled by the capture's configured `probe_attenuation` (`1x`, `10x`, or `100x`) and `offset_v`. Make sure the physical switch on your oscilloscope probe matches the channel's configured `probe_attenuation`, or readings will be off by `10x`.
- **Measuring small ripple on a DC rail:** Even with DC coupling, `v_ac_rms` removes `v_mean` using a numerically stable two-pass calculation. For millivolt-level ripple on a `5 V` or `12 V` rail, switch the channel to `AC` coupling with a smaller voltage range (`range_mv`) to maximize vertical ADC resolution.
- **Channel must be enabled in the capture:** `basic_voltage` reads the channel stored in the target capture. Requesting a disabled channel returns `MissingInputChannel`.

---

## Parameters

Pass a JSON object in `params` (or omit / pass `{}` to measure channel `A`). Unknown parameter keys are rejected with `InvalidPluginParams`.

| Parameter | Type | Required | Default | Allowed Values / Notes |
|---|---|---|---|---|
| `channel` | `string` | No | `"A"` | `"A"`, `"B"`, `"C"`, or `"D"` |

---

## Example Usage

> **Note:** HTTP and CLI endpoints below reflect the [API Projection](../../api_projection.md); the `scoped` HTTP server and `scope-cli` executable are coming soon.

### REST API (`POST /api/v1/analyze`)

Full capture on channel `A`:

```json
{
  "capture_id": "cap-20261218-0001",
  "plugin": "basic_voltage",
  "params": {
    "channel": "A"
  }
}
```

Restricting the measurement to a specific time window (`0` to `2 ms` after trigger):

```json
{
  "capture_id": "cap-20261218-0001",
  "plugin": "basic_voltage",
  "params": {
    "channel": "B"
  },
  "t_start_ns": 0,
  "t_end_ns": 2000000
}
```

### CLI *(Upcoming Syntax)*

```bash
scope-cli analyze cap-20261218-0001 --plugin basic_voltage --params '{"channel":"A"}'
```

---

## Reading the Output

### Example Response (Unclipped 1 Vpk Sine Wave on Channel A)

```json
{
  "capture_id": "analog_sine_clipped",
  "plugin": "basic_voltage",
  "kind": "measurement",
  "duration_us": 18.4,
  "measurements": {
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
  },
  "warnings": []
}
```

### Output Fields

| Field | Type | Unit | Meaning |
|---|---|---|---|
| `channel` | `string` | — | Measured analog channel (`"A"`–`"D"`). |
| `sample_count` | `integer` | samples | Number of samples in the analyzed capture or viewport slice. |
| `v_min` | `number` | `V` | Lowest sample voltage in the analyzed slice. |
| `v_max` | `number` | `V` | Highest sample voltage in the analyzed slice. |
| `v_pp` | `number` | `V` | Peak-to-peak amplitude (`v_max - v_min`). |
| `v_mean` | `number` | `V` | Arithmetic mean (DC level) across all samples in the slice. |
| `v_rms` | `number` | `V` | True root-mean-square voltage (`sqrt(mean(v^2))`, includes DC offset). |
| `v_ac_rms` | `number` | `V` | AC-coupled RMS voltage (`sqrt(mean((v - v_mean)^2))`, excludes DC offset). |
| `clipped` | `boolean` | — | `true` if one or more raw ADC samples hit the channel's lower or upper saturation rail (`raw <= clip_low` or `raw >= clip_high`). |
| `clipped_samples` | `integer` | samples | Exact number of saturated ADC samples in the slice. |

### Interpreting Clip Warnings

When `clipped` is `true`, `basic_voltage` still returns its computed values and adds a warning to `warnings`:

```text
Channel B clipped on 1640 of 4000 samples; voltage metrics may be inaccurate
```

Because clipped peaks are flattened at the ADC rail, `v_max`, `v_min`, `v_pp`, `v_rms`, and `v_ac_rms` will under-report the true signal amplitude. To fix clipping:

1. Increase the channel's voltage range (`range_mv`) to provide headroom above the peak signal.
2. If you are already at the maximum input range, switch to a `10x` probe (and update `probe_attenuation` to `10`).
3. Re-capture and confirm `clipped: false` (`clipped_samples: 0`).

---

## Common Errors

| Error Code | HTTP | Cause | How to Fix |
|---|---|---|---|
| `MissingInputChannel` | `400` | The requested `channel` was not enabled when the capture was recorded. | Enable the channel in your capture configuration and re-capture, or select an enabled channel. |
| `InvalidPluginParams` | `400` | `params` is not a JSON object, `channel` is not one of `"A"`–`"D"`, or an unknown parameter key was supplied. | Pass `{}` or `{"channel":"A"}` (only `"channel"` is accepted). |
| `InvalidViewport` | `400` | The requested `[t_start_ns, t_end_ns]` window is invalid (`t_start_ns >= t_end_ns`) or does not overlap the capture's recorded time span. | Ensure `t_start_ns < t_end_ns` and widen `[t_start_ns, t_end_ns]` so it overlaps the capture's recorded time span. |
| `PluginDisabled` | `403` | `basic_voltage` is compiled in but excluded from `enabled_plugins`. | Add `"basic_voltage"` to `enabled_plugins` in `config/systems/analysis.json` or `config/user.config.json` (applies live without restart). |
| `PluginNotFound` | `404` | `scoped` was built without `basic_voltage` (for example, a `minimal` build). | Rebuild with `-DSCOPED_ENABLE_PLUGINS=ON -DSCOPED_PLUGIN_BASIC_VOLTAGE=ON`. |
| `CaptureNotFound` | `404` | The given `capture_id` is not in memory or persisted storage. | List available captures (`GET /api/v1/captures`) or take a new capture. |
| `PluginExecutionFailed` | `500` | An unexpected internal error occurred while running the plugin. | Inspect the error message, verify the capture data is valid, and retry. |
