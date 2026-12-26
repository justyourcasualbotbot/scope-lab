# Plugin Authoring Guide (C++23 Stateless Plugins)

Compact engineering reference for AI agents and contributors adding an analysis plugin to `scope-lab`.

- Related: [Agent Documentation](../README.md) | [User Plugins Overview](../../user/plugins/overview.md) | [API Projection](../../api_projection.md) | [AGENTS.md](../../../AGENTS.md)

---

## 1. Stateless Plugin Interfaces

All plugin contracts live in `include/system/systems/analysis/plugin_interfaces.h` (`namespace ws::systems::analysis`). Every plugin inherits one concrete base derived from `IAnalysisPlugin`:

| Base Interface | `PluginKind` | Pure `const` Execution Signature |
|---|---|---|
| `IMeasurementPlugin` | `PluginKind::Measurement` (`"measurement"`) | `AnalysisResult<MeasurementResult> execute(PluginExecutionContext& ctx, std::string_view params_json) const override` |
| `IMathPlugin` | `PluginKind::Math` (`"math"`) | `AnalysisResult<MathChannelOutput> execute(PluginExecutionContext& ctx, std::string_view params_json) const override` |
| `IDecoderPlugin` | `PluginKind::Decoder` (`"decoder"`) | `AnalysisResult<std::vector<DecodedPacket>> execute(PluginExecutionContext& ctx, std::string_view params_json) const override` |

### Hard Invariants
- **Zero mutable member state:** Plugins are shared across concurrent calls via `std::shared_ptr<const IAnalysisPlugin>`. Store all per-invocation state on the stack or inside `ctx`.
- **Never use static-init registration:** No `static Registrar` globals. All built-in plugins register explicitly in `register_builtin_plugins()`.
- **Shared parameter names:** Name the inputs `channel`, `reference_channel` and `pins`, and give `channel` its `default` in `params_schema_json`. `analysis.completed` reports the used `channels` from these names.
- **Strict parameter validation:** Parse `params_json` with `nlohmann::json::parse(..., nullptr, false)` (non-throwing). Reject non-object JSON, unknown keys (`additionalProperties: false`), invalid types, `NaN`/`Inf`, and out-of-range values with `AnalysisErrorCode::InvalidPluginParams`.
- **Canonical Draft-07 `params_schema_json`:** `descriptor().params_schema_json` MUST be a valid compact Draft-07 JSON Schema object string (`{"type":"object","additionalProperties":false,"properties":{...}}`) matching the parser verbatim.
- **No `NaN`/`Inf` in JSON output:** Emit `null` + a human-readable string in `warnings` when a metric is undefined on the input slice. Return `AnalysisErrorCode::PluginExecutionFailed` on an empty (`0`-sample) slice.
- **System isolation & header rules:** Never include peer `*_system.h` headers (`acquisition_system.h`, `hardware_system.h`, `config_system.h`). Use only `<systems/analysis/plugin_interfaces.h>`, `<systems/analysis/analysis_types.h>`, `<systems/acquisition/acquisition_types.h>`. Project headers use plain `.h` with named `SCOPE_LAB_<PATH>_H_` guards — never `#pragma once`.

---

## 2. `PluginExecutionContext`, `FloatScratchArena` & `PluginLogicSource`

Use `PluginExecutionContext` for zero-copy capture access and zero-allocation scaling:

| Method | Behavior & Allocations |
|---|---|
| `metadata()`, `capture_view()` | Read-only capture `SampleMetadata` and `CaptureViewRef` (RAM or 64B-aligned `mmap`). |
| `slice_start_index()`, `slice_sample_count()`, `slice_t_start_ns()`, `slice_t_end_ns()`, `sample_interval_ns()` | Exact active viewport slice bounds (already clamped by `AnalysisSystem`). |
| `max_decoded_frames_per_call()` | Runtime decoder packet ceiling (`[1..1000000]`). Respect early to avoid wasted work; `AnalysisSystem` also enforces truncation with a warning. |
| `has_analog_channel(ch)`, `analog_scale(ch)`, `raw_analog_span(ch)` | Zero-copy `std::span<const std::int16_t>` + `ChannelScale` (use `scale->is_clipped(raw)` for exact ADC clip checks without float conversion). Returns `MissingInputChannel` if absent. |
| `materialize_analog_channel(ch)` | Scales `int16_t` -> `float` volts into `AnalysisSystem`'s reusable 64-byte-aligned 4-slot `FloatScratchArena` (**0 post-warmup heap allocs**; cached per channel per call). Returns `MissingInputChannel` if absent. |
| `has_digital_port(port)`, `digital_port_span(port)` | Zero-copy `std::span<const std::int16_t>` for `PORT0` (`0`) / `PORT1` (`1`). Returns `MissingInputChannel` if absent. |
| `make_logic_source(LogicSourceSpec)` | Zero-alloc `PluginLogicSource` over hardware MSO pin (`D0..D15`) or raw `int16_t` analog Schmitt trigger `(v_low, v_high)` using precomputed integer thresholds. |
| `make_logic_source(std::span<const float>, v_low, v_high)` | Zero-alloc `PluginLogicSource` over derived float spans (e.g. `diff_channel` output). Iterate edges with `src.for_each_edge(...)` or `src.next_edge(edge)`. |

---

## 3. Step-by-Step Wiring Checklist

Follow every step in order for a new plugin `<name>` (e.g. `diff_channel` / `DIFF_CHANNEL`):

