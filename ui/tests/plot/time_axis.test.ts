import { describe, expect, it } from "vitest";
import {
  formatTime,
  limitWindow,
  niceStep,
  panWindow,
  pinchWindow,
  timeTicks,
  timeToX,
  xToTime,
  zoomWindow,
} from "../../src/ui-kit/plot/time_axis";

const view = { tStartNs: -100, tEndNs: 300 };
const scale = { view, left: 20, width: 800 };
const limits = { bounds: { tStartNs: -200, tEndNs: 600 }, minSpanNs: 10 };

describe("time and pixels", () => {
  it("maps both ways", () => {
    expect(timeToX(scale, -100)).toBe(20);
    expect(timeToX(scale, 300)).toBe(820);
    expect(xToTime(scale, timeToX(scale, 123.5))).toBeCloseTo(123.5, 9);
  });
});

describe("zoom and pan", () => {
  it("keeps the time under the pointer in place while zooming", () => {
    const zoomed = zoomWindow(view, 0.5, 0, limits);
    expect(zoomed.tEndNs - zoomed.tStartNs).toBe(200);
    expect(timeToX({ ...scale, view: zoomed }, 0)).toBeCloseTo(timeToX(scale, 0), 9);
  });

  it("stops at the smallest span and at the bounds", () => {
    const tiny = zoomWindow(view, 1e-6, 50, limits);
    expect(tiny.tEndNs - tiny.tStartNs).toBeCloseTo(10, 9);
    expect(zoomWindow(view, 100, 50, limits)).toEqual(limits.bounds);
  });

  it("keeps its span when panned against an edge", () => {
    expect(panWindow(view, 1e6, limits)).toEqual({ tStartNs: 200, tEndNs: 600 });
    expect(panWindow(view, -1e6, limits)).toEqual({ tStartNs: -200, tEndNs: 200 });
  });

  it("widens a window that is too narrow around its middle", () => {
    const wide = limitWindow({ tStartNs: 99, tEndNs: 101 }, limits);
    expect(wide).toEqual({ tStartNs: 95, tEndNs: 105 });
  });

  it("puts both fingers of a pinch back on their times", () => {
    const pinched = pinchWindow(scale, { tNs: 0, x: 120 }, { tNs: 100, x: 520 }, limits);
    expect(timeToX({ ...scale, view: pinched }, 0)).toBeCloseTo(120, 6);
    expect(timeToX({ ...scale, view: pinched }, 100)).toBeCloseTo(520, 6);
  });

  it("ignores a pinch whose fingers meet or cross", () => {
    expect(pinchWindow(scale, { tNs: 0, x: 200 }, { tNs: 100, x: 200 }, limits)).toBe(view);
    expect(pinchWindow(scale, { tNs: 0, x: 300 }, { tNs: 100, x: 200 }, limits)).toBe(view);
  });
});

describe("ticks", () => {
  it("chooses 1-2-5 steps", () => {
    expect([0.9, 1, 1.1, 2.1, 5.1, 70, 5000].map(niceStep)).toEqual([1, 1, 2, 5, 10, 100, 5000]);
  });

  it("labels round times including the trigger at zero", () => {
    const { ticks, stepNs } = timeTicks(
      { view: { tStartNs: -125_000, tEndNs: 375_000 }, left: 0, width: 1000 },
      7,
      80,
    );
    expect(stepNs).toBe(50_000);
    expect(ticks.map((tick) => tick.label)).toEqual([
      "−100 µs",
      "−50 µs",
      "0 µs",
      "50 µs",
      "100 µs",
      "150 µs",
      "200 µs",
      "250 µs",
      "300 µs",
      "350 µs",
    ]);
  });

  it.each([
    [-125_000, 375_000, 270],
    [1_234_567_800, 1_234_567_900, 270],
    [-3e9, 9e9, 1200],
    [122_250, 123_170, 1300],
  ])("leaves room between the labels of %d..%d in %d px", (tStartNs, tEndNs, width) => {
    const charWidth = 7;
    const { ticks, stepNs } = timeTicks(
      { view: { tStartNs, tEndNs }, left: 0, width },
      charWidth,
      80,
    );
    const spacing = (stepNs / (tEndNs - tStartNs)) * width;
    const longest = Math.max(...ticks.map((tick) => tick.label.length));
    expect(ticks.length).toBeGreaterThan(0);
    expect(spacing).toBeGreaterThan(longest * charWidth);
    expect(new Set(ticks.map((tick) => tick.label)).size).toBe(ticks.length);
  });

  it("uses only the decimals that the step needs", () => {
    expect(formatTime(1500, 500)).toBe("1.5 µs");
    expect(formatTime(-2_000_000, 1_000_000)).toBe("−2 ms");
    expect(formatTime(-0.0001, 100, 5000)).toBe("0.0 µs");
  });
});
