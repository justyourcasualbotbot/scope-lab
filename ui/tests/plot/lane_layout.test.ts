import { describe, expect, it } from "vitest";
import { layoutLanes, TAG_BAND_HEIGHT } from "../../src/ui-kit/plot/lane_layout";
import type { AnalogLane, PlotLanes } from "../../src/ui-kit/plot/plot_types";

function lanes(analog: number, digital: number): PlotLanes {
  return {
    analog: (["A", "B", "C", "D"] as const)
      .slice(0, analog)
      .map((channel): AnalogLane => ({ channel, tag: channel, minVolts: -1, maxVolts: 1 })),
    digital: Array.from({ length: digital }, (_, bit) => ({ bit, label: `D${bit}` })),
  };
}

describe("layoutLanes", () => {
  it.each([
    [1400, 800, 2, 4],
    [1400, 800, 4, 16],
    [360, 400, 4, 16],
    [320, 300, 1, 0],
    [800, 500, 0, 16],
  ])("keeps lanes apart and tags clear of the signal (%dx%d, %d+%d)", (width, height, a, d) => {
    const layout = layoutLanes(width, height, lanes(a, d), false);
    let bottom = 0;
    for (const box of [...layout.analog, ...layout.digital]) {
      expect(box.top).toBeGreaterThanOrEqual(bottom);
      expect(box.signalTop).toBeGreaterThan(box.top);
      expect(box.signalBottom).toBeGreaterThan(box.signalTop);
      bottom = box.top + box.height;
      expect(box.signalBottom).toBeLessThan(bottom);
    }
    for (const box of layout.analog) {
      expect(box.signalTop - box.top).toBe(TAG_BAND_HEIGHT);
    }
    const viewport = layout.lanesBottom - layout.lanesTop;
    expect(layout.overflow).toBe(Math.max(0, bottom - viewport));
  });

  it("shrinks to the minimum heights before it scrolls", () => {
    const regular = layoutLanes(1000, 300, lanes(4, 16), false);
    expect(regular.analog[0]?.height).toBe(60);
    expect(regular.digital[0]?.height).toBe(20);
    expect(regular.overflow).toBeGreaterThan(0);

    const compact = layoutLanes(360, 300, lanes(4, 16), true);
    expect(compact.analog[0]?.height).toBe(48);
    expect(compact.digital[0]?.height).toBe(18);
  });

  it("does not scroll when everything fits", () => {
    expect(layoutLanes(1400, 800, lanes(4, 16), false).overflow).toBe(0);
  });

  it("survives a plot without any space", () => {
    const layout = layoutLanes(0, 0, lanes(4, 16), false);
    expect(layout.plotRight).toBe(layout.plotLeft);
    expect(layout.lanesBottom).toBeGreaterThanOrEqual(layout.lanesTop);
  });
});
