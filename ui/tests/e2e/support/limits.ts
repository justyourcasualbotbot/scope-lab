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

/** Clumped pictures gave a share of about 0.5 at 60 Hz, and 0.7 on a display with 40 Hz. */
const CI_RATE = { minDrawnShare: 0.75, minDrawnPerSecond: 20 };

/**
 * For a live view fed with 60 pictures per second. Pictures that arrive in clumps gave 20 to 30.
 * On a shared CI machine the display itself can be slower, so there the share of it counts.
 */
export const LIVE_LIMITS: FrameLimits = {
  ...LIMITS,
  ...(process.env["CI"] ? CI_RATE : { minDrawnPerSecond: 50 }),
};

/**
 * The start of the drag falls into this short recording, so a few pictures are missing. Healthy
 * pages drew 41 to 56 per second in nine of ten recordings in Firefox, and 34 in the worst.
 * Pictures delayed by resizing gave 31 at 2x. Firefox needs several cores to
 * lay out the page that often: with two or four of them a healthy page draws 56 to 90 %, so CI
 * only notices a clearly broken one.
 */
export const SEAM_LIMITS: FrameLimits = {
  ...LIMITS,
  ...(process.env["CI"] ? { ...CI_RATE, minDrawnShare: 0.5 } : { minDrawnPerSecond: 40 }),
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
