import type { TimeWindow } from "../../types/index";

/**
 * Which bins of a frame each device-pixel column shows. The arrays only ever grow, so drawing
 * allocates nothing once the plot has reached its size.
 */
export class ColumnMap {
  /** Columns `begin <= c < end` have data; the others are outside the frame. */
  begin = 0;
  end = 0;
  /** First and last bin (inclusive) of column c. */
  first: Int32Array = new Int32Array(0);
  last: Int32Array = new Int32Array(0);
  /** Position of the column's centre between bin centres: 2.25 is a quarter past bin 2. */
  centre: Float64Array = new Float64Array(0);
  /** More than one column per bin. */
  stretched = false;
  columnsPerBin = 1;
  /** Column (with fraction) where bin 0 starts; may be far outside the plot. */
  origin = 0;

  update(frame: TimeWindow & { readonly binCount: number }, view: TimeWindow, columns: number) {
    if (this.first.length < columns) {
      this.first = new Int32Array(columns);
      this.last = new Int32Array(columns);
      this.centre = new Float64Array(columns);
    }
    this.begin = 0;
    this.end = 0;
    const { binCount } = frame;
    const frameSpan = frame.tEndNs - frame.tStartNs;
    const viewSpan = view.tEndNs - view.tStartNs;
    if (binCount <= 0 || columns <= 0 || !(frameSpan > 0) || !(viewSpan > 0)) {
      return;
    }
    const columnsPerNs = columns / viewSpan;
    const xStart = (frame.tStartNs - view.tStartNs) * columnsPerNs;
    const xEnd = (frame.tEndNs - view.tStartNs) * columnsPerNs;
    if (xEnd <= 0 || xStart >= columns) {
      return;
    }
    this.begin = Math.min(columns - 1, Math.max(0, Math.round(xStart)));
    // A frame narrower than one column still shows as one column.
    this.end = Math.max(this.begin + 1, Math.min(columns, Math.round(xEnd)));

    const binsPerColumn = binCount / (xEnd - xStart);
    this.columnsPerBin = 1 / binsPerColumn;
    this.origin = xStart;
    this.stretched = binsPerColumn < 1;
    const lastBin = binCount - 1;
    for (let c = this.begin; c < this.end; c++) {
      const position = (c - xStart) * binsPerColumn;
      if (this.stretched) {
        const middle = position + binsPerColumn / 2;
        const bin = clamp(Math.floor(middle), 0, lastBin);
        this.first[c] = bin;
        this.last[c] = bin;
        this.centre[c] = clamp(middle - 0.5, 0, lastBin);
      } else {
        // Each bin belongs to exactly one column, so a narrow peak stays narrow.
        const first = clamp(Math.floor(position + 1e-9), 0, lastBin);
        const next = Math.floor(position + binsPerColumn + 1e-9);
        this.first[c] = first;
        this.last[c] = clamp(next - 1, first, lastBin);
      }
    }
    if (!this.stretched) {
      // Rounding the frame edges to whole columns must not lose the outermost bins.
      if (xStart >= 0) {
        this.first[this.begin] = 0;
      }
      if (xEnd <= columns) {
        this.last[this.end - 1] = lastBin;
      }
    }
  }
}

function clamp(value: number, low: number, high: number): number {
  return Math.min(Math.max(value, low), high);
}

/** Vertical bar per column in device pixels, top and bottom inclusive. */
export class ColumnBars {
  top: Int32Array = new Int32Array(0);
  bottom: Int32Array = new Int32Array(0);

  reserve(columns: number): void {
    if (this.top.length < columns) {
      this.top = new Int32Array(columns);
      this.bottom = new Int32Array(columns);
    }
  }
}

export interface VerticalMapping {
  /** y = value * scale + offset, with y growing downwards (`scale` is negative). */
  readonly scale: number;
  readonly offset: number;
  readonly top: number;
  readonly bottom: number;
}

/**
 * Fills one bar per column with the merged minimum and maximum, then extends it to touch the
 * previous bar, so that steep edges have no gaps.
 */
