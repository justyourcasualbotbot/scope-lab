import { afterEach, describe, expect, it, vi } from "vitest";
import { formatFrequency, formatLevel, formatMoment, formatWhen } from "../../src/views/format";

describe("a time in a list", () => {
  afterEach(() => vi.useRealTimers());
  const at = (...when: [number, number, number, number, number, number]): number =>
    new Date(...when).getTime() * 1e6;

  it("gets a date on the next day, without the page being loaded again", () => {
    vi.useFakeTimers();
    vi.setSystemTime(new Date(2026, 11, 31, 23, 59, 0));
    const taken = at(2026, 11, 31, 14, 3, 22);
    expect(formatWhen(taken)).toBe("14:03:22");
    vi.setSystemTime(new Date(2027, 0, 1, 0, 1, 0));
    expect(formatWhen(taken)).toBe("31 Dec 2026 14:03:22");
  });
});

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
