# `scope-cli` Reference

## Commands

| Command | Options |
|---|---|
| `status` | |
| `capabilities` | |
| `config` | `--set PATH=VALUE` (repeatable) or `--file FILE` (`-` is stdin); with either: `--check`, `--expect-rev N`, `--holder-id ID` |
| `settings list` | |
| `settings use NAME` \| `settings delete NAME` | `--holder-id ID` |
| `settings save NAME` | stores the active settings in an existing profile; `--new` creates it; `--holder-id ID` |
| `capture` | `--set PATH=VALUE` (repeatable) or `--config JSON`; `--samples N`, `--timeout-ms N`, `--request-id ID`, `--expect-rev N`, `--holder-id ID`, `--no-persist` |
| `cancel REQUEST_ID` | `--holder-id ID` |
| `captures [CAPTURE_ID]` | |
| `analyze CAPTURE_ID` | `--plugin ID` (required), `--params JSON`, `--from-ns T`, `--to-ns T` |
| `slice CAPTURE_ID` | `--from-ns T`, `--to-ns T` (both required), `--bins N`, `--channels A,PORT0`, `--transitions` |
| `export CAPTURE_ID` | `--out DIR` (required) |
| `lock status` \| `lock release-admin` | `--reason TEXT` |
| `hardware release` \| `hardware acquire` | `--reason TEXT`, `--holder-id ID` |

`capture` and `analyze` send `"source": "agent"`. In `captures`, `temporary: true` means the capture is only in memory: `export` it to keep it.

Every command: `--unix PATH`, `--url URL`, `--profile NAME`, `--token TOKEN`, `--token-file FILE`, `--ca-cert FILE`, `--pretty`. Nothing after `--` is an option.

## Settings for `--set`

| Path | Values |
|---|---|
| `num_samples`, `sample_rate_hz`, `resolution_bits` | numbers; see `capabilities` for limits |
| `pre_trigger_ratio` | `0.0` to `1.0` |
| `channels.A.enabled` (also `B`, `C`, `D`) | `true`, `false` |
| `channels.A.range_mv`, `.coupling`, `.offset_v`, `.probe_attenuation` | see `capabilities`; coupling `DC` or `AC`. `range_mv` is the range at the oscilloscope input: with a 10x probe, `2000` measures ±20 V |
| `digital_ports.PORT0.enabled`, `.threshold_v` (also `PORT1`) | `PORT0` is D0–D7, `PORT1` is D8–D15 |
| `trigger.mode` | `auto`, `normal`, `single`, `none` |
| `trigger.source` | `A`–`D`, `PORT0`, `PORT1`; `EXT` only where `capabilities` lists it, which the 5444D MSO does not |
| `trigger.direction` | `rising`, `falling`, `either` |
| `trigger.threshold_v` | volts at the probe tip, like all measured voltages |
| `trigger.auto_trigger_ms` | milliseconds |
| `trigger.digital_pin` | `0`–`15`; `null` removes it |

## Exit Codes

`0` success · `1` request failed · `2` wrong arguments or connection settings · `3` not reachable or connection lost

## Error Codes

| `code` | Action |
|---|---|
| `ManualLockActive` | a person controls the bench: wait |
| `ConfigInvalid`, `BadRequest` | fix the value named in `message` |
| `ConfigRevisionMismatch` | read `config` again |
| `SettingsProfileNotFound`, `SettingsProfileExists` | see `settings list`; `--new` creates a profile |
| `SettingsProfileNotSaved` | the disk of the daemon refused it: tell the user; the settings may be active all the same |
| `CaptureTimeout` | no trigger: check level, source and probe |
| `QueueFull` | wait a second and repeat |
| `HardwareReleased` | other software uses the oscilloscope: ask the user |
| `CaptureNotFound` | wrong ID, or deleted to free disk space |
| `PluginNotFound`, `PluginDisabled` | see `capabilities` |
| `ConnectionLost`, `RequestTimeout` | for `capture`: repeat with the printed `request_id` |

## Raw File (`.bin`)

Little-endian. A 64-byte header, then one block of `int16` samples per channel: enabled analog channels in the order A–D, then PORT0 and PORT1.

| Offset | Type | Field |
|---|---|---|
| 0 | 8 bytes | `SCOPBIN1` |
| 8, 12 | `uint32` | version (1), header size (64) |
| 16 | `uint64` | samples per channel |
| 24 | `uint64` | bytes from one channel block to the next |
| 32, 36 | `uint32` | bit masks of analog channels and digital ports |

`volts = sample * volts_per_count + offset_volts`, with both values from `metadata.analog_scales` in the `.json` file. In a digital sample, bit 0 is the lowest pin of the port.
