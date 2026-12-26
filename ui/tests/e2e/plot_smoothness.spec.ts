import { expect, type Page, test } from "@playwright/test";
import { type HarnessOptions, openHarness } from "./support/plot_page";

interface TraceColumn {
  /** Average height of the drawn pixels, weighted by their alpha. */
  readonly centre: number;
  readonly strongest: number;
  /** Has pixels that are covered in part. */
  readonly soft: boolean;
}

interface TracePicture {
  readonly columns: TraceColumn[];
  readonly alphas: number[];
}

/** Reads the trace layer of a still picture. Only columns with a signal are listed. */
async function readTraces(page: Page, options: HarnessOptions): Promise<TracePicture> {
  await openHarness(page, { noise: 0, ...options });
  await expect(page.locator("[data-scope-plot]")).toBeVisible();
  return page.evaluate(async () => {
    await document.fonts.ready;
    // Two display frames: the first one draws.
    for (let i = 0; i < 2; i++) await new Promise((resolve) => requestAnimationFrame(resolve));
    const canvas = document.querySelector("[data-plot-layer=traces]") as HTMLCanvasElement;
    const context = canvas.getContext("2d") as CanvasRenderingContext2D;
    const { data, width, height } = context.getImageData(0, 0, canvas.width, canvas.height);
    const columns = [];
    const alphas = new Set<number>();
    for (let x = 0; x < width; x++) {
      let total = 0;
      let weighted = 0;
      let strongest = 0;
      let soft = false;
      for (let y = 0; y < height; y++) {
        const alpha = data[4 * (y * width + x) + 3] ?? 0;
        alphas.add(alpha);
        total += alpha;
        weighted += alpha * y;
        strongest = Math.max(strongest, alpha);
        soft ||= alpha > 0 && alpha < 255;
      }
      if (total > 0) columns.push({ centre: weighted / total, strongest, soft });
    }
    return { columns, alphas: [...alphas] };
  });
}

/** Share of the values that pass. */
function share<T>(values: readonly T[], passes: (value: T) => boolean): number {
  return values.filter(passes).length / values.length;
}

for (const deviceScaleFactor of [1, 2]) {
  test.describe(`${deviceScaleFactor}x pixel density`, () => {
    test.use({ deviceScaleFactor, viewport: { width: 700, height: 300 } });

    test("a sine has soft edges and moves by fractions of a pixel", async ({ page }) => {
      /** The columns of a sine that was moved up, without the ends of the line. */
      const sine = async (offset: number): Promise<TraceColumn[]> =>
        (await readTraces(page, { analog: 1, digital: 0, offset })).columns.slice(5, -5);
      const before = await sine(0);
      expect(before.length).toBeGreaterThan(600 * deviceScaleFactor);
      expect(share(before, (column) => column.soft)).toBeGreaterThan(0.95);
      expect(share(before, (column) => column.strongest > 180)).toBeGreaterThan(0.95);

      const shiftsTo = (after: readonly TraceColumn[]): number[] =>
        after.map((column, x) => (before[x]?.centre ?? Number.NaN) - column.centre);
      const tenth = shiftsTo(await sine(0.1));
      const pixelsPerVolt = tenth.reduce((a, b) => a + b, 0) / tenth.length / 0.1;

      const shifts = shiftsTo(await sine(0.25 / pixelsPerVolt));
      expect(shifts).toHaveLength(before.length);
      // Rounding to whole pixels gives 0 in some columns and 1 in others.
      expect(share(shifts, (shift) => shift > 0.1 && shift < 0.4)).toBeGreaterThan(0.95);
    });

    test("digital rows stay on whole pixels", async ({ page }) => {
      const { alphas } = await readTraces(page, { analog: 0, digital: 4 });
      // Empty, lines, and the fill of toggling areas.
      expect(alphas.length).toBeLessThanOrEqual(3);
      expect(alphas).toContain(255);
    });
  });
}
