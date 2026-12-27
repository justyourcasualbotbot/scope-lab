import { describe, expect, it } from "vitest";
import { formatFrequency, formatLevel, formatMoment } from "../../src/views/format";

describe("four digits", () => {
  it("are chosen after rounding, also at the edge of a unit", () => {
    expect(formatLevel(9.99996)).toBe("10.00 V");
    expect(formatLevel(0.99996)).toBe("1.000 V");
    expect(formatLevel(0.99996e-3)).toBe("1.000 mV");
    expect(formatLevel(0.99996)).not.toContain("mV");
    expect(formatMoment(999.96, "auto")).toBe("1.000 µs");
    expect(formatMoment(99.996, "auto")).toBe("100.0 ns");
    expect(formatFrequency(999_960)).toBe("1.000 MHz");
  });

  it("reach small values, and leave out what is only rounding", () => {
    expect(formatLevel(-0.00001)).toBe("−10.00 µV");
    expect(formatLevel(-7e-15)).toBe("0 V");
    expect(formatMoment(1.4e-11, "auto")).toBe("0 ns");
    expect(formatMoment(-0.5, "auto")).toBe("−0.5000 ns");
  });

  it.each([
    ["ns", "1250 ns", "−40.00 ns"],
    ["us", "1.250 µs", "−0.04000 µs"],
    ["ms", "0.001250 ms", "−0.00004000 ms"],
    ["s", "0.000001250 s", "−0.00000004000 s"],
  ] as const)("keep the unit %s when it is chosen", (units, plus, minus) => {
    expect(formatMoment(1250, units)).toBe(plus);
    expect(formatMoment(-40, units)).toBe(minus);
    expect(formatMoment(0, units)).toBe(`0 ${units === "us" ? "µs" : units}`);
  });
});
