import { beforeEach, describe, expect, it } from "vitest";
import { type FrameClock, LayerLoop } from "../../src/ui-kit/plot/layer_loop";
import { createPlotStats, type LayerName, type PlotStats } from "../../src/ui-kit/plot/plot_stats";

class ManualClock implements FrameClock {
  callbacks = new Map<number, () => void>();
  time = 0;
  private next = 1;
  requests = 0;

  request(callback: () => void): number {
    this.requests += 1;
    this.callbacks.set(this.next, callback);
    return this.next++;
  }
  cancel(handle: number): void {
    this.callbacks.delete(handle);
  }
  now(): number {
    return this.time;
  }
  displayFrame(): void {
    const due = [...this.callbacks.values()];
    this.callbacks.clear();
    for (const callback of due) callback();
  }
}

describe("LayerLoop", () => {
  let clock: ManualClock;
  let stats: PlotStats;
  let drawn: LayerName[];
  let beforeDraw: () => void;
  let postponed: boolean;
  let loop: LayerLoop;

  beforeEach(() => {
    clock = new ManualClock();
    stats = createPlotStats();
    drawn = [];
    beforeDraw = () => undefined;
    postponed = false;
    const draw = (layer: LayerName) => () => {
      drawn.push(layer);
      clock.time += 2;
    };
    loop = new LayerLoop(
      {
        postpone: () => postponed,
        beforeDraw: () => beforeDraw(),
        draw: { grid: draw("grid"), traces: draw("traces"), overlay: draw("overlay") },
      },
      stats,
      clock,
    );
  });

  it("draws only what is dirty, once per display frame", () => {
    loop.invalidate("overlay");
    loop.invalidate("overlay");
    expect(clock.callbacks.size).toBe(1);
    clock.displayFrame();
    expect(drawn).toEqual(["overlay"]);
    expect(stats.layers.overlay).toEqual({ redraws: 1, lastMs: 2, maxMs: 2, totalMs: 2 });
  });

  it("stops asking for frames when nothing is dirty", () => {
    loop.invalidate("traces");
    clock.displayFrame();
    expect(clock.callbacks.size).toBe(0);
  });

  it("draws changes made just before drawing in the same frame", () => {
    beforeDraw = () => loop.invalidate("grid");
    loop.invalidate("traces");
    clock.displayFrame();
    expect(drawn).toEqual(["grid", "traces"]);
    expect(clock.callbacks.size).toBe(0);
  });

  it("does nothing while hidden and catches up afterwards", () => {
    loop.invalidate("grid");
    loop.setVisible(false);
    loop.invalidate("traces");
    loop.drawNow();
    clock.displayFrame();
    expect(drawn).toEqual([]);
    loop.setVisible(true);
    clock.displayFrame();
    expect(drawn).toEqual(["grid", "traces"]);
  });

  it("replaces the waiting frame when asked to draw at once", () => {
    loop.invalidate("grid", "traces", "overlay");
    loop.drawNow();
    expect(drawn).toEqual(["grid", "traces", "overlay"]);
    expect(clock.callbacks.size).toBe(0);
  });

  it("draws a live frame without asking for a display frame first", () => {
    loop.drawNow("traces");
    expect(drawn).toEqual(["traces"]);
    expect(clock.requests).toBe(0);
    // What cannot be drawn now is drawn on return.
    loop.setVisible(false);
    loop.drawNow("grid");
    loop.setVisible(true);
    clock.displayFrame();
    expect(drawn).toEqual(["traces", "grid"]);
  });

  it("draws a postponed frame only once, when told to", () => {
    postponed = true;
    loop.invalidate("traces");
    clock.displayFrame();
    expect(drawn).toEqual([]);
    loop.drawNow();
    expect(drawn).toEqual(["traces"]);
    expect(clock.callbacks.size).toBe(0);
  });

  it("draws in the next frame when a postponed one is not followed up", () => {
    postponed = true;
    loop.invalidate("traces");
    clock.displayFrame();
    clock.displayFrame();
    expect(drawn).toEqual(["traces"]);
  });
});
