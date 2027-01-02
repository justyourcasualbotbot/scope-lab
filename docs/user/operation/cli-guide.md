# Command-Line Guide (`scope-cli`)

`scope-cli` controls a running [`scoped`](../getting-started/installation.md). `scope` is a short name for the same program. `scope-cli --help` lists every option.

## How It Behaves

- **Output:** one line of JSON. Add `--pretty` to read it yourself, or use `jq`.
- **Names that begin with `--`:** put them after `--`, which ends the options: `scope-cli settings use -- --name`.
- **Errors:** a JSON object on stderr with `code`, `message` and `correlation_id`. The [error catalog](../../api_projection.md#5-error-payload--catalog) explains the daemon's codes.
- **Options** may be written `--name value` or `--name=value`.
- **Times** are nanoseconds relative to the trigger. Negative times are before it.

| Exit code | Meaning | What to do |
|---|---|---|
| `0` | success | |
| `1` | the daemon refused the request, or a file could not be written | read `code` and `message` |
| `2` | wrong arguments or connection settings | fix the command |
| `3` | daemon not reachable, or connection lost | check `scoped` and the tunnel, then repeat; for `capture` add the printed `--request-id` |

## Choosing the Daemon

The first match wins:

1. `--unix PATH`, `--url URL` or `--profile NAME`
2. `SCOPED_UNIX` or `SCOPED_URL`
3. `default_profile` in [`~/.config/scoped/cli.json`](../getting-started/installation.md#connect-to-more-than-one-daemon)
4. the socket of the `scoped` on this machine

The token comes from `--token`, `--token-file` or `SCOPED_TOKEN`, or from the variable named in the profile. If you name a profile with `--profile` and it has a `token_env`, only that variable counts. Avoid `--token` on shared machines: other users can see command lines. `scope-cli` never sends a token over plain `http://` to another machine.

## Commands

### `status` and `capabilities`

```bash
scope-cli status --pretty
scope-cli capabilities | jq '.voltage_ranges_mv'
```

`status` shows the health of the daemon, the oscilloscope and the manual lock. `capabilities` lists channels, ranges, sample rates and the installed plugins with their parameters.

### `config`: change the oscilloscope settings

```bash
scope-cli config --pretty                                   # show
scope-cli config --set channels.A.range_mv=5000             # change
scope-cli config --check --set sample_rate_hz=50000000      # only validate
```

`--set` takes the path of a setting inside the `config` object that `scope-cli config` shows, without the word `config`. Name channels and digital ports by their ID, and repeat `--set` for several changes. They are applied together or not at all:

```bash
scope-cli config \
  --set channels.B.enabled=true --set channels.B.coupling=AC \
  --set digital_ports.PORT0.enabled=true \
  --set trigger.source=B --set trigger.threshold_v=1.2
```

After a restart `scoped` applies the active [settings profile](#settings-save-settings-under-a-name) again; changes that you did not save there are lost. To keep a complete configuration in a file of your own:

```bash
scope-cli config > my-setup.json
scope-cli config --file my-setup.json
```

Every change increases `config_revision`. With `--expect-rev N` a command fails instead of overwriting a change that someone made after revision `N`.

### `settings`: save settings under a name

```bash
scope-cli settings list                 # all profiles, and which one is active
scope-cli settings save "Motor test" --new   # store the active settings as a new profile
scope-cli settings save "Motor test"    # store them in this existing profile
scope-cli settings use "Motor test"     # apply a profile
scope-cli settings delete "Motor test"
```

`scoped` keeps these profiles on disk, shares them with the browser and everyone else, and applies the active one again after a restart. `Default` is built in and cannot be changed: channel A on, DC, 1x, ±10 V. Deleting the active profile goes back to `Default`.

`matches_active_settings` in the reply is `false` when someone changed the oscilloscope after the profile was applied or saved. `--profile` is something else: it chooses [which daemon](#choosing-the-daemon) to talk to.

An AI agent or a script should use `capture --set` or `config --set` for its own work. It should change saved settings only when the user asks for it.

### `capture`

```bash
scope-cli capture
scope-cli capture --samples 100000 --timeout-ms 10000
scope-cli capture --set trigger.mode=normal --set trigger.threshold_v=1.5
```

| Option | Meaning |
|---|---|
| `--samples N`, `--set PATH=VALUE` | settings for this capture only |
| `--config JSON` | complete configuration for this capture only |
| `--timeout-ms N` | how long to wait for the trigger (default 5000) |
| `--request-id ID` | repeating an ID within 5 minutes returns the same capture |
| `--no-persist` | keep it in memory only |

`scope-cli` marks its captures and analyses as made by an agent (`"source": "agent"`), so that the browser can tell them apart from your own.

The answer holds the `capture_id`, the lowest, highest and mean voltage per channel, and whether the signal was clipped. If `clipped` is `true`, choose a larger range and capture again.

Trigger modes: `normal` and `single` wait for the trigger until `--timeout-ms`, then fail with `CaptureTimeout`. `auto` waits `trigger.auto_trigger_ms` (default 1000) and then captures without one; if that is not shorter than the wait, or is `0`, it fails like `normal`. `none` captures at once. `metadata.trigger_fired` in the reply says whether the trigger happened.

In the simulator a level outside the signal never triggers. The source `EXT` is refused, because the PicoScope 5444D MSO has no such input.

To stop a capture that waits for its trigger, start it with an ID of your own and cancel it from another terminal.

```bash
scope-cli capture --request-id boot-1 --timeout-ms 60000 --set trigger.mode=single
scope-cli cancel boot-1
```

### `captures`: list and show

```bash
scope-cli captures | jq -r '.captures[].capture_id'
scope-cli captures cap-1798225017283-1
```

`"temporary": true` marks a capture that is only in memory and will not be saved.

### `analyze`: run a measurement

```bash
scope-cli analyze cap-1798225017283-1 --plugin basic_voltage
scope-cli analyze cap-1798225017283-1 --plugin timing_edges \
  --params '{"channel":"A"}' --from-ns 0 --to-ns 300000
```

Each plugin has its own guide: [overview](../plugins/overview.md).

### `slice`: look at a part of a capture

```bash
scope-cli slice cap-1798225017283-1 --from-ns -1000 --to-ns 1000 --bins 50
```

This divides the time window into `--bins` steps and returns the lowest and highest voltage in each, so short spikes stay visible. `--channels A,PORT0` limits the output. `--transitions` adds each digital level change with its time.

### `export`: save the raw data

```bash
scope-cli export cap-1798225017283-1 --out ./captures
```

This writes `<capture_id>.bin` with all samples and `<capture_id>.json` with the metadata to your machine, also through a tunnel. The [file layout](../../api_projection.md#raw-capture-file-bin) is simple to read, for example with NumPy:

```python
import json, numpy as np
name = "captures/cap-1798225017283-1"
meta = json.load(open(name + ".json"))["metadata"]
n = meta["num_samples"]
raw = np.fromfile(name + ".bin", dtype="<i2", offset=64, count=n)   # first channel
scale = meta["analog_scales"][0]
volts = raw * scale["volts_per_count"] + scale["offset_volts"]
```

### `lock`: who controls the bench

```bash
scope-cli lock status
scope-cli lock release-admin --reason "left locked overnight"
```

While someone holds the manual lock, your captures and changes fail with `ManualLockActive`. `release-admin` takes the lock away; ask the holder first. A script that took the lock through the API passes its `--holder-id` to `capture`, `config`, `settings`, `cancel` and `hardware`.

### `hardware`: use the oscilloscope with other software

```bash
scope-cli hardware release     # now PicoScope 7 can open it
scope-cli hardware acquire     # take it back
```

While someone else holds the manual lock, both fail with `ManualLockActive`, on the daemon's machine too. An administrator first runs `scope-cli lock release-admin`, then `scope-cli hardware release`.

Meanwhile captures fail with `HardwareReleased`. Saved captures stay available.
