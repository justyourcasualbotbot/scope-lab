# `timing_edges` — Frequency, Duty Cycle, Rise/Fall Time & Channel Skew

`timing_edges` measures edge timing on an analog channel — frequency, period, duty cycle, and sub-sample-interpolated rise/fall times — and optionally computes the signed time delay (`delta_t_ns`) and phase angle (`phase_deg`) relative to a second analog reference channel.

- **Plugin ID:** `timing_edges`
- **Category:** Measurement (`measurement`)
- **Version:** `0.1.0`
- **Related:** [Plugins Overview](overview.md) | [Agent Reference](../../agent/plugins/timing_edges.md)

---

## When to Use `timing_edges`

- **Clock and PWM validation:** Verify frequency (`frequency_hz`), period (`period_ns`), and high-time duty cycle (`duty_cycle_pct`) on MCU timers, motor-drive PWM, or oscillator outputs.
- **Slew-rate & signal-integrity checks:** Measure `10%–90%` (default) or custom `20%–80%` `rise_time_ns` and `fall_time_ns` to verify pull-up resistors, gate-drive strength, or bus capacitance.
- **Two-channel skew & phase delay:** Supply `reference_channel` to measure propagation delay across a level shifter, driver dead-time, or clock-to-data skew (`delta_t_ns` and `phase_deg`).

---

## How Thresholds & Hysteresis Work

Out of the box, `timing_edges` needs zero manual tuning for clean periodic signals:

- **Auto mid-level threshold (`threshold_v`):** Defaults to `(v_min + v_max) / 2` over the analyzed slice.
- **Auto 5% hysteresis (`hysteresis_v`):** Defaults to `0.05 * v_pp` (a symmetric arming band `[threshold_v - hysteresis_v/2, threshold_v + hysteresis_v/2]`) so noise or ringing near the midpoint does not create false edges.
- **Zero hysteresis timing bias:** Once an edge crosses the arming band, `timing_edges` walks back and linearly interpolates the exact crossing time at **`threshold_v`** (not at the hysteresis edge). That gives sub-sample precision without distorting duty cycle or two-channel skew.

### When to Override Defaults

- **Fixed logic family thresholds:** Set `threshold_v` explicitly (e.g. `1.65` for 3.3 V CMOS or `2.5` for 5 V CMOS) when comparing two channels with different voltage swings, or set `ref_threshold_v` separately for `reference_channel`.
- **Noisy waveforms:** Raise `hysteresis_v` (e.g. `0.3` V on a noisy 3.3 V bus) to suppress chatter across slow edges. Set `hysteresis_v: 0` only on clean, noise-free signals.
- **Custom transition levels:** Use `low_pct: 20` and `high_pct: 80` for high-speed digital standards that specify 20%–80% rise/fall times instead of 10%–90%.

---

## Parameters

Pass a JSON object in `params` (all fields are optional; defaults measure channel `A` with auto mid-level threshold, 5% hysteresis, and 10%–90% transitions). Unknown keys are rejected with `InvalidPluginParams`.

| Parameter | Type | Required | Default | Constraints |
|---|---|---|---|---|
| `channel` | `string` | No | `"A"` | `"A"`, `"B"`, `"C"`, or `"D"` |
| `reference_channel` | `string` | No | *(omitted)* | `"A"`, `"B"`, `"C"`, or `"D"` — enables `delta_t_ns` and `phase_deg` |
| `threshold_v` | `number` | No | `(v_min + v_max) / 2` | Finite number (volts) |
| `hysteresis_v` | `number` | No | `0.05 * v_pp` (or `0` if flat) | Finite number `>= 0` (total symmetric band in volts) |
| `low_pct` | `number` | No | `10` | Finite number; must satisfy `0 < low_pct < high_pct < 100` |
| `high_pct` | `number` | No | `90` | Finite number; must satisfy `0 < low_pct < high_pct < 100` |
| `ref_threshold_v` | `number` | No | Reference `(v_min + v_max) / 2` | Finite number (volts); applies to `reference_channel` |

---

## Example Usage

> **Note:** HTTP and CLI endpoints below reflect the [API Projection](../../api_projection.md); the `scoped` HTTP server and `scope-cli` executable are coming soon.

### Single-Channel PWM Measurement (`POST /api/v1/analyze`)

```json
{
  "capture_id": "pwm_dual_ch",
  "plugin": "timing_edges",
  "params": {
    "channel": "A",
    "low_pct": 10,
    "high_pct": 90
  }
}
```

### Two-Channel Skew & Phase Measurement (`POST /api/v1/analyze`)

Measure how much channel `B` lags channel `A`:

```json
{
  "capture_id": "pwm_dual_ch",
  "plugin": "timing_edges",
  "params": {
    "channel": "B",
    "reference_channel": "A"
  }
}
```

### CLI *(Upcoming Syntax)*

```bash
# Single-channel 20%-80% rise/fall timing
scope-cli analyze pwm_dual_ch --plugin timing_edges \
  --params '{"channel":"A","low_pct":20,"high_pct":80}'

# Two-channel skew (Ch B relative to Ch A)
scope-cli analyze pwm_dual_ch --plugin timing_edges \
  --params '{"channel":"B","reference_channel":"A"}'
```

---

## Reading the Output

### Example Response (10 kHz, 30% Duty PWM; Channel B Lagging Channel A by 2.5 us)

```json
{
  "capture_id": "pwm_dual_ch",
  "plugin": "timing_edges",
  "kind": "measurement",
  "duration_us": 42.1,
  "measurements": {
    "channel": "B",
    "sample_count": 4096,
    "threshold_v": 1.650006,
    "hysteresis_v": 0.165001,
    "rising_edges": 4,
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
  },
  "warnings": []
}
```

