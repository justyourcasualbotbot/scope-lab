import { describe, expect, it } from "vitest";
import { PenCoverage } from "../../src/ui-kit/plot/pen_coverage";
import { SignalPath } from "../../src/ui-kit/plot/signal_path";
import { stepsPerColumn } from "../../src/ui-kit/plot/trace_image";

const ROWS = 200;
const OPAQUE = 255;

interface Options {
  readonly columnsPerBin?: number;
  /** Column where bin 0 starts. */
  readonly origin?: number;
  readonly columns?: number;
  readonly pen?: number;
}

/** Alpha per pixel, `[column][row]`, for min/max pairs with y = 100 - value. */
function draw(pairs: readonly number[], options: Options = {}): number[][] {
  const { columnsPerBin = 1, origin = 0, pen = 1.5 } = options;
  const columns = options.columns ?? Math.round((pairs.length / 2) * columnsPerBin);
  const steps = stepsPerColumn(pen);
  const path = new SignalPath();
  path.update(
    Float32Array.from(pairs),
    { scale: -1, offset: 100, top: pen / 2, bottom: ROWS - pen / 2 },
    0,
    { origin, columnsPerBin },
    columns,
    steps,
    pen,
  );
  const pixels = new Uint32Array(columns * ROWS);
  new PenCoverage().draw(path, steps, pen, 0x123456, {
    pixels,
    stride: columns,
    columns,
    rows: ROWS,
  });
  return Array.from({ length: columns }, (_, column) =>
    Array.from({ length: ROWS }, (_, row) => (pixels[row * columns + column] as number) >>> 24),
  );
}

const flat = (value: number, count: number): number[] =>
  Array.from({ length: 2 * count }, () => value);

/** Bins of a function that is sampled 16 times per bin. */
function binned(count: number, value: (bin: number) => number): number[] {
  return Array.from({ length: count }, (_, bin) => {
    const samples = Array.from({ length: 16 }, (_, i) => value(bin + i / 16));
    return [Math.min(...samples), Math.max(...samples)];
  }).flat();
}

const sum = (values: readonly number[]): number => values.reduce((a, b) => a + b, 0);
const covered = (column: readonly number[]): number => sum(column) / OPAQUE;
const centre = (column: readonly number[]): number =>
  sum(column.map((alpha, row) => alpha * (row + 0.5))) / sum(column);

describe("analog lines", () => {
  it.each([1.5, 1.875, 3])("have the pen's width on every slope (pen %d)", (pen) => {
    for (const slope of [0, 0.1, 0.5, 1, 3, 10]) {
      const bins = slope > 3 ? 14 : 40;
      const start = (-slope * bins) / 2;
      const middle = draw(
        binned(bins, (bin) => start + slope * bin),
        { pen },
      ).slice(4, -4);
      const across = sum(middle.map(covered)) / middle.length / Math.hypot(1, slope);
      expect(across / pen, `slope ${slope}`).toBeGreaterThan(0.93);
      expect(across / pen, `slope ${slope}`).toBeLessThan(1.15);
    }
  });

  it("move by fractions of a pixel, without a change of style", () => {
    const reference = draw(flat(0, 5))[2] as number[];
    for (let shift = 0; shift <= 1; shift += 0.125) {
      const column = draw(flat(shift, 5))[2] as number[];
      // Counting whole pixels makes the centre itself inexact by up to 0.09.
      expect(Math.abs(centre(reference) - centre(column) - shift)).toBeLessThan(0.1);
      expect(covered(column)).toBeCloseTo(1.5, 1);
      // Never dim: one row is always strong.
      expect(Math.max(...column)).toBeGreaterThanOrEqual(0.74 * OPAQUE);
    }
  });

  it("follow a gentle slope evenly, also when bins and columns do not match", () => {
    for (const columnsPerBin of [0.45, 0.9, 1.14, 2.3, 7]) {
      const slope = 0.3 * columnsPerBin;
      const columns = draw(
        binned(40, (bin) => slope * bin),
        { columnsPerBin },
      );
      // In the outermost bins the slope is not known.
      const skipped = 3 + Math.ceil(columnsPerBin);
      const middle = columns.slice(skipped, -skipped);
      for (const [index, column] of middle.entries()) {
        const expected = 100 - 0.3 * (index + skipped + 0.5);
        expect(Math.abs(centre(column) - expected), `${columnsPerBin}`).toBeLessThan(0.15);
      }
    }
  });

  it("change little when noise appears", () => {
    const clean = draw(flat(0, 9))[4] as number[];
    const noisy = draw(Array.from({ length: 9 }, () => [-0.05, 0.05]).flat())[4] as number[];
    for (const [row, alpha] of clean.entries()) {
      expect(Math.abs(alpha - (noisy[row] as number))).toBeLessThan(0.1 * OPAQUE);
    }
  });
});

