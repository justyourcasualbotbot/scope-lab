import { describe, expect, it } from "vitest";
import { analogBars, ColumnBars, ColumnMap, ColumnMasks } from "../../src/ui-kit/plot/columns";

const IDENTITY = { scale: -1, offset: 100, top: 0, bottom: 200 };

function mapOf(binCount: number, columns: number, view = { tStartNs: 0, tEndNs: 100 }): ColumnMap {
  const map = new ColumnMap();
  map.update({ tStartNs: 0, tEndNs: 100, binCount }, view, columns);
  return map;
}

/** [top, bottom] per column for min/max pairs, with y = 100 - value. */
function barsOf(map: ColumnMap, pairs: readonly number[]): [number, number][] {
  const bars = new ColumnBars();
  analogBars(map, Float32Array.from(pairs), IDENTITY, bars);
  const result: [number, number][] = [];
  for (let c = map.begin; c < map.end; c++) {
    result.push([bars.top[c] as number, bars.bottom[c] as number]);
  }
  return result;
}

describe("ColumnMap", () => {
  it.each([
    [1200, 1000],
    [1200, 333],
    [1200, 1200],
    [7, 3],
  ])("puts each of %d bins into exactly one of %d columns", (bins, columns) => {
    const map = mapOf(bins, columns);
    let next = 0;
    for (let c = 0; c < columns; c++) {
      expect(map.first[c]).toBe(next);
      next = (map.last[c] as number) + 1;
    }
    expect(next).toBe(bins);
  });

  it("stretches the visible bins over all columns", () => {
    const map = mapOf(10, 100, { tStartNs: 40, tEndNs: 60 });
    expect(map.stretched).toBe(true);
    expect([map.first[0], map.first[49], map.first[50], map.first[99]]).toEqual([4, 4, 5, 5]);
  });

  it("leaves columns outside the frame empty", () => {
    const map = mapOf(10, 100, { tStartNs: -100, tEndNs: 100 });
    expect([map.begin, map.end]).toEqual([50, 100]);
    const beside = mapOf(10, 100, { tStartNs: 100, tEndNs: 200 });
    expect(beside.end - beside.begin).toBe(0);
  });

  it("still shows a frame that is narrower than one column", () => {
    const map = mapOf(1200, 100, { tStartNs: -1e6, tEndNs: 1e6 });
    expect(map.end - map.begin).toBe(1);
    expect([map.first[map.begin], map.last[map.begin]]).toEqual([0, 1199]);
  });

  it("reuses its arrays", () => {
    const map = mapOf(10, 100);
    const { first } = map;
    map.update({ tStartNs: 0, tEndNs: 100, binCount: 20 }, { tStartNs: 0, tEndNs: 50 }, 80);
    expect(map.first).toBe(first);
  });
});

describe("analogBars", () => {
  it("keeps the extremes when several bins share a column", () => {
    const pairs = [0, 1, -5, 2, 0, 1, 0, 9];
    expect(barsOf(mapOf(4, 2), pairs)).toEqual([
      [98, 105],
      [91, 100],
    ]);
  });

  it("closes the gap of a steep edge in both directions", () => {
    const rising = barsOf(mapOf(2, 2), [0, 0, 50, 50]);
    expect(rising[1]).toEqual([50, 100]);
    const falling = barsOf(mapOf(2, 2), [50, 50, 0, 0]);
    expect(falling[1]).toEqual([50, 100]);
  });

  it("draws one single sample as an unbroken line", () => {
    const bars = barsOf(mapOf(1, 50), [7, 7]);
    expect(bars).toHaveLength(50);
    expect(bars.every(([top, bottom]) => top === 93 && bottom === 93)).toBe(true);
  });

  it("joins stretched single samples by a straight line", () => {
    const bars = barsOf(mapOf(2, 20), [0, 0, 40, 40]);
    expect(bars[4]?.[1]).toBe(100);
    expect(bars[15]?.[0]).toBe(60);
    const middle = bars[10]?.[0] as number;
    expect(middle).toBeGreaterThan(70);
    expect(middle).toBeLessThan(90);
  });

  it("spreads a passing slope over the columns of its bin", () => {
    const bars = barsOf(mapOf(3, 30), [0, 0, 0, 40, 40, 40]);
    expect(bars[10]?.[0]).toBeGreaterThan(90);
    expect(bars[19]?.[0]).toBe(60);
  });

  it("keeps a stretched noisy range at its full height", () => {
    const bars = barsOf(mapOf(3, 30), [-10, 10, -30, 30, -10, 10]);
    expect(bars.slice(10, 20).every(([top, bottom]) => top === 70 && bottom === 130)).toBe(true);
  });

  it("stays inside the lane", () => {
    expect(barsOf(mapOf(1, 1), [-1000, 1000])).toEqual([[0, 200]]);
  });
});

describe("ColumnMasks", () => {
  it("merges levels and counts a toggle as both", () => {
    const masks = new ColumnMasks();
    masks.update(
      mapOf(4, 2),
      Uint16Array.from([0b01, 0b10, 0, 0b11, 0, 0, 0, 0, 0b100, 0, 0b1, 0]),
    );
    expect([masks.low[0], masks.high[0]]).toEqual([0b11, 0b10]);
    expect([masks.low[1], masks.high[1]]).toEqual([0b100, 0b101]);
  });
});
