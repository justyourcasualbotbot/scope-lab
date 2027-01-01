import type { VerticalMapping } from "./columns";

/** Where the bins of a frame lie, in device-pixel columns with fraction. */
export interface BinPlacement {
  /** Where bin 0 starts; may be far outside the plot. */
  readonly origin: number;
  readonly columnsPerBin: number;
}

/** Ranges beyond the path that are smaller than this many pixels are not worth drawing. */
const MIN_BAND = 1e-3;
/** An edge gets the full width of its bin when a neighbour is at least half as steep. */
const EDGE_STEEPNESS = 2;
/**
 * Gaps between bins are edges while bins are at most this many columns wide. When they are twice
 * as wide, the bins of a constant range are taken for single samples and joined by straight lines.
 */
const EDGE_BIN_WIDTH = 3;

/**
 * Turns minimum/maximum bins back into the line that caused them, and records which heights that
 * line passes in each step. A step is a fraction of a column, which makes edges smooth sideways.
 *
 * A slope that passes through a bin becomes a slanted line and not a bar, so its weight does not
 * grow with its steepness. What a bin shows beyond that line (noise, narrow peaks) is added as a
 * band. All decisions fade into each other: a signal that wobbles a little must not make the
 * picture jump between two styles.
 */
export class SignalPath {
  /** Extent per step in pixels, y growing downwards; `top > bottom` where there is no signal. */
  top = new Float64Array(0);
  bottom = new Float64Array(0);
  steps = 0;

  private stepsPerColumn = 1;
  /** Per bin, starting at `firstBin`: range, height at both ends, and what exceeds the line. */
  private high = new Float64Array(0);
  private low = new Float64Array(0);
  private startY = new Float64Array(0);
  private endY = new Float64Array(0);
  private above = new Float64Array(0);
  private below = new Float64Array(0);

  /**
   * `y` maps to heights on the canvas; the path is stored from `originY` downwards. `pen` is the
   * line width in pixels. Heights are limited to `y.top`..`y.bottom` first, so a
   * clipped signal is a flat line at the edge of its lane.
   */
  update(
    minMax: Int16Array | Float32Array,
    y: VerticalMapping,
    originY: number,
    place: BinPlacement,
    columns: number,
    stepsPerColumn: number,
    pen: number,
  ): void {
    this.stepsPerColumn = stepsPerColumn;
    this.steps = columns * stepsPerColumn;
    if (this.top.length < this.steps) {
      this.top = new Float64Array(this.steps);
      this.bottom = new Float64Array(this.steps);
    }
    this.top.fill(Infinity, 0, this.steps);
    this.bottom.fill(-Infinity, 0, this.steps);

    const { origin, columnsPerBin } = place;
    // Neighbours outside the view decide how a line leaves it.
    const margin = 2 + Math.ceil(pen / columnsPerBin);
    const firstBin = Math.max(0, Math.floor(-origin / columnsPerBin) - margin);
    const endBin = Math.min(
      minMax.length / 2,
      Math.ceil((columns - origin) / columnsPerBin) + margin,
    );
    const count = endBin - firstBin;
    if (count <= 0) {
      return;
    }
    this.readRanges(minMax, y, originY, firstBin, count);
    this.findLine(count, clamp(columnsPerBin / EDGE_BIN_WIDTH - 1, 0, 1));
    this.trace(count, origin + firstBin * columnsPerBin, columnsPerBin, pen);
  }

  private readRanges(
    minMax: Int16Array | Float32Array,
    y: VerticalMapping,
    originY: number,
    firstBin: number,
    count: number,
  ): void {
    if (this.high.length < count) {
      this.high = new Float64Array(count);
      this.low = new Float64Array(count);
      this.startY = new Float64Array(count);
      this.endY = new Float64Array(count);
      this.above = new Float64Array(count);
      this.below = new Float64Array(count);
    }
    const { high, low } = this;
    const { scale } = y;
    const offset = y.offset - originY;
    const top = y.top - originY;
    const bottom = y.bottom - originY;
    for (let i = 0; i < count; i++) {
      const bin = 2 * (firstBin + i);
      high[i] = clamp((minMax[bin + 1] as number) * scale + offset, top, bottom);
      low[i] = clamp((minMax[bin] as number) * scale + offset, top, bottom);
    }
  }

