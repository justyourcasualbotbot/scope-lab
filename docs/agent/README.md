# scope-lab — AI Agent Documentation

Concise, token-efficient operational and plugin references for AI coding agents interacting with `scope-lab` via `scope-cli` or extending its analysis plugin set.

- For task-oriented human guides, see [User Documentation](../user/README.md).
- For workspace bootstrap, CMake presets, and contributor specs, see the [Developer & Contributor Guide](../dev/README.md).
- For project overview and canonical commands, see the [Project README](../../README.md).

> **Using `scope-lab` Today on `dev`:** `scope-cli` and `scoped` are not yet built. Agents currently interact with the engine in-process via C++23 `ws::Bus` (`ws::sys::{config,hardware,acquisition,analysis,transport}`), over the live REST/WebSocket API of the harness in [`tests/stage_2_1_user_test.md`](../../tests/stage_2_1_user_test.md), and canonical repository wrappers under `scripts/` (see [`docs/dev/README.md`](../dev/README.md) and [`tests/integration/stage_1_3_phase1_pipeline_test.cpp`](../../tests/integration/stage_1_3_phase1_pipeline_test.cpp)).
>
> **Note:** References marked **Planned — coming soon** below will be published alongside their corresponding features. Planned file paths are shown in code formatting until available so this index contains zero broken links.

## Agent Operation (`docs/agent/operation/`)

| Reference | Status | Scope |
|---|---|---|
| `operation/workflow.md` | Planned — coming soon | Low-token capture/measure/slice loop, `expected_config_revision` checks, `request_id` idempotent retries, and `Manual` lock etiquette |
| `operation/remote-connections.md` | Planned — coming soon | Connection precedence (`--unix`/`--url`/`--token` > `SCOPED_*` > `~/.config/scoped/cli.json`), SSH reverse tunnels (`20700` & UDS), and LAN Bearer usage |

## Plugin Authoring & Schemas (`docs/agent/plugins/`)

Every plugin delivers both a human guide under `docs/user/plugins/<name>.md` and an agent schema reference under `docs/agent/plugins/<name>.md`.

| Reference | Category | Status | Scope |
|---|---|---|---|
| [`plugins/authoring-guide.md`](plugins/authoring-guide.md) | Core | **Available** | Stateless C++23 plugin interfaces (`IMeasurementPlugin`, `IMathPlugin`, `IDecoderPlugin`), `SCOPED_PLUGIN_*` CMake registration, golden fixtures, and dual-doc checklist |
| [`plugins/basic_voltage.md`](plugins/basic_voltage.md) | Measurement | **Available** | Exact JSON params, `scope-cli analyze` invocation, and output schema for `basic_voltage` |
| [`plugins/timing_edges.md`](plugins/timing_edges.md) | Measurement | **Available** | Exact JSON params, `scope-cli analyze` invocation, and output schema for `timing_edges` |
| [`plugins/gpio_events.md`](plugins/gpio_events.md) | Measurement | **Available** | Exact JSON params, `scope-cli analyze` invocation, and output schema for `gpio_events` |
| `plugins/diff_channel.md` | Math | Planned — coming soon | Exact JSON params, `scope-cli analyze` invocation, and output schema for `diff_channel` |
| `plugins/decode_uart.md` | Protocol Decoder | Planned — coming soon | Exact JSON params, `scope-cli analyze` invocation, and output schema for `decode_uart` |
| `plugins/decode_spi.md` | Protocol Decoder | Planned — coming soon | Exact JSON params, `scope-cli analyze` invocation, and output schema for `decode_spi` |
| `plugins/decode_can.md` | Protocol Decoder | Planned — coming soon | Exact JSON params, `scope-cli analyze` invocation, and output schema for `decode_can` |

## Available Reference Docs

- [Project README](../../README.md) — project status, quick start, and canonical command set
- [User Documentation](../user/README.md) — human installation, Web UI, CLI, hardware, and remote-access guides
- [Developer & Contributor Guide](../dev/README.md) — Docker workspace bootstrap, `$WS_ROOT`/`ws-libs`, `portmap`, CMake presets, and architecture specs
- [API Projection](../api_projection.md) — wire DTO contracts, error codes, and binary WebSocket framing
- [Services & Resources Register](../services.md) — `portmap` claims (`20700` / `20710`), UDS fallback paths, and auth env vars
- [Agent Workflow](../agent_workflow.md) — multi-agent execution protocol, handoffs, and review gates
- [AGENTS.md](../../AGENTS.md) — canonical scripts, C++23 build rules, feature toggles, and governance boundaries