export function analogBars(
  map: ColumnMap,
  minMax: Int16Array | Float32Array,
  y: VerticalMapping,
  out: ColumnBars,
): void {
  out.reserve(map.end);
  const { first, last, centre, stretched } = map;
  const lastBin = minMax.length / 2 - 1;
  const halfColumn = 0.5 / map.columnsPerBin;
  let previousTop = 0;
  let previousBottom = 0;
  for (let c = map.begin; c < map.end; c++) {
    const from = first[c] as number;
    const to = last[c] as number;
    let low = minMax[2 * from] as number;
    let high = minMax[2 * from + 1] as number;
    for (let bin = from + 1; bin <= to; bin++) {
      const binLow = minMax[2 * bin] as number;
      const binHigh = minMax[2 * bin + 1] as number;
      if (binLow < low) low = binLow;
      if (binHigh > high) high = binHigh;
    }
    if (stretched && low === high) {
      // Single samples are joined by a straight line.
      const position = centre[c] as number;
      const left = Math.floor(position);
      const fraction = position - left;
      if (fraction > 0) {
        const a = minMax[2 * left] as number;
        const b = minMax[2 * left + 2] as number;
        if (a === minMax[2 * left + 1] && b === minMax[2 * left + 3]) {
          low = a + (b - a) * fraction;
          high = low;
        }
      }
    } else if (stretched && from > 0 && from < lastBin) {
      // A signal that only passes through this bin is spread over its columns; repeating the
      // whole bar would put a notch in every slope. Any other range stays a full block.
      const slope = passThrough(minMax, from, low, high);
      if (slope !== 0) {
        const middle = (centre[c] as number) + 0.5 - from;
        const begin = Math.max(0, middle - halfColumn);
        const end = Math.min(1, middle + halfColumn);
        const range = high - low;
        const base = low;
        low = base + range * (slope > 0 ? begin : 1 - end);
        high = base + range * (slope > 0 ? end : 1 - begin);
      }
    }
    const top = clamp(Math.round(high * y.scale + y.offset), y.top, y.bottom);
    const bottom = clamp(Math.round(low * y.scale + y.offset), y.top, y.bottom);
    let joinedTop = top;
    let joinedBottom = bottom;
    if (c > map.begin) {
      if (top > previousBottom) joinedTop = previousBottom;
      if (bottom < previousTop) joinedBottom = previousTop;
    }
    out.top[c] = joinedTop;
    out.bottom[c] = joinedBottom;
    previousTop = top;
    previousBottom = bottom;
  }
}

/** 1 or -1 if the neighbours lie fully below and above the bin's range (or reversed), else 0. */
function passThrough(
  minMax: Int16Array | Float32Array,
  bin: number,
  low: number,
  high: number,
): -1 | 0 | 1 {
  const tolerance = (high - low) * 0.1;
  const previousLow = minMax[2 * bin - 2] as number;
  const previousHigh = minMax[2 * bin - 1] as number;
  const nextLow = minMax[2 * bin + 2] as number;
  const nextHigh = minMax[2 * bin + 3] as number;
  if (previousHigh <= low + tolerance && nextLow >= high - tolerance) return 1;
  if (previousLow >= high - tolerance && nextHigh <= low + tolerance) return -1;
  return 0;
}

/** Merged digital masks per column. */
export class ColumnMasks {
  low: Uint16Array = new Uint16Array(0);
  high: Uint16Array = new Uint16Array(0);

  update(map: ColumnMap, lowHighToggle: Uint16Array): void {
    if (this.low.length < map.end) {
      this.low = new Uint16Array(map.end);
      this.high = new Uint16Array(map.end);
    }
    for (let c = map.begin; c < map.end; c++) {
      let low = 0;
      let high = 0;
      const to = map.last[c] as number;
      for (let bin = map.first[c] as number; bin <= to; bin++) {
        const toggle = lowHighToggle[3 * bin + 2] as number;
        low |= (lowHighToggle[3 * bin] as number) | toggle;
        high |= (lowHighToggle[3 * bin + 1] as number) | toggle;
      }
      this.low[c] = low;
      this.high[c] = high;
    }
  }
}