  /**
   * Finds the heights at which the line enters and leaves each bin. `straight` (0 to 1) says how
   * much of the gap between two single samples becomes a straight line.
   */
  private findLine(count: number, straight: number): void {
    const { high, low, startY, endY, above, below } = this;
    let gapBefore = 0;
    for (let i = 0; i < count; i++) {
      const top = high[i] as number;
      const bottom = low[i] as number;
      let gap = 0;
      if (i + 1 < count) {
        const nextTop = high[i + 1] as number;
        const nextBottom = low[i + 1] as number;
        const sharedTop = Math.max(top, nextTop);
        const sharedBottom = Math.min(bottom, nextBottom);
        if (sharedTop <= sharedBottom) {
          endY[i] = (sharedTop + sharedBottom) / 2;
          startY[i + 1] = endY[i] as number;
        } else {
          // Positive: the next bin lies further down.
          gap = nextTop > bottom ? nextTop - bottom : nextBottom - top;
          endY[i] = gap > 0 ? bottom : top;
          startY[i + 1] = gap > 0 ? nextTop : nextBottom;
          if (straight > 0 && top === bottom && nextTop === nextBottom) {
            const share = (gap / 2) * straight;
            endY[i] = (endY[i] as number) + share;
            startY[i + 1] = (startY[i + 1] as number) - share;
            gap -= 2 * share;
          }
        }
      } else {
        endY[i] = (top + bottom) / 2;
      }
      if (i === 0) {
        startY[0] = (top + bottom) / 2;
      }
      // A slope has the same small gap on both sides: the time between two samples. An edge has
      // one on a single side, and that one has to stay steep.
      if (gapBefore * gap > 0) {
        const share = (Math.sign(gap) * Math.min(Math.abs(gapBefore), Math.abs(gap))) / 2;
        startY[i] = (startY[i] as number) - share;
        endY[i] = (endY[i] as number) + share;
      }
      gapBefore = gap;

      const start = startY[i] as number;
      const end = endY[i] as number;
      const middle = clamp((start + end) / 2, top, bottom);
      above[i] = Math.max(0, Math.min(start, middle, end) - top);
      below[i] = Math.max(0, bottom - Math.max(start, middle, end));
    }
  }

