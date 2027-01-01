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
  /** More than one column per bin. */
  stretched = false;
  columnsPerBin = 1;
  /** Column (with fraction) where bin 0 starts; may be far outside the plot. */
  origin = 0;

  update(frame: TimeWindow & { readonly binCount: number }, view: TimeWindow, columns: number) {
    if (this.first.length < columns) {
      this.first = new Int32Array(columns);
      this.last = new Int32Array(columns);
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

export interface VerticalMapping {
  /** y = value * scale + offset, with y growing downwards (`scale` is negative). */
  readonly scale: number;
  readonly offset: number;
  readonly top: number;
  readonly bottom: number;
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
