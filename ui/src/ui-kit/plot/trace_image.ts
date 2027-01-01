import type { ColumnMap, VerticalMapping } from "./columns";
import { PenCoverage } from "./pen_coverage";
import { SignalPath } from "./signal_path";

/** Width of analog lines in CSS pixels. */
const PEN = 1.5;
/** Images grow in steps of this many pixels, so that resizing does not allocate every time. */
const CAPACITY_STEP = 256;

/** Line width in device pixels. */
export function analogPen(scale: number): number {
  return PEN * scale;
}

/**
 * Number of horizontal steps per column. Thin lines need finer steps for an even weight. Odd, so
 * that a vertical line in the middle of a column looks the same on both sides.
 */
export function stepsPerColumn(pen: number): number {
  return pen < 2.25 ? 7 : 3;
}

/**
 * Draws analog traces with smooth edges. Writing the pixels ourselves is faster than one
 * `fillRect` per column, and `fillRect` cannot soften the sides of a steep line.
 */
export class TraceImage {
  private readonly path = new SignalPath();
  private readonly coverage = new PenCoverage();
  private image: ImageData | null = null;
  /** Reused, so that drawing allocates nothing. */
  private readonly target = { pixels: new Uint32Array(0), stride: 0, columns: 0, rows: 0 };

  /**
   * `y` maps values to the top edge of a line of width `pen` on the canvas. Pixels outside
   * `clipTop`..`clipBottom` and outside the columns are not touched.
   */
  draw(
    ctx: CanvasRenderingContext2D,
    map: ColumnMap,
    minMax: Int16Array | Float32Array,
    y: VerticalMapping,
    pen: number,
    colour: number,
    left: number,
    columns: number,
    clipTop: number,
    clipBottom: number,
  ): void {
    const rows = Math.ceil(y.bottom + pen) - y.top;
    const from = Math.max(0, clipTop - y.top);
    const to = Math.min(rows, clipBottom - y.top);
    if (to <= from) {
      return;
    }
    const image = this.reserve(columns, rows);
    const steps = stepsPerColumn(pen);
    // `y` gives the line's top edge, the path is its centre.
    this.path.update(minMax, y, y.top - pen / 2, map, columns, steps, pen);
    this.target.pixels.fill(0, 0, rows * image.width);
    this.target.columns = columns;
    this.target.rows = rows;
    this.coverage.draw(this.path, steps, pen, colour, this.target);
    // Unlike other drawing calls this one ignores the clipping area, and it replaces what is there:
    // only the columns of this frame are written.
    ctx.putImageData(image, left, y.top, map.begin, from, map.end - map.begin, to - from);
  }

  private reserve(width: number, height: number): ImageData {
    const { image } = this;
    if (image !== null && image.width >= width && image.height >= height) {
      return image;
    }
    const grown = new ImageData(
      roundUp(Math.max(width, image?.width ?? 0)),
      roundUp(Math.max(height, image?.height ?? 0)),
    );
    this.image = grown;
    this.target.pixels = new Uint32Array(grown.data.buffer);
    this.target.stride = grown.width;
    return grown;
  }
}

function roundUp(pixels: number): number {
  return Math.ceil(pixels / CAPACITY_STEP) * CAPACITY_STEP;
}

/** Converts CSS colours to `0x00BBGGRR`, as `ImageData` stores them, and remembers the results. */
export class PixelColours {
  private readonly known = new Map<string, number>();

  get(ctx: CanvasRenderingContext2D, css: string): number {
    let value = this.known.get(css);
    if (value === undefined) {
      const before = ctx.fillStyle;
      ctx.fillStyle = css;
      // The browser returns every opaque sRGB colour as #rrggbb.
      const rgb = Number.parseInt(String(ctx.fillStyle).slice(1), 16);
      ctx.fillStyle = before;
      value = ((rgb & 0xff) << 16) | (rgb & 0xff00) | (rgb >> 16);
      this.known.set(css, value);
    }
    return value;
  }
}
