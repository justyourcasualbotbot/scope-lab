import { describe, expect, it } from "vitest";
import type { ApiWire } from "../../src/types/index";
import {
  type DraftState,
  effectiveConfig,
  NO_CHANGES,
  reconcile,
} from "../../src/views/config_effective";
import {
  type AcquisitionConfig,
  differences,
  type FieldPath,
  type FieldValue,
  fieldName,
  settingRule,
  writeField,
} from "../../src/views/config_fields";
import { parseNumber } from "../../src/views/number_text";

type Values = Partial<Record<FieldPath, FieldValue>>;

const A_RANGE = "channels.A.range_mv";
const B_RANGE = "channels.B.range_mv";
const A_PROBE = "channels.A.probe_attenuation";
const LEVEL = "trigger.threshold_v";
const SOURCE = "trigger.source";
const PIN = "trigger.digital_pin";

const channel = (id: "A" | "B") => ({
  channel: id,
  enabled: true,
  coupling: "DC" as const,
  range_mv: 2000,
  offset_v: 0,
  probe_attenuation: 1 as const,
});

/** A at ±2 V, trigger on A at 1 V, with `values` on top. */
function config(values: Values = {}): AcquisitionConfig {
  const base: AcquisitionConfig = {
    resolution_bits: 12,
    sample_rate_hz: 1e6,
    num_samples: 100,
    pre_trigger_ratio: 0.1,
    channels: [channel("A"), channel("B")],
    digital_ports: [
      { port: "PORT0", enabled: true, threshold_v: 1.5 },
      { port: "PORT1", enabled: true, threshold_v: 1.5 },
    ],
    trigger: {
      mode: "auto",
      source: "A",
      direction: "rising",
      threshold_v: 1,
      auto_trigger_ms: 100,
    },
  };
  for (const [path, value] of Object.entries(values)) writeField(base, path as FieldPath, value);
  return base;
}

const edited = (values: Values): DraftState => ({
  edits: new Map(Object.entries(values) as [FieldPath, FieldValue][]),
  refused: new Map(),
});

describe("the effective configuration", () => {
  const port0 = { [SOURCE]: "PORT0", [PIN]: 3 };
  it.each<[string, Values, Values, Values, boolean]>([
    // name, edits, what is active, what differs from it, whether the level was moved
    ["nothing edited, level outside", {}, { [A_RANGE]: 200, [LEVEL]: 9 }, {}, false],
    ["other field, level outside", { num_samples: 5 }, { [LEVEL]: 9 }, { num_samples: 5 }, false],
    ["range up", { [A_RANGE]: 5000 }, {}, { [A_RANGE]: 5000 }, false],
    ["range down", { [A_RANGE]: 200 }, {}, { [A_RANGE]: 200, [LEVEL]: 0.2 }, true],
    [
      "range down, level negative",
      { [A_RANGE]: 200 },
      { [LEVEL]: -1 },
      { [A_RANGE]: 200, [LEVEL]: -0.2 },
      true,
    ],
    ["range of another channel", { [B_RANGE]: 200 }, {}, { [B_RANGE]: 200 }, false],
    [
      "probe down",
      { [A_PROBE]: 1 },
      { [A_PROBE]: 10, [LEVEL]: 9 },
      { [A_PROBE]: 1, [LEVEL]: 2 },
      true,
    ],
    ["level, foreign range", { [LEVEL]: 1.5 }, { [A_RANGE]: 200 }, { [LEVEL]: 0.2 }, true],
    ["range, foreign level", { [A_RANGE]: 1000 }, { [LEVEL]: 0.3 }, { [A_RANGE]: 1000 }, false],
    [
      "source with a smaller range",
      { [SOURCE]: "B" },
      { [B_RANGE]: 500 },
      { [SOURCE]: "B", [LEVEL]: 0.5 },
      true,
    ],
    [
      "EXT has no range",
      { [SOURCE]: "EXT", [LEVEL]: 9 },
      {},
      { [SOURCE]: "EXT", [LEVEL]: 9 },
      false,
    ],
    ["port: its first pin", { [SOURCE]: "PORT1" }, {}, { [SOURCE]: "PORT1", [PIN]: 8 }, false],
    ["other port", { [SOURCE]: "PORT1" }, port0, { [SOURCE]: "PORT1", [PIN]: 8 }, false],
    ["port to channel", { [SOURCE]: "A" }, port0, { [SOURCE]: "A", [PIN]: undefined }, false],
    ["pin", { [PIN]: 5 }, port0, { [PIN]: 5 }, false],
    ["pin of the other port", { [PIN]: 5 }, { [SOURCE]: "PORT1", [PIN]: 12 }, {}, false],
    ["pin without a port", { [PIN]: 5 }, {}, {}, false],
    ["level without a channel", { [LEVEL]: 1.5 }, port0, {}, false],
    ["port without a pin, nothing edited", {}, { [SOURCE]: "PORT0" }, {}, false],
    [
      "time that the mode does not use",
      { "trigger.auto_trigger_ms": 7 },
      { "trigger.mode": "normal" },
      {},
      false,
    ],
  ])("%s", (_name, edits, active, expected, moved) => {
    const base = config(active);
    const result = effectiveConfig(base, edited(edits).edits);
    expect(result.config).toEqual(config({ ...active, ...expected }));
    expect(result.levelMoved).toBe(moved);
    expect(differences(base, result.config).sort()).toEqual(Object.keys(expected).sort());
  });

  it("brings the level back with the range", () => {
    const { edits } = edited({ [LEVEL]: 1.5 });
    const levels = [2000, 200, 1000, 5000].map(
      (range) => effectiveConfig(config({ [A_RANGE]: range }), edits).config.trigger.threshold_v,
    );
    expect(levels).toEqual([1.5, 0.2, 1, 1.5]);
  });
});

