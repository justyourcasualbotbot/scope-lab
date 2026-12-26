import { expect, test } from "@playwright/test";
import { describeReport, type FrameLimits, type FrameReport, findSlowness } from "./frame_times";

export const DURATION_MS = 1500;

/**
 * Draw work is strict everywhere. Shared CI machines cannot hold a steady display rate, so there
 * only a clearly broken interval fails.
 */
export const LIMITS: FrameLimits = {
  drawP95: 16.6,
  intervalP95: process.env["CI"] ? 70 : 25,
};

/**
 * For a live view fed with 60 pictures per second. Frames that arrive in clumps gave 20 to 30,
 * which also has to fail on a slow CI machine.
 */
export const LIVE_LIMITS: FrameLimits = {
  ...LIMITS,
  minDrawnPerSecond: process.env["CI"] ? 40 : 50,
};

/**
 * The start of the drag falls into this short recording, so a few pictures are missing (50 to 58
 * per second drawn). Pictures delayed by resizing gave 31 at 2x.
 */
export const SEAM_LIMITS: FrameLimits = {
  ...LIVE_LIMITS,
  minDrawnPerSecond: process.env["CI"] ? 40 : 45,
};

export function check(
  scenario: string,
  density: number,
  report: FrameReport,
  limits: FrameLimits = LIMITS,
): void {
  expect(report.density).toBeCloseTo(density, 2);
  const line = describeReport(`${scenario} @${density}x`, report);
  test.info().annotations.push({ type: "frame times", description: line });
  console.log(`[${test.info().project.name}] ${line}`);
  expect(findSlowness(report, limits), line).toEqual([]);
}
