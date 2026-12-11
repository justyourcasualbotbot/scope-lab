# scope-lab — AI Agent Documentation

Concise, token-efficient operational and plugin authoring references for AI coding agents interacting with `scope-lab` via `scope-cli` or extending its analysis plugin set.

For task-oriented human engineer guides, see [User Documentation](../user/README.md). For repository build rules and hygiene constraints, see [AGENTS.md](../../AGENTS.md).

> **Note (Phase 0 Scaffold):** Guides marked **Planned** below are delivered alongside their owning feature stages and exercised at Gate 4. Planned paths are shown in code formatting until authored so this index contains zero broken links.

## Agent Operation (`docs/agent/operation/`)

| Reference | Status | Scope |
|---|---|---|
| `operation/workflow.md` | Planned (Phase 2 / Stage `2.2`) | Low-token capture/measure/slice loop, `expected_config_revision` checks, `request_id` idempotent retries, and `Manual` lock etiquette |
| `operation/remote-connections.md` | Planned (Phase 2 / Stage `2.2`) | Connection precedence (`--unix`/`--url`/`--token` > `SCOPED_*` > `~/.config/scoped/cli.json`), SSH reverse tunnels (`20700` & UDS), and LAN Bearer usage |

## Plugin Authoring & Schemas (`docs/agent/plugins/`)

Every plugin stage delivers both a human guide under `docs/user/plugins/<name>.md` and an agent schema reference under `docs/agent/plugins/<name>.md`.

| Reference | Tier | Status | Scope |
|---|---|---|---|
| `plugins/authoring-guide.md` | Core | Planned (Phase 1 / Stage `1.3`) | Stateless C++23 plugin interfaces (`IMeasurementPlugin`, `IMathPlugin`, `IDecoderPlugin`), `SCOPED_PLUGIN_*` CMake registration, golden fixtures, and dual-doc checklist |
| `plugins/basic_voltage.md` | Tier 1 | Planned (Phase 1 / Stage `1.3`) | Exact JSON params, `scope-cli analyze` invocation, and output schema for `basic_voltage` |
| `plugins/timing_edges.md` | Tier 1 | Planned (Phase 1 / Stage `1.3`) | Exact JSON params, `scope-cli analyze` invocation, and output schema for `timing_edges` |
| `plugins/gpio_events.md` | Tier 1 | Planned (Phase 1 / Stage `1.3`) | Exact JSON params, `scope-cli analyze` invocation, and output schema for `gpio_events` |
| `plugins/diff_channel.md` | Tier 1.5 | Planned (Phase 5 / Stage `5.1`) | Exact JSON params, `scope-cli analyze` invocation, and output schema for `diff_channel` |
| `plugins/decode_uart.md` | Tier 1.5 | Planned (Phase 5 / Stage `5.1`) | Exact JSON params, `scope-cli analyze` invocation, and output schema for `decode_uart` |
| `plugins/decode_spi.md` | Tier 1.5 | Planned (Phase 5 / Stage `5.1`) | Exact JSON params, `scope-cli analyze` invocation, and output schema for `decode_spi` |
| `plugins/decode_can.md` | Tier 1.5 | Planned (Phase 5 / Stage `5.1`) | Exact JSON params, `scope-cli analyze` invocation, and output schema for `decode_can` |

## Available Reference Docs

- [AGENTS.md](../../AGENTS.md) — canonical scripts, C++23 include-root isolation, feature toggles, and governance boundaries
- [API Projection](../api_projection.md) — wire DTO contracts, error codes, and binary WebSocket framing
- [Services & Resources Register](../services.md) — `portmap` claims (`20700`/`20710`), UDS fallback paths, and auth env vars
- [Project README](../../README.md) — workspace prerequisites and verbatim canonical command set
