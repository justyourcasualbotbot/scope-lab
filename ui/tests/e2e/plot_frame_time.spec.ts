import { expect, test } from "@playwright/test";
import { findSlowness, recordFrames } from "./support/frame_times";
import { check, DURATION_MS, LIMITS } from "./support/limits";
import { harnessPage, openHarness } from "./support/plot_page";
import { cursorHandle, dragCursor, watchLive, zoomAndPan } from "./support/scenarios";

/** What the product has no controls for yet, on a test page around the real plot. */
const plot = harnessPage();

for (const deviceScaleFactor of [1, 2]) {
  test.describe(`${deviceScaleFactor}x pixel density`, () => {
    test.use({ deviceScaleFactor, viewport: { width: 1400, height: 800 } });

    test("cursor drag during live view", async ({ page }) => {
      await plot.openLive(page);
      const report = await recordFrames(page, () => dragCursor(page, DURATION_MS));
      check("cursor drag, live", deviceScaleFactor, report);
      expect(report.redraws.overlay).toBeGreaterThan(10);
      expect(report.redraws.grid).toBe(0);
    });

    test("wheel zoom and pan on a capture", async ({ page }) => {
      await plot.openCapture(page);
      const report = await recordFrames(page, () => zoomAndPan(page, DURATION_MS));
      check("zoom and pan", deviceScaleFactor, report);
      expect(report.redraws.traces).toBeGreaterThan(10);
      expect(report.redraws.traces).toBeLessThanOrEqual(report.displayFrames + 2);
    });
  });
}

test("dragging a cursor in a still picture redraws nothing else", async ({ page }) => {
  await plot.openCapture(page);
  const before = await cursorHandle(page, "T1").getAttribute("aria-valuenow");
  const report = await recordFrames(page, () => dragCursor(page, 500));
  expect(report.redraws.overlay).toBeGreaterThan(5);
  expect(report.redraws.traces).toBe(0);
  expect(report.redraws.grid).toBe(0);
  expect(await cursorHandle(page, "T1").getAttribute("aria-valuenow")).not.toBe(before);
});

test("a still picture causes no work at all", async ({ page }) => {
  await plot.openCapture(page);
  const report = await recordFrames(page, () => page.waitForTimeout(300));
  expect(report.redraws).toEqual({ grid: 0, traces: 0, overlay: 0 });
});

test("frames that arrive faster than the display are dropped", async ({ page }) => {
  await openHarness(page, { live: 240 });
  const report = await recordFrames(page, () => watchLive(page, 1000));
  expect(report.framesDropped).toBeGreaterThan(0);
  expect(report.framesDrawn).toBeLessThanOrEqual(report.displayFrames + 2);
  // At most one frame waits at either end of the recording.
  expect(
    Math.abs(report.framesReceived - report.framesDrawn - report.framesDropped),
  ).toBeLessThanOrEqual(1);
});

test("the checks notice a slow plot", async ({ page }) => {
  await harnessPage({ delayMs: 40 }).openLive(page);
  const report = await recordFrames(page, () => watchLive(page, 1500));
  const problems = findSlowness(report, { ...LIMITS, intervalP95: 25 }).join("\n");
  expect(problems).toContain("draw work p95");
  expect(problems).toContain("frame interval p95");
  // Clumped pictures on a steady display, and all pictures on a slow one.
  const second = { ...report, durationMs: 1000 };
  const share = (displayFrames: number, framesDrawn: number): string =>
    findSlowness(
      { ...second, displayFrames, framesDrawn },
      { drawP95: 1000, intervalP95: 1000, minDrawnShare: 0.75 },
    ).join();
  expect(share(60, 31)).toContain("possible pictures");
  expect(share(40, 28)).toContain("possible pictures");
  expect(share(35, 33)).toBe("");
});