  private trace(count: number, origin: number, width: number, pen: number): void {
    const { high, low, startY, endY, above, below } = this;
    // The pen adds its width to every band, so bands are drawn that much narrower.
    const fullInset = Math.min(pen, width) / 2;
    for (let i = 0; i < count; i++) {
      const x0 = origin + i * width;
      const x1 = x0 + width;
      const centre = x0 + width / 2;
      const start = startY[i] as number;
      const end = endY[i] as number;
      const top = high[i] as number;
      const bottom = low[i] as number;
      const middle = clamp((start + end) / 2, top, bottom);

      const rise = this.rise(i);
      let edgeWidth = 1;
      if (rise > 0) {
        const before = i > 0 ? this.rise(i - 1) : 0;
        const after = i + 1 < count ? this.rise(i + 1) : 0;
        edgeWidth = Math.min(1, (EDGE_STEEPNESS * Math.max(before, after)) / rise);
      }
      // Where in its bin an edge happened is unknown: the middle of a column is the sharpest place.
      const edge = centre + (middleOfColumn(centre) - centre) * (1 - edgeWidth);
      const half = (edgeWidth * width) / 2;
      this.line(x0, start, edge - half, start);
      this.line(edge - half, start, edge, middle);
      this.line(edge, middle, edge + half, end);
      this.line(edge + half, end, x1, end);
      if (i + 1 < count) {
        this.join(x1, end, startY[i + 1] as number, i);
      }

      for (const up of BOTH_SIDES) {
        const reach = up ? above : below;
        const own = reach[i] as number;
        if (own < MIN_BAND) {
          continue;
        }
        // Next to an equal band there is no edge, and nothing has to be narrower.
        const left = fullInset * (1 - Math.min(1, (i > 0 ? (reach[i - 1] as number) : 0) / own));
        const right =
          fullInset * (1 - Math.min(1, (i + 1 < count ? (reach[i + 1] as number) : 0) / own));
        // A narrow peak is sharpest in the middle of a column too, but must not leave the frame.
        const inner = i > 0 && i + 1 < count;
        const narrow = inner && width <= pen ? (left + right) / (2 * fullInset) : 0;
        const shift = (middleOfColumn(centre) - centre) * narrow;
        const from = x0 + left + shift;
        const to = x1 - right + shift;
        const limit = up ? top : bottom;
        const push = up ? -2 * own : 2 * own;
        const yFrom = towards(start, push, limit);
        const yMiddle = towards(middle, push, limit);
        const yTo = towards(end, push, limit);
        this.line(from, yFrom, (from + to) / 2, yMiddle);
        this.line((from + to) / 2, yMiddle, to, yTo);
      }
    }
  }

  /** How far the line rises or falls within a bin. */
  private rise(bin: number): number {
    return Math.abs((this.endY[bin] as number) - (this.startY[bin] as number));
  }

  /** Vertical connection between two bins that do not touch. */
  private join(x: number, fromY: number, toY: number, bin: number): void {
    const gap = Math.abs(toY - fromY);
    if (gap < MIN_BAND) {
      return;
    }
    // As sharp as an edge inside a bin, but the remainder of a slope must stay on its line.
    const slope = Math.max(this.rise(bin), this.rise(bin + 1));
    const edgeWidth = Math.min(1, (EDGE_STEEPNESS * slope) / gap);
    const edge = x + (middleOfColumn(x) - x) * (1 - edgeWidth);
    this.line(x, fromY, edge, fromY);
    this.line(edge, fromY, edge, toY);
    this.line(edge, toY, x, toY);
  }

  /** Extends the steps between two points (in columns and pixels) to the heights in between. */
  private line(xa: number, ya: number, xb: number, yb: number): void {
    const { top, bottom, stepsPerColumn, steps } = this;
    const forward = xa <= xb;
    const x0 = (forward ? xa : xb) * stepsPerColumn;
    const x1 = (forward ? xb : xa) * stepsPerColumn;
    const y0 = forward ? ya : yb;
    const y1 = forward ? yb : ya;
    if (x1 < 0 || x0 >= steps) {
      return;
    }
    const first = Math.max(0, Math.floor(x0));
    const last = Math.min(steps - 1, Math.floor(x1));
    const slope = x1 > x0 ? (y1 - y0) / (x1 - x0) : 0;
    for (let step = first; step <= last; step++) {
      const a = step <= x0 ? y0 : y0 + (step - x0) * slope;
      const b = step + 1 >= x1 ? y1 : y0 + (step + 1 - x0) * slope;
      const upper = Math.min(a, b);
      const lower = Math.max(a, b);
      if (upper < (top[step] as number)) top[step] = upper;
      if (lower > (bottom[step] as number)) bottom[step] = lower;
    }
  }
}

const BOTH_SIDES = [true, false] as const;

function middleOfColumn(x: number): number {
  return Math.floor(x) + 0.5;
}

function towards(y: number, push: number, limit: number): number {
  return push < 0 ? Math.max(limit, y + push) : Math.min(limit, y + push);
}

function clamp(value: number, low: number, high: number): number {
  return Math.min(Math.max(value, low), high);
}
