import { expect, test } from "@playwright/test";
import { findSlowness, recordFrames } from "./support/frame_times";
import { LIMITS } from "./support/limits";
import { harnessPage, openHarness } from "./support/plot_page";
import { watchLive } from "./support/scenarios";

/** What needs a test page around the real plot: frames faster than any daemon, a slow plot. */
const plot = harnessPage();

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
