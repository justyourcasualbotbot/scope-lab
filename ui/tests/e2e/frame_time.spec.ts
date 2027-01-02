import { appPage } from "./support/app_plot_page";
import { expect, test } from "./support/app_test";
import { describeReport, findMissingPictures, recordFrames } from "./support/frame_times";
import { check, DURATION_MS, LIVE_LIMITS, SEAM_LIMITS } from "./support/limits";
import { cursorHandle, dragCursor, dragTrigger, watchLive, zoomAndPan } from "./support/scenarios";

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

    test("cursor drag during live view", async ({ page, daemon }) => {
      await appPage(daemon).openLive(page);
      await page.getByRole("button", { name: "T1 T2" }).click();
      const report = await recordFrames(page, () => dragCursor(page, DURATION_MS));
      check("cursor drag, live", deviceScaleFactor, report);
      expect(report.redraws.overlay).toBeGreaterThan(10);
      expect(report.redraws.grid).toBe(0);
    });

    test("trigger drag during live view", async ({ page, daemon }) => {
      await appPage(daemon).openLive(page);
      await page.getByRole("button", { name: "Switch to Manual" }).click();
      const marker = page.getByRole("slider", { name: "Trigger marker" });
      await expect(marker).toHaveAttribute("aria-disabled", "false");
      const report = await recordFrames(page, () => dragTrigger(page, DURATION_MS));
      check("trigger drag, live", deviceScaleFactor, report);
      expect(report.redraws.overlay).toBeGreaterThan(10);
      expect(report.redraws.grid).toBe(0);
      expect(report.redraws.traces).toBeLessThanOrEqual(report.framesReceived + 1);
      await expect(page.getByRole("textbox", { name: "Trigger level in volts" })).not.toHaveValue(
        "0",
      );
      // The lock would outlive this page: give it back for the tests after this one.
      await page.getByRole("region", { name: "Unsaved changes" }).getByText("Discard").click();
      await page.getByRole("group", { name: "Control" }).getByText("Observe").click();
    });

    test("wheel zoom and pan on a capture", async ({ page, daemon }) => {
      await appPage(daemon).openCapture(page);
      const report = await recordFrames(page, () => zoomAndPan(page, DURATION_MS));
      check("zoom and pan", deviceScaleFactor, report);
      expect(report.redraws.traces).toBeGreaterThan(10);
      expect(report.redraws.traces).toBeLessThanOrEqual(report.displayFrames + 2);
    });

    test("dragging the seam during live view", async ({ page, daemon }) => {
      const plot = appPage(daemon);
      await plot.openLive(page);
      const record = () => recordFrames(page, () => plot.resizeContinuously(page, DURATION_MS));
      let report = await record();
      console.log(describeReport(`seam drag, first recording @${deviceScaleFactor}x`, report));
      // A healthy page now and then misses pictures in one recording, a broken one in all. Slow
      // drawing is not that, and is not tried again.
      const missed = findMissingPictures(report, SEAM_LIMITS).length > 0;
      if (missed && report.drawP95 <= SEAM_LIMITS.drawP95) report = await record();
      check("seam drag, live", deviceScaleFactor, report, SEAM_LIMITS);
      expect(report.redraws.grid).toBeGreaterThan(10);
      // A new frame and a new size in the same display frame are drawn together.
      expect(report.redraws.traces).toBeLessThanOrEqual(report.displayFrames + 2);
    });
  });
}

test("dragging a cursor in a still picture redraws nothing else", async ({ page, daemon }) => {
  await appPage(daemon).openCapture(page);
  await page.getByRole("button", { name: "T1 T2" }).click();
  const before = await cursorHandle(page, "T1").getAttribute("aria-valuenow");
  const report = await recordFrames(page, () => dragCursor(page, 500));
  expect(report.redraws.overlay).toBeGreaterThan(5);
  expect(report.redraws.traces).toBe(0);
  expect(report.redraws.grid).toBe(0);
  expect(await cursorHandle(page, "T1").getAttribute("aria-valuenow")).not.toBe(before);
});
