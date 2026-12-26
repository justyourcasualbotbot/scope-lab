import { describe, expect, it } from "vitest";
import { ColumnMap, ColumnMasks } from "../../src/ui-kit/plot/columns";

function mapOf(binCount: number, columns: number, view = { tStartNs: 0, tEndNs: 100 }): ColumnMap {
  const map = new ColumnMap();
  map.update({ tStartNs: 0, tEndNs: 100, binCount }, view, columns);
  return map;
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
