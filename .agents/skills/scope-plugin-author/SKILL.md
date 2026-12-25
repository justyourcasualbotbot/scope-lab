---
name: scope-plugin-author
description: Add or change a scope-lab analysis plugin (measurement, math, protocol decoder) in C++23.
  Stateless interface, CMake toggle, golden fixture, tests, and the two required guides.
whenToUse: When writing, extending, or reviewing a plugin under src/plugins/. Not for using the
  oscilloscope or running existing plugins (see scope-ops).
---

# Scope plugin author

A plugin is a stateless C++23 class that reads one capture and returns measurements, a derived channel, or decoded packets. The full contract is the [Plugin Authoring Guide](../../../docs/agent/plugins/authoring-guide.md); this skill gives the order of work and the points that go wrong.

## Principles

1. **Stateless.** One instance serves concurrent calls. Keep state on the stack or in `PluginExecutionContext`.
2. **Reject bad parameters.** Unknown keys, wrong types and out-of-range values return `InvalidPluginParams`. The parser and `params_schema_json` must agree.
3. **No `NaN` in output.** Return `null` and explain it in `warnings`.
4. **Optional at build and run time.** The `minimal` preset must build without the plugin.

## Workflow

### 1. Read

Load the [authoring guide](../../../docs/agent/plugins/authoring-guide.md) and the closest existing plugin: `src/plugins/basic_voltage.cpp` for one channel, `timing_edges.cpp` for edges, `gpio_events.cpp` for digital pins and thresholds.

### 2. Implement and wire

Follow section 3 of the guide in order: source, CMake toggle, `target_sources`, registration, runtime allowlist. A missing registration shows up as `PluginNotFound`, a missing allowlist entry as `PluginDisabled`.

### 3. Test

Commit a small golden fixture (`tests/fixtures/<name>.{bin,json}`) with known expected values. Cover normal output, empty and one-sample slices, clipped and flat signals, every rejected parameter, and concurrent calls.

```bash
scripts/build.sh debug
scripts/test.sh debug -R <name>
scripts/test.sh minimal
scripts/test.sh dev-tsan -R <name>
```

### 4. Try it for real

```bash
build/debug/scoped --driver mock &
ID=$(build/debug/scope-cli capture --samples 20000 | jq -r .capture_id)
build/debug/scope-cli analyze "$ID" --plugin <name> --params '{...}'
build/debug/scope-cli capabilities | jq '.plugins[] | select(.id=="<name>")'
```

### 5. Document

Both guides are part of the same change: `docs/user/plugins/<name>.md` for people, `docs/agent/plugins/<name>.md` for agents. Update the tables in `docs/user/README.md`, `docs/agent/README.md` and `docs/user/plugins/overview.md`.

## Guardrails

- Never include another system's `*_system.h`; use the `*_types.h` headers.
- Never use `static` registration objects.
- Never edit `src/systems/hardware/` or `src/systems/acquisition/` for a plugin; those paths need the owner's review.
- Never write host paths into project files.
