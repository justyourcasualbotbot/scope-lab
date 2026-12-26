import type { SignalPath } from "./signal_path";

/** The part of an image that a trace may use, in whole pixels. */
export interface CoverageTarget {
  /** One `0xAABBGGRR` value per pixel. Must be empty (0) where the trace is drawn. */
  readonly pixels: Uint32Array;
  /** Pixels per row of the image. */
  readonly stride: number;
  readonly columns: number;
  readonly rows: number;
}

/**
 * Draws a signal path with a round pen: how much of every pixel the pen covers becomes its alpha.
 * The pen gives lines the same weight in every direction.
 */
export class PenCoverage {
  private top = new Float64Array(0);
  private bottom = new Float64Array(0);
  /** Change of the covered area from row to row, for one column. */
  private change = new Float64Array(0);

  /** `colour` is `0x00BBGGRR`. Path heights are the centre of the line, from the target's top. */
  draw(
    path: SignalPath,
    stepsPerColumn: number,
    pen: number,
    colour: number,
    target: CoverageTarget,
  ): void {
    this.movePen(path, stepsPerColumn, pen);
    this.fill(stepsPerColumn, colour, target);
  }

  private movePen(path: SignalPath, stepsPerColumn: number, pen: number): void {
    const { steps, top: pathTop, bottom: pathBottom } = path;
    if (this.top.length < steps) {
      this.top = new Float64Array(steps);
      this.bottom = new Float64Array(steps);
    }
    const { top, bottom } = this;
    const radius = pen / 2;
    // The step under the centre counts as well, so the pen is `2 * reach + 1` steps wide.
    const reach = Math.max(0, Math.round((pen * stepsPerColumn - 1) / 2));
    // One pass per pen position: the browser runs these simple loops fastest.
    for (let step = 0; step < steps; step++) {
      top[step] = (pathTop[step] as number) - radius;
      bottom[step] = (pathBottom[step] as number) + radius;
    }
    for (let i = 1; i <= reach; i++) {
      const height = Math.sqrt(Math.max(0, radius ** 2 - (i / stepsPerColumn) ** 2));
      for (let step = i; step < steps; step++) {
        const upper = (pathTop[step - i] as number) - height;
        const lower = (pathBottom[step - i] as number) + height;
        if (upper < (top[step] as number)) top[step] = upper;
        if (lower > (bottom[step] as number)) bottom[step] = lower;
      }
      for (let step = i; step < steps; step++) {
        const upper = (pathTop[step] as number) - height;
        const lower = (pathBottom[step] as number) + height;
        if (upper < (top[step - i] as number)) top[step - i] = upper;
        if (lower > (bottom[step - i] as number)) bottom[step - i] = lower;
      }
    }
  }

  private fill(stepsPerColumn: number, colour: number, target: CoverageTarget): void {
    const { pixels, stride, columns, rows } = target;
    if (this.change.length < rows + 2) {
      this.change = new Float64Array(rows + 2);
    }
    const { top, bottom, change } = this;
    const alphaPerStep = 255 / stepsPerColumn;
    const opaque = (colour | 0xff000000) >>> 0;
    for (let column = 0; column < columns; column++) {
      let firstRow = rows;
      let endRow = 0;
      const begin = column * stepsPerColumn;
      for (let step = begin; step < begin + stepsPerColumn; step++) {
        const from = Math.max(0, top[step] as number);
        const to = Math.min(rows, bottom[step] as number);
        if (from >= to) {
          continue;
        }
        const fromRow = Math.floor(from);
        const toRow = Math.floor(to);
        const fromPart = from - fromRow;
        const toPart = to - toRow;
        // Covered from `from` downwards, minus covered from `to` downwards.
        change[fromRow] = (change[fromRow] as number) + 1 - fromPart;
        change[fromRow + 1] = (change[fromRow + 1] as number) + fromPart;
        change[toRow] = (change[toRow] as number) - 1 + toPart;
        change[toRow + 1] = (change[toRow + 1] as number) - toPart;
        if (fromRow < firstRow) firstRow = fromRow;
        if (toRow >= endRow) endRow = toRow + 1;
      }
      let covered = 0;
      let index = firstRow * stride + column;
      for (let row = firstRow; row < endRow; row++) {
        covered += change[row] as number;
        change[row] = 0;
        const alpha = Math.round(covered * alphaPerStep);
        if (alpha >= 255) {
          pixels[index] = opaque;
        } else if (alpha > 0) {
          pixels[index] = ((alpha << 24) | colour) >>> 0;
        }
        index += stride;
      }
      if (firstRow < endRow) {
        change[endRow] = 0;
      }
    }
  }
}