### Output Fields

| Field | Type | Unit | Meaning |
|---|---|---|---|
| `channel` | `string` | — | Primary measured analog channel (`"A"`–`"D"`). |
| `sample_count` | `integer` | samples | Number of samples in the analyzed slice. |
| `threshold_v` | `number` | `V` | Effective edge-crossing threshold used on `channel`. |
| `hysteresis_v` | `number` | `V` | Effective total hysteresis band used on `channel`. |
| `rising_edges` | `integer` | count | Confirmed rising crossings detected on `channel`. |
| `falling_edges` | `integer` | count | Confirmed falling crossings detected on `channel`. |
| `period_ns` | `number \| null` | `ns` | Mean period between consecutive same-polarity edges (`>= 2` rising edges, else `>= 2` falling edges); `null` if fewer than 2 exist. |
| `frequency_hz` | `number \| null` | `Hz` | `1e9 / period_ns`; `null` when `period_ns` is `null`. |
| `duty_cycle_pct` | `number \| null` | `%` | Mean high-time percentage across complete cycles (`0.0–100.0`); `null` if no complete cycle was captured. |
| `low_pct` | `number` | `%` | Lower amplitude percentage used for `rise_time_ns` / `fall_time_ns`. |
| `high_pct` | `number` | `%` | Upper amplitude percentage used for `rise_time_ns` / `fall_time_ns`. |
| `rise_time_ns` | `number \| null` | `ns` | Mean linearly interpolated transition time from `low_pct` to `high_pct`; `null` if no complete rising edge was captured. |
| `fall_time_ns` | `number \| null` | `ns` | Mean linearly interpolated transition time from `high_pct` to `low_pct`; `null` if no complete falling edge was captured. |
| `reference_channel` | `string \| null` | — | Reference channel name when supplied, otherwise `null`. |
| `ref_threshold_v` | `number \| null` | `V` | Effective threshold used on `reference_channel`, otherwise `null`. |
| `delta_t_ns` | `number \| null` | `ns` | Signed mean lag `t_channel_rise - t_ref_rise` across matched rising edges (**positive** = `channel` lags `reference_channel`, **negative** = `channel` leads). |
| `phase_deg` | `number \| null` | `deg` | `(delta_t_ns / period_ns) * 360.0` when both `delta_t_ns` and `period_ns` are available, otherwise `null`. |

---

## Handling Flat, Short, or Single-Edge Waveforms

`timing_edges` **never emits `NaN` or `Infinity`**. When a capture does not contain enough transitions for a metric (for example, a DC rail, a single reset pulse, or a very narrow viewport slice), the unavailable numeric fields return `null` and `warnings` explains why:

| Situation | Nullable Fields | Warning Message |
|---|---|---|
| Fewer than 2 samples in slice | All timing metrics `null` | `Insufficient samples (< 2) to detect signal edges` |
| Flat / constant DC signal (`v_pp == 0`) | All timing metrics `null` | `Signal is constant (v_pp == 0 V); no edges detected` |
| Fewer than 2 same-polarity edges | `period_ns`, `frequency_hz`, `duty_cycle_pct`, `phase_deg` are `null` | `Insufficient edges (< 2 same-polarity edges) to compute period, frequency, and duty cycle` |
| Missing complete rising or falling transition | `rise_time_ns` or `fall_time_ns` is `null` | `No complete rising edge for rise_time_ns` / `No complete falling edge for fall_time_ns` |
| `reference_channel` set, but one channel has 0 rising edges | `delta_t_ns`, `phase_deg` are `null` | `Cannot compute delta_t_ns: missing rising edges on primary or reference channel` |

**Tip:** If you only captured one edge of a periodic clock, increase the capture duration (`num_samples` or lower `sample_rate_hz`) so at least two full cycles fit in the window.

---

## Common Errors

| Error Code | HTTP | Cause | How to Fix |
|---|---|---|---|
| `MissingInputChannel` | `400` | `channel` or `reference_channel` was not enabled in the target capture. | Re-capture with both analog channels enabled, or adjust the channel parameter. |
| `InvalidPluginParams` | `400` | Negative `hysteresis_v`, `low_pct >= high_pct`, percentages outside `(0, 100)`, non-finite numbers, invalid channel name, or unknown JSON key. | Ensure `hysteresis_v >= 0`, `0 < low_pct < high_pct < 100`, and channels are `"A"`–`"D"`. |
| `InvalidViewport` | `400` | The requested `[t_start_ns, t_end_ns]` window is invalid (`t_start_ns >= t_end_ns`) or does not overlap the capture's recorded time span. | Ensure `t_start_ns < t_end_ns` and widen `[t_start_ns, t_end_ns]` to overlap the capture. |
| `PluginDisabled` | `403` | `timing_edges` is compiled in but absent from `enabled_plugins`. | Add `"timing_edges"` to `enabled_plugins` in `config/systems/analysis.json` or `config/user.config.json`. |
| `PluginNotFound` | `404` | `scoped` was built without `timing_edges`. | Rebuild with `-DSCOPED_ENABLE_PLUGINS=ON -DSCOPED_PLUGIN_TIMING_EDGES=ON`. |
| `CaptureNotFound` | `404` | The given `capture_id` does not exist. | Check `GET /api/v1/captures` or trigger a new capture. |
| `PluginExecutionFailed` | `500` | An unexpected internal error occurred while running the plugin. | Inspect the error message, verify the capture data is valid, and retry. |
