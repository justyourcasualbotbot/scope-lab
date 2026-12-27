import { describe, expect, it } from "vitest";
import {
  describeMeasurements,
  plainWarning,
  sortWarnings,
  writtenJson,
} from "../../src/views/measure/results";
import { parseSchema } from "../../src/views/measure/schema";

describe("params schema", () => {
  it("reads each kind that the form has", () => {
    const fields = parseSchema({
      required: ["mode"],
      properties: {
        mode: { type: "string", enum: ["a", "b"], default: "b", description: "Which." },
        level: { type: "number", exclusiveMinimum: 0, maximum: 5 },
        count: { type: "integer", minimum: 1 },
        on: { type: "boolean" },
        pins: { type: "array", items: { type: "integer", minimum: 0, maximum: 15 } },
      },
    });
    expect(fields.map((field) => field.kind)).toEqual([
      "enum",
      "number",
      "number",
      "boolean",
      "pins",
    ]);
    expect(fields[0]).toMatchObject({ required: true, fallback: "b", help: "Which." });
    expect(fields[1]).toMatchObject({ rule: { min: 0, exclusiveMin: true, max: 5 } });
    expect(fields[2]).toMatchObject({ rule: { min: 1, integer: true } });
  });

  it("leaves out what it does not understand, and never fails", () => {
    for (const schema of [null, 1, "x", [], {}, { properties: 3 }]) {
      expect(parseSchema(schema)).toEqual([]);
    }
    const fields = parseSchema({
      required: "mode",
      properties: {
        a: null,
        b: { type: "object" },
        c: { type: "string" },
        d: { enum: [] },
        e: { enum: [{ x: 1 }] },
        f: { type: "array" },
        g: { type: "array", items: { type: "integer", minimum: 0, maximum: 99 } },
        h: { anyOf: [] },
        kept: { type: "number" },
      },
    });
    expect(fields.map((field) => field.name)).toEqual(["kept"]);
  });
});

describe("measurement text", () => {
  it("shows an unknown plugin as keys and values", () => {
    const { rows, table } = describeMeasurements("other", {
      channel: "A",
      n: 1,
      deep: { x: [1] },
      empty: null,
      long: "y".repeat(500),
    });
    expect(table).toBeNull();
    expect(rows.slice(0, 4).map((row) => `${row.name}=${row.value}`)).toEqual([
      "channel=A",
      "n=1",
      'deep={"x":[1]}',
      "empty=–",
    ]);
    expect(rows[4]?.value).toHaveLength(201);
  });

  it("keeps odd values of a known plugin readable", () => {
    const { rows } = describeMeasurements("basic_voltage", { v_pp: "many", v_min: null });
    expect(rows.map((row) => row.value)).toEqual(["many", "–"]);
  });

  it("does not take a broken edge list for a table", () => {
    const { rows, table } = describeMeasurements("gpio_events", { channels: [1] });
    expect(table).toBeNull();
    expect(rows).toEqual([{ name: "channels", value: "[1]" }]);
  });

  it("says warnings in plain words", () => {
    expect(
      plainWarning("Channel B clipped on 5 of 100 samples; voltage metrics may be inaccurate"),
    ).toContain("Channel B leaves its range in 5 of 100 samples");
    const sorted = sortWarnings([
      "RLE summary for D3 truncated to max_rle_events (4); total events: 9",
      "Unheard of",
    ]);
    expect(sorted.warnings).toEqual(["Unheard of"]);
    expect(sorted.cut).toContain("The event list of D3 stops early");
    expect(plainWarning("Unheard of")).toBe("Unheard of");
  });

  it("cuts long lists in the page only", () => {
    const response = {
      capture_id: "c",
      plugin: "p",
      kind: "measurement" as const,
      duration_us: 1,
      warnings: [],
      measurements: { list: Array.from({ length: 25 }, (_, i) => i) },
    };
    expect(writtenJson(response, true)).toContain("5 more");
    expect(writtenJson(response)).not.toContain("5 more");
  });
});
