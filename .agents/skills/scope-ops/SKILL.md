---
name: scope-ops
description: Capture and measure electrical signals with an oscilloscope through scope-cli. Voltage,
  frequency, duty cycle, edges, GPIO activity, raw export; local, over SSH tunnels, or LAN.
whenToUse: When a task needs a real or simulated signal measured, a capture taken or inspected, or a
  scoped connection set up. Not for writing analysis plugins (see scope-plugin-author).
---

# Scope operations

`scope-cli` (alias `scope`) talks to the `scoped` daemon that owns the oscilloscope. Every command prints one line of JSON; errors are JSON on stderr. Times are nanoseconds relative to the trigger.

## Principles

1. **Measure, do not read samples.** `analyze` first, a narrow `slice` second, `export` plus code for anything larger.
2. **Leave the bench as it is.** Use `capture --set` for one capture. Use `config --set` only when the user wants the oscilloscope itself changed; that holds for everyone, until `scoped` restarts.
   `scope-cli settings` manages saved settings that everyone shares and that last longer. Change those only when the user asks for it.
3. **Respect people.** Do not use `lock release-admin` or `hardware release` unless asked.
4. **Never repeat a lost capture blindly.** Repeat it with its `request_id`.

## Workflow

### 1. Check

```bash
scope-cli status | jq '{hardware_state, control_mode, driver}'
```

Continue when `control_mode` is `observe` and `hardware_state` is `idle` or `previewing` (someone watches the live signal; captures still work). `driver: "mock"` means simulated signals: say so in your answer. They can change slightly between captures (the `mock_motion` setting). On exit code `3`, load [references/ssh-tunnels.md](references/ssh-tunnels.md).

### 2. Capture

```bash
scope-cli capture --samples 20000 --timeout-ms 5000 \
  --set channels.A.range_mv=5000 --set sample_rate_hz=10000000 \
  --set trigger.source=A --set trigger.threshold_v=1.6 > capture.json
ID=$(jq -r .capture_id capture.json)
jq '.analog_stats' capture.json
```

- `clipped: true`: the voltages are wrong. Raise `range_mv` and repeat.
- Duration is `samples / sample_rate_hz`. Cover at least two periods of the signal, with 20 or more samples per period. For an unknown signal start as above (20000 samples at 10 MS/s are 2 ms); if `frequency_hz` is `null`, capture longer.
- Set `trigger.threshold_v` near the middle of the signal; 1.6 V suits 3.3 V logic.
- `trigger.mode`: `auto` captures without a trigger after `trigger.auto_trigger_ms` (check `metadata.trigger_fired`), if that is shorter than the wait; `normal` or `single` fail with `CaptureTimeout` when nothing triggers.
- Settings and allowed values: `scope-cli config`, `scope-cli capabilities`.

### 3. Measure

```bash
scope-cli analyze "$ID" --plugin basic_voltage --params '{"channel":"A"}'
scope-cli analyze "$ID" --plugin timing_edges --params '{"channel":"A"}'
```

For digital pins, enable their port in the capture: `--set digital_ports.PORT0.enabled=true` for D0–D7, `PORT1` for D8–D15. Then:

```bash
scope-cli analyze "$ID" --plugin gpio_events --params '{"source":"digital","pins":[0,3],"max_rle_events":8}'
```

`pins` is a list, not a range. Always set `max_rle_events`: it limits the list of level changes, not the counts. Without it the reply can reach 40 KB per pin.

Read `warnings`; a value of `null` means the capture did not contain enough signal. If a pin's `min_high_pulse_ns` or `min_low_pulse_ns` equals the `sample_interval_ns` of the capture, the pin may switch faster than you sampled: repeat at a higher `sample_rate_hz` before you report its rate. `duration_us` is the computing time, not the length of the capture. Add `--from-ns` and `--to-ns` to measure a part.

### 4. Look closer

```bash
scope-cli slice "$ID" --from-ns -2000 --to-ns 2000 --bins 40 --channels A
```

Always pass `--bins`. Add `--transitions` for exact digital edges in a short window.

### 5. Export

```bash
scope-cli export "$ID" --out ./captures
```

Process the files with code; the layout is in [references/cli-spec.md](references/cli-spec.md).

## Guardrails

- Exit `2`: fix the command. Exit `3`: connection. Exit `1`: read `code`; the table is in [references/cli-spec.md](references/cli-spec.md#error-codes).
- `ManualLockActive`: a person controls the bench. Tell the user and wait.
- Never print or store tokens.
- Report the `capture_id` with every result, so that it can be checked.
