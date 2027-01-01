# Agent Workflow

How an AI agent uses `scoped` with few tokens and without disturbing other users. The commands and options are in the [`scope-ops` skill](../../../.agents/skills/scope-ops/SKILL.md); this page holds the rules and the reasons.

## Loop

1. `scope-cli status`: continue only if `control_mode` is `observe` and `hardware_state` is `idle` or `previewing`.
2. `scope-cli capture --set ... --samples N`: per-capture settings leave the shared configuration alone.
   Saved settings profiles (`scope-cli settings`) belong to the people at the bench: change them only when the user asks for it.
3. Read `analog_stats` in the reply first. `clipped: true` means the values are wrong: raise `range_mv` and repeat.
4. `scope-cli analyze`: a measurement costs far fewer tokens than samples.
5. `scope-cli slice` with a narrow window and few bins, only where a measurement raises a question.
6. `scope-cli export` for work on samples. Read the files with code, never into the conversation.

## Token Costs

| Reply | Approximate size |
|---|---|
| `status`, `capture`, `analyze` with `basic_voltage` or `timing_edges` | under 1 KB |
| `analyze` with `gpio_events` | up to 40 KB per busy pin; under 1 KB per pin with `"max_rle_events":8` |
| `capabilities` | several KB; read once per session, filter with `jq` |
| `slice --bins 50`, one channel | 2–3 KB |
| `slice` without `--bins` | over 100 KB with several channels; always pass `--bins` |
| `slice --transitions` | up to 16,384 entries; keep the window short |

## Retries

| Result | Action |
|---|---|
| `ConnectionLost` or `RequestTimeout` on `capture` | repeat with the `request_id` from the error; it returns the same capture for 5 minutes (`deduplicated: true`) |
| `ConnectionFailed` or `TlsFailed` | nothing was sent: fix the connection, then repeat the command unchanged |
| `ConnectionLost` or `RequestTimeout` on `settings` | run `scope-cli settings list` first: the change may have been made |
| `ConnectionLost` or `RequestTimeout` on `config --set` | run `scope-cli config` first: the change may have been applied |
| `QueueFull` | wait a second, then repeat |
| `ConfigRevisionMismatch` | someone changed the configuration: read it again before changing it |
| `CaptureTimeout` | the trigger never fired: check `trigger`, the probe and the level, or use `trigger.mode=auto` |
| exit `2` | the command is wrong; do not repeat it unchanged |

## Manual Lock

`ManualLockActive` means a person is working at the bench. Tell them and wait. Never run `lock release-admin` or `hardware release` unless the user asks for exactly that.