describe("edges and peaks", () => {
  it.each([
    ["inside a bin", [...flat(0, 5), 0, 50, ...flat(50, 5)]],
    ["between two bins", [...flat(0, 5), ...flat(50, 5)]],
    ["falling", [...flat(50, 5), ...flat(0, 5)]],
  ])("an edge is one full column without gaps: %s", (_, pairs) => {
    for (const columnsPerBin of [0.9, 1, 1.14, 2.2]) {
      const columns = draw(pairs, { columnsPerBin });
      const full = columns.filter((column) =>
        column.slice(52, 99).every((alpha) => alpha === OPAQUE),
      );
      expect(full, `${columnsPerBin}`).toHaveLength(1);
      const touched = columns.filter((column) => (column[75] as number) > 0);
      expect(touched).toHaveLength(3);
    }
  });

  it("an edge at the trigger stays at the trigger", () => {
    const columns = draw([...flat(0, 20), ...flat(50, 20)], { columnsPerBin: 1.14 });
    const at = columns.findIndex((column) => column[75] === OPAQUE);
    expect(Math.abs(at + 0.5 - 20 * 1.14)).toBeLessThanOrEqual(0.5);
  });

  it.each([0.3, 0.9, 1, 1.14, 5])("a peak of one bin keeps its height (%d columns)", (width) => {
    const pairs = [...flat(0, 10), 0, 60, ...flat(0, 10)];
    const columns = draw(pairs, { columnsPerBin: width });
    // Some column is solid from the line to the peak.
    expect(columns.some((column) => column.slice(41, 99).every((alpha) => alpha === OPAQUE))).toBe(
      true,
    );
    // Nothing above the peak, apart from half the pen.
    expect(columns.every((column) => column[38] === 0)).toBe(true);
  });

  it("a noisy range that is stretched stays a full block", () => {
    const pairs = [-10, 10, -30, 30, -10, 10];
    const block = draw(pairs, { columnsPerBin: 10 }).slice(11, 19);
    expect(block.every((column) => column.slice(70, 130).every((a) => a === OPAQUE))).toBe(true);
  });

  it("stretched single samples are joined by straight lines", () => {
    const columns = draw([0, 0, 40, 40], { columnsPerBin: 10 });
    expect(centre(columns[2] as number[])).toBeCloseTo(100, 0);
    expect(centre(columns[17] as number[])).toBeCloseTo(60, 0);
    for (let column = 6; column < 14; column++) {
      expect(centre(columns[column] as number[])).toBeCloseTo(100 - 4 * (column - 4.5), 0);
    }
  });

  it("clipped signals are flat lines inside the lane", () => {
    const columns = draw(flat(1000, 5));
    expect(covered(columns[2] as number[])).toBeCloseTo(1.5, 1);
    expect(columns[2]?.[0]).toBe(OPAQUE);
  });
});

describe("frames that do not fill the view", () => {
  it("leave the rest empty", () => {
    const columns = draw(flat(0, 10), { origin: 50, columns: 100 });
    expect(columns.slice(0, 49).every((column) => sum(column) === 0)).toBe(true);
    expect(columns.slice(61).every((column) => sum(column) === 0)).toBe(true);
    expect(covered(columns[55] as number[])).toBeCloseTo(1.5, 1);
  });

  it("show a frame that is narrower than one column", () => {
    const pairs = Array.from({ length: 1200 }, () => [-20, 20]).flat();
    const columns = draw(pairs, { origin: 50.2, columnsPerBin: 1e-4, columns: 100 });
    expect(covered(columns[50] as number[])).toBeGreaterThan(40);
  });

  it("show a window far inside one bin", () => {
    const columns = draw(flat(7, 3), { origin: -5000, columnsPerBin: 4000, columns: 20 });
    expect(columns.every((column) => Math.abs(covered(column) - 1.5) < 0.1)).toBe(true);
  });
});

it("reuses its arrays", () => {
  const path = new SignalPath();
  const y = { scale: -1, offset: 100, top: 0, bottom: 200 };
  const minMax = Float32Array.from(flat(0, 50));
  path.update(minMax, y, 0, { origin: 0, columnsPerBin: 1 }, 50, 7, 1.5);
  const { top } = path;
  path.update(minMax, y, 0, { origin: 0, columnsPerBin: 0.9 }, 45, 7, 1.5);
  expect(path.top).toBe(top);
});