describe("a change underneath", () => {
  const rebased = (state: DraftState, active: Values) => {
    const { edits, refused, dropped } = reconcile(config(active), null, state);
    return { edits: Object.fromEntries(edits), refused: [...refused.keys()], dropped };
  };

  it("ends edits that are active now, without a word", () => {
    expect(rebased(edited({ [A_RANGE]: 5000, num_samples: 5 }), { [A_RANGE]: 5000 })).toEqual({
      edits: { num_samples: 5 },
      refused: [],
      dropped: [],
    });
  });

  it.each<[string, Values, Values, FieldPath[]]>([
    ["pin, other port", { [PIN]: 3 }, { [SOURCE]: "PORT1", [PIN]: 12 }, [PIN]],
    ["pin, channel", { [PIN]: 3 }, {}, [PIN]],
    ["pin with its own source", { [SOURCE]: "PORT0", [PIN]: 3 }, { [SOURCE]: "B" }, []],
    ["level, port", { [LEVEL]: 1.5 }, { [SOURCE]: "PORT0", [PIN]: 0 }, [LEVEL]],
    ["level, smaller range", { [LEVEL]: 1.5 }, { [A_RANGE]: 200 }, []],
    [
      "auto time, other mode",
      { "trigger.auto_trigger_ms": 7 },
      { "trigger.mode": "normal" },
      ["trigger.auto_trigger_ms"],
    ],
  ])("names what no longer applies: %s", (_name, edits, active, dropped) => {
    expect(rebased(edited(edits), active).dropped).toEqual(dropped);
  });

  it("checks refused text against the new limits", () => {
    const typed: DraftState = {
      ...NO_CHANGES,
      refused: new Map([[LEVEL, { text: "4", before: undefined }]]),
    };
    expect(rebased(typed, {})).toMatchObject({ edits: {}, refused: [LEVEL] });
    expect(rebased(typed, { [A_RANGE]: 5000 })).toMatchObject({
      edits: { [LEVEL]: 4 },
      refused: [],
    });
    expect(rebased(typed, { "trigger.mode": "none" }).dropped).toEqual([LEVEL]);
  });
});

describe("rules of the fields", () => {
  it("take the longest automatic trigger time from the oscilloscope", () => {
    const limits = { auto_trigger_ms_max: 5000 } as ApiWire.CapabilitiesResponse;
    expect(settingRule("trigger.auto_trigger_ms", config(), limits)?.max).toBe(5000);
  });

  it("take the limit itself, whatever the probe makes of it", () => {
    for (const range_mv of [10, 20, 50, 100, 200, 500, 1000]) {
      for (const probe of [1, 10, 100]) {
        const rule = settingRule(LEVEL, config({ [A_RANGE]: range_mv, [A_PROBE]: probe }), null);
        const limit = String(Number(((range_mv * probe) / 1000).toFixed(6)));
        expect(parseNumber(limit, rule ?? {})).toEqual({ value: Number(limit) });
      }
    }
  });

  it("tell a negative whole number the limits, also where the value is sent as typed", () => {
    for (const exact of [true, false]) {
      const rule = { min: 1, max: 9, integer: true, exact };
      expect(parseNumber("-5", rule)).toEqual({ error: "Between 1 and 9." });
      expect(parseNumber("1,5", rule)).toEqual({
        error: "Type a whole number without separators.",
      });
    }
  });

  it("name every field as the form does", () => {
    const names = (
      ["channels.A.range_mv", "digital_ports.PORT0.threshold_v", PIN, "channels.B.enabled"] as const
    ).map(fieldName);
    expect(names).toEqual(["Channel A range", "PORT0 threshold", "Trigger pin", "Channel B"]);
  });
});