1. **Implement plugin source (`src/plugins/<name>.cpp`):**
   - Implement `IMeasurementPlugin` / `IMathPlugin` / `IDecoderPlugin` in an anonymous namespace.
   - Export factory in `namespace ws::systems::analysis::plugins`:
     ```cpp
     [[nodiscard]] std::shared_ptr<const IAnalysisPlugin> create_<name>_plugin();
     ```
2. **Declare CMake toggle (`CMakeLists.txt`):**
   - All 7 MVP plugins (`BASIC_VOLTAGE`, `TIMING_EDGES`, `GPIO_EVENTS`, `DIFF_CHANNEL`, `DECODE_UART`, `DECODE_SPI`, `DECODE_CAN`) are already pre-declared in `CMakeLists.txt`, `CMakePresets.json` (`minimal`), and `tests/unit/smoke_test.cpp`.
   - When introducing a new post-MVP plugin toggle, register it via `scope_lab_declare_plugin(<UPPER_NAME> ON "Short description")` in `CMakeLists.txt`, add `"SCOPED_PLUGIN_<UPPER_NAME>": "OFF"` to the `minimal` preset in `CMakePresets.json`, and update the `SCOPED_PLUGIN_ENABLED_*` sum (`flag_sum == ws::kEnabledPluginCount`) and `kExpectedPlugins` list in `tests/unit/smoke_test.cpp`.
   - `cmake/generate_plugin_registry.cmake` generates `SCOPED_PLUGIN_ENABLED_<UPPER_NAME>` (`1` or `0`; forced `0` in `minimal` where `SCOPED_ENABLE_PLUGINS=OFF`).
3. **Wire conditional build (`src/plugins/CMakeLists.txt`):**
   ```cmake
   if(SCOPED_ENABLE_PLUGINS AND SCOPED_PLUGIN_<UPPER_NAME>)
     target_sources(ws-sys-analysis PRIVATE
       "${CMAKE_CURRENT_SOURCE_DIR}/<name>.cpp"
     )
     target_compile_definitions(ws-sys-analysis PRIVATE
       SCOPED_PLUGIN_IMPL_<UPPER_NAME>=1
     )
   endif()
   ```
   - Ensures zero `.cpp` sources compile or link when `SCOPED_ENABLE_PLUGINS=OFF` (`minimal`).
4. **Hook explicit factory registration (`src/details/systems/analysis/plugin_registry.cpp`):**
   - Forward-declare `create_<name>_plugin()` and register inside `register_builtin_plugins(PluginRegistry& registry)` guarded by **both** macros:
     ```cpp
     #if SCOPED_PLUGIN_ENABLED_<UPPER_NAME> &&       \
         defined(SCOPED_PLUGIN_IMPL_<UPPER_NAME>) && \
         SCOPED_PLUGIN_IMPL_<UPPER_NAME>
       (void)registry.register_plugin(plugins::create_<name>_plugin());
     #endif
     ```
5. **Add to default runtime allowlist (`config/systems/analysis.json`):**
   - Append `"<name>"` to both `values.enabled_plugins` and `fields.enabled_plugins.default`.
6. **Commit a deterministic golden fixture (`tests/fixtures/`):**
   - Add compact `soa_int16_le_v1` `<fixture>.bin` + `CaptureRawSidecar` `<fixture>.json` loadable via `CaptureStore::get_capture_view()` (`mmap`, 64B-aligned).
   - Reference the binary header and sidecar helpers in [`src/details/systems/acquisition/capture_store.h`](../../../src/details/systems/acquisition/capture_store.h) (`SoaBinHeader`, `encode_soa_bin_header`, `serialize_capture_sidecar_json`) and see [`tests/fixtures/analog_sine_clipped.json`](../../../tests/fixtures/analog_sine_clipped.json) as a concrete golden fixture example.
7. **Write Catch2 unit tests (`tests/unit/analysis/`):**
   - Construct contexts directly via `PluginExecutionContext::for_full_capture(view, max_frames)` and via `AnalysisSystem` on `ws::Bus`.
   - Must cover all 4 mandatory scenarios (`docs/testing_spec.md` §8):
     1. Nominal golden fixture output match within documented tolerance.
     2. Boundary / empty (`0`-sample) / short-buffer (`1`-sample) inputs.
     3. Clipped, noisy, flat, or malformed signal inputs returning structured outputs/warnings or typed `AnalysisError`.
     4. Runtime `PluginDisabled`, `InvalidPluginParams` (malformed JSON, unknown keys, out-of-range), `MissingInputChannel`, `minimal` (`PluginNotFound`), and TSan concurrent re-entrancy.
8. **Mandatory Dual Documentation (Same PR):**
   - Author human guide `docs/user/plugins/<name>.md` (practical, zero internal process jargon).
   - Author compact schema reference `docs/agent/plugins/<name>.md` (verbatim Draft-07 `params_schema`, CLI/REST examples, exact output fields/units, warnings & error codes).
   - Update both [docs/user/README.md](../../user/README.md) and [docs/agent/README.md](../README.md) (and [docs/user/plugins/overview.md](../../user/plugins/overview.md)) from `Planned — coming soon` to live relative links.

---

## 4. Verification Commands

Run canonical scripts only (never commit host absolute paths; zero warnings under `-Wall -Wextra -Wpedantic -Werror`):

```bash
scripts/lint.sh              # deps.json, path hygiene, clang-format, Clang 21 + clang-tidy
scripts/ci.sh fast           # debug, minimal (0 plugins), dev-asan, dev-tsan, UI checks
scripts/test.sh minimal      # confirm zero hard links when SCOPED_ENABLE_PLUGINS=OFF
```
