import { appPage } from "./support/app_plot_page";
import { expect, test } from "./support/app_test";
import { recordFrames } from "./support/frame_times";
import { check, DURATION_MS, LIVE_LIMITS, SEAM_LIMITS } from "./support/limits";
import { watchLive } from "./support/scenarios";

/** Smoothness of the product itself: a real daemon, its stream, and the whole page. */
for (const deviceScaleFactor of [1, 2]) {
  test.describe(`${deviceScaleFactor}x pixel density`, () => {
    test.use({ deviceScaleFactor, viewport: { width: 1400, height: 800 } });

    test("live view", async ({ page, daemon }) => {
      await appPage(daemon).openLive(page);
      const report = await recordFrames(page, () => watchLive(page, DURATION_MS));
      check("live view", deviceScaleFactor, report, LIVE_LIMITS);
      expect(report.redraws.traces).toBeLessThanOrEqual(report.framesReceived + 1);
      // The time axis stands still, so only the traces are redrawn.
      expect(report.redraws.grid).toBe(0);
    });

    test("dragging the seam during live view", async ({ page, daemon }) => {
      const plot = appPage(daemon);
      await plot.openLive(page);
      const report = await recordFrames(page, () => plot.resizeContinuously(page, DURATION_MS));
      check("seam drag, live", deviceScaleFactor, report, SEAM_LIMITS);
      expect(report.redraws.grid).toBeGreaterThan(10);
      // A new frame and a new size in the same display frame are drawn together.
      expect(report.redraws.traces).toBeLessThanOrEqual(report.displayFrames + 2);
    });
  });
}
