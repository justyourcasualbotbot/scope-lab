import type { Locator, Page } from "@playwright/test";

/** User actions on the plot, found by role and name so that they work on any page showing it. */

const MOVE_PAUSE_MS = 8;

async function boxOf(
  locator: Locator,
): Promise<{ x: number; y: number; width: number; height: number }> {
  const box = await locator.boundingBox();
  if (box === null) {
    throw new Error("The element is not visible.");
  }
  return box;
}

export function plotRegion(page: Page): Locator {
  return page.locator("[data-scope-plot]");
}

export function cursorHandle(page: Page, id: "T1" | "T2"): Locator {
  return page.getByRole("slider", { name: `Cursor ${id}` });
}

export async function watchLive(page: Page, durationMs: number): Promise<void> {
  await page.waitForTimeout(durationMs);
}

/** Drags a cursor back and forth with real mouse input. */
export async function dragCursor(page: Page, durationMs: number): Promise<void> {
  const plot = await boxOf(plotRegion(page));
  const handle = await boxOf(cursorHandle(page, "T1"));
  const y = plot.y + plot.height / 2;
  const startX = handle.x + handle.width / 2;
  await page.mouse.move(startX, y);
  await page.mouse.down();
  await swing(page, durationMs, (swingValue) => ({
    x: startX + swingValue * plot.width * 0.2,
    y,
  }));
  await page.mouse.up();
}

/** Drags the trigger marker up and down inside its lane. */
export async function dragTrigger(page: Page, durationMs: number): Promise<void> {
  const handle = await boxOf(page.getByRole("slider", { name: "Trigger marker" }));
  const x = handle.x + handle.width / 2;
  const startY = handle.y + handle.height / 2;
  await page.mouse.move(x, startY);
  await page.mouse.down();
  await swing(page, durationMs, (value) => ({ x, y: startY + value * 20 - 10 }));
  await page.mouse.up();
}

/** Zooms in and out with the wheel, then drags the zoomed picture sideways. */
export async function zoomAndPan(page: Page, durationMs: number): Promise<void> {
  const plot = await boxOf(plotRegion(page));
  // Between the cursors and the right edge, where nothing can be grabbed.
  const x = plot.x + plot.width * 0.75;
  const y = plot.y + plot.height * 0.4;
  await page.mouse.move(x, y);
  const end = Date.now() + durationMs / 2;
  for (let step = 0; Date.now() < end; step++) {
    await page.mouse.wheel(0, step % 40 < 24 ? -60 : 60);
    await page.waitForTimeout(MOVE_PAUSE_MS);
  }
  await page.mouse.down();
  await swing(page, durationMs / 2, (value) => ({ x: x + value * plot.width * 0.2, y }));
  await page.mouse.up();
}

/** Moves a held mouse along `position`, whose argument swings between -1 and 1. */
export async function swing(
  page: Page,
  durationMs: number,
  position: (value: number) => { x: number; y: number },
): Promise<void> {
  const start = Date.now();
  while (Date.now() - start < durationMs) {
    const { x, y } = position(Math.sin((Date.now() - start) / 250));
    await page.mouse.move(x, y);
    await page.waitForTimeout(MOVE_PAUSE_MS);
  }
}
