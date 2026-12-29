import type { Browser, CDPSession, Locator, Page } from "@playwright/test";
import { appPage, topButton } from "./support/app_plot_page";
import { expect, test } from "./support/app_test";
import type { Daemon } from "./support/daemon";
import { cursorHandle, plotRegion } from "./support/scenarios";

/** Who gets a press on the plot, and what the plot then draws. */

test.use({ viewport: { width: 1280, height: 640 } });

const viewBar = (page: Page): Locator => page.getByRole("region", { name: "View" });
const scroller = (page: Page): Locator => page.locator("[data-scope-plot] [role=group]");
const slider = (page: Page, name: string): Locator => page.getByRole("slider", { name });
const division = (page: Page): Locator => page.getByTitle("Time between two grid lines");
const scrollTop = (page: Page): Promise<number> => scroller(page).evaluate((e) => e.scrollTop);

const attribute = async (handle: Locator, name: string): Promise<number> =>
  Number(await handle.getAttribute(name));
const value = (handle: Locator): Promise<number> => attribute(handle, "aria-valuenow");

async function boxOf(locator: Locator) {
  const box = await locator.boundingBox();
  if (box === null) throw new Error("not visible");
  return box;
}

async function openWithCursors(page: Page, daemon: Daemon, pairs = ["T1 T2", "V1 V2"]) {
  await appPage(daemon).openCapture(page);
  for (const pair of pairs) {
    await viewBar(page).getByRole("button", { name: pair }).click();
  }
  await expect(slider(page, `Cursor ${pairs.at(-1)?.split(" ")[0]}`)).toBeVisible();
}

/** Height of the line of a voltage cursor, from the top of the plot. */
async function lineY(page: Page, volts: number): Promise<number> {
  // Lane A is the first one: 4 analog and 16 digital rows, ±2 V, below its tag band.
  return page.evaluate((level) => {
    const host = document.querySelector("[data-scope-plot]") as HTMLElement;
    const compact = host.clientWidth < 480;
    const flags = 26;
    const rows = host.clientHeight - 24 - 18 - flags;
    const digital = 16 * (compact ? 18 : 20);
    const lane = Math.max(compact ? 48 : 60, Math.floor((rows - digital - 8) / 4));
    return flags + 18 + ((2 - level) / 4) * (lane - 21);
  }, volts);
}

test("a line that is scrolled out of sight does not take the press of a flag", async ({
  page,
  daemon,
}) => {
  await openWithCursors(page, daemon);
  const v1 = slider(page, "Cursor V1");
  const t1 = cursorHandle(page, "T1");
  const before = await value(v1);
  const moved = await value(t1);
  const plot = await boxOf(plotRegion(page));
  // Puts the line of V1 behind the band of the T flags, where it is not drawn.
  await scroller(page).evaluate(
    (e, top) => {
      e.scrollTop = top;
    },
    (await lineY(page, before)) - 13,
  );
  await expect(v1).toBeHidden();
  const x = (await boxOf(t1)).x + (await boxOf(t1)).width / 2 + 5;
  await page.mouse.move(x, plot.y + 13);
  await page.mouse.down();
  await page.mouse.move(x + 100, plot.y + 40, { steps: 5 });
  await page.mouse.up();
  await expect.poll(() => value(t1)).toBeGreaterThan(moved);
  await scroller(page).evaluate((e) => {
    e.scrollTop = 0;
  });
  await expect.poll(() => value(v1)).toBe(before);
});

/** Until the page has drawn what an input or a new size caused. */
const frames = (page: Page): Promise<void> =>
  page.evaluate(async () => {
    for (let count = 0; count < 3; count += 1) {
      await new Promise((resolve) => requestAnimationFrame(resolve));
    }
  });

test("a click in another lane leaves the voltage cursor where it is", async ({ page, daemon }) => {
  await page.setViewportSize({ width: 1400, height: 800 });
  await openWithCursors(page, daemon, ["V1 V2"]);
  const v1 = slider(page, "Cursor V1");
  const handle = await boxOf(v1);
  await page.mouse.click(handle.x + handle.width / 2, handle.y + handle.height / 2);
  await expect(v1).toBeFocused();
  const before = await value(v1);
  const plot = await boxOf(plotRegion(page));
  await page.mouse.click(plot.x + 500, plot.y + plot.height * 0.6);
  await frames(page);
  expect(await value(v1)).toBe(before);
});

test("V1 and V2 at the same level can each be taken by its flag", async ({ page, daemon }) => {
  await openWithCursors(page, daemon, ["V1 V2"]);
  const [v1, v2] = [slider(page, "Cursor V1"), slider(page, "Cursor V2")];
  for (const handle of [v1, v2]) {
    await handle.focus();
    await page.keyboard.press("End");
  }
  await expect.poll(() => value(v1)).toBe(2);
  await expect.poll(() => value(v2)).toBe(2);
  const flag = await boxOf(v1);
  // The left part of the flag of V1; V2 has moved beside it.
  await page.mouse.move(flag.x + 6, flag.y + flag.height / 2);
  await page.mouse.down();
  await page.mouse.move(flag.x + 6, flag.y + flag.height / 2 + 20, { steps: 4 });
  await page.mouse.up();
  await expect.poll(() => value(v1)).toBeLessThan(2);
  expect(await value(v2)).toBe(2);
});

test("zooming in and out within one picture does not fix the time axis", async ({
  page,
  daemon,
}) => {
  await openWithCursors(page, daemon, ["T1 T2"]);
  const t1 = cursorHandle(page, "T1");
  await scroller(page).evaluate((element) => {
    const box = element.getBoundingClientRect();
    for (const deltaY of [-60, 400]) {
      const at = { clientX: box.x + 300, clientY: box.y + 100 };
      element.dispatchEvent(
        new WheelEvent("wheel", { deltaY, ...at, cancelable: true, bubbles: true }),
      );
    }
  });
  const captured = await attribute(t1, "aria-valuemax");
  const { config } = (await daemon.api("GET", "/api/v1/config")) as {
    config: { num_samples: number };
  };
  const samples = config.num_samples;
  try {
    // A shorter live picture, so that a fixed window would show.
    await daemon.api("PUT", "/api/v1/config", { config: { ...config, num_samples: 1024 } });
    await topButton(page, "Run").click();
    await expect.poll(() => attribute(t1, "aria-valuemax")).toBeLessThan(captured / 2);
  } finally {
    await daemon.api("PUT", "/api/v1/config", { config: { ...config, num_samples: samples } });
  }
});

test("resizing does not move the rows of a scrolled plot", async ({ page, daemon }) => {
  await appPage(daemon).openCapture(page);
  await scroller(page).evaluate((e) => {
    e.scrollTop = 55;
  });
  for (const height of [600, 560, 620, 640]) {
    const old = await scroller(page).evaluate((e) => e.clientHeight);
    await page.setViewportSize({ width: 1280, height });
    await expect.poll(() => scroller(page).evaluate((e) => e.clientHeight)).not.toBe(old);
    await frames(page);
    expect(await scrollTop(page), `height ${height}`).toBe(55);
  }
});

/** The pixels of the traces layer that have ink, in a band of the plot (CSS pixels). */
const inkColumns = (page: Page, top: number, bottom: number): Promise<{ with: number[] }> =>
  page.evaluate(
    ([from, to]) => {
      const canvas = document.querySelector('[data-plot-layer="traces"]') as HTMLCanvasElement;
      const scale = canvas.width / canvas.getBoundingClientRect().width;
      const host = document.querySelector("[data-scope-plot]") as HTMLElement;
      // The digital label column and the marker margin, as in `lane_layout.ts`.
      const left = Math.round(32 * scale);
      const width = Math.round((host.clientWidth - 20) * scale) - left;
      const context = canvas.getContext("2d") as CanvasRenderingContext2D;
      const y = Math.round((from ?? 0) * scale);
      const height = Math.round((to ?? 0) * scale) - y;
      const { data } = context.getImageData(left, y, width, height);
      const columns: number[] = [];
      for (let x = 0; x < width; x++) {
        for (let row = 0; row < height; row++) {
          if (data[4 * (row * width + x) + 3] !== 0) {
            columns.push(x);
            break;
          }
        }
      }
      return { with: columns };
    },
    [top, bottom],
  );

test("the loaded detail is what gets drawn", async ({ page, daemon }) => {
  await page.setViewportSize({ width: 1400, height: 800 });
  await appPage(daemon).openCapture(page);
  // The answer for the window is changed to a flat line near the top of lane A.
  await page.route("**/envelope?*t_start_ns*", async (route) => {
    const response = await route.fetch();
    const body = (await response.json()) as {
      analog: { channel: string; min_v: number[]; max_v: number[] }[];
    };
    for (const series of body.analog) {
      if (series.channel === "A") {
        series.min_v = series.min_v.map(() => 1.9);
        series.max_v = series.max_v.map(() => 1.9);
      }
    }
    await route.fulfill({ response, json: body });
  });
  const level = await lineY(page, 1.9);
  // The mock's sine stays below 1.5 V.
  expect((await inkColumns(page, level - 2, level + 2)).with).toHaveLength(0);
  await viewBar(page).getByRole("button", { name: "Zoom in" }).click();
  await viewBar(page).getByRole("button", { name: "Zoom in" }).click();
  await expect
    .poll(async () => (await inkColumns(page, level - 2, level + 2)).with.length)
    .toBeGreaterThan(500);
});

test("the Agent view draws the bars, with a gap after each", async ({ page, daemon }) => {
  await page.setViewportSize({ width: 1400, height: 800 });
  await appPage(daemon).openCapture(page);
  const [top, bottom] = [await lineY(page, 2), await lineY(page, -2)];
  const columns = async (): Promise<{ inked: number; gaps: number }> => {
    const { with: inked } = await inkColumns(page, top, bottom + 2);
    const gaps = inked.filter((x, index) => x > (inked[index - 1] ?? x) + 1).length;
    return { inked: inked.length, gaps };
  };
  // Lane A has a line from edge to edge.
  expect((await columns()).gaps).toBe(0);
  await viewBar(page).getByRole("button", { name: "Agent view" }).click();
  // 50 bars.
  await expect.poll(async () => (await columns()).gaps).toBe(49);
});

/** A phone with a finger. Only Chromium can send swipes and pinches. */
async function touchPhone(browser: Browser, daemon: Daemon) {
  const context = await browser.newContext({
    viewport: { width: 390, height: 800 },
    hasTouch: true,
    isMobile: true,
  });
  const page = await context.newPage();
  await openWithCursors(page, daemon);
  return { context, page, cdp: await context.newCDPSession(page) };
}

type Point = { readonly x: number; readonly y: number };

async function touch(cdp: CDPSession, type: string, points: readonly Point[]): Promise<void> {
  await cdp.send("Input.dispatchTouchEvent", {
    type: type as "touchStart",
    touchPoints: points.map((point, id) => ({ ...point, id })),
  });
}

async function swipe(cdp: CDPSession, from: Point, dx: number, dy: number): Promise<void> {
  await touch(cdp, "touchStart", [from]);
  for (let step = 1; step <= 10; step++) {
    await touch(cdp, "touchMove", [{ x: from.x + (dx * step) / 10, y: from.y + (dy * step) / 10 }]);
  }
  await touch(cdp, "touchEnd", []);
}

/** Two fingers moving apart, the first one put down at `first`. */
async function pinch(cdp: CDPSession, first: Point): Promise<void> {
  const second = { x: first.x + 40, y: first.y };
  await touch(cdp, "touchStart", [first]);
  await touch(cdp, "touchStart", [first, second]);
  for (let step = 1; step <= 8; step++) {
    await touch(cdp, "touchMove", [
      { x: first.x - step * 8, y: first.y },
      { x: second.x + step * 8, y: second.y },
    ]);
  }
  await touch(cdp, "touchEnd", []);
}

test("a finger beside the flags scrolls, pans and zooms; on a flag it drags", async ({
  browser,
  browserName,
  daemon,
}) => {
  test.skip(browserName !== "chromium", "only Chromium sends touch gestures");
  const { context, page, cdp } = await touchPhone(browser, daemon);
  try {
    const plot = await boxOf(plotRegion(page));
    const [v1, t1] = [slider(page, "Cursor V1"), cursorHandle(page, "T1")];
    const [volts, time] = [await value(v1), await value(t1)];
    const onLineOfV1 = { x: plot.x + 200, y: plot.y + (await lineY(page, volts)) };

    await swipe(cdp, onLineOfV1, 0, -60);
    await expect.poll(() => scrollTop(page)).toBeGreaterThan(20);
    // Its lane has scrolled away; back at the top the cursor is where it was.
    await scroller(page).evaluate((e) => {
      e.scrollTop = 0;
    });
    await expect(v1).toBeVisible();
    expect(await value(v1)).toBe(volts);
    const before = await division(page).textContent();
    await pinch(cdp, onLineOfV1);
    await expect(division(page)).not.toHaveText(before ?? "");
    expect(await value(v1)).toBe(volts);

    // Sideways on the line of T1, below its flag: the window moves, not the cursor.
    const flag = await boxOf(t1);
    const start = await attribute(t1, "aria-valuemin");
    await swipe(cdp, { x: flag.x + flag.width / 2, y: plot.y + plot.height * 0.6 }, 80, 0);
    await expect.poll(() => attribute(t1, "aria-valuemin")).toBeLessThan(start);
    expect(await value(t1)).toBe(time);

    await viewBar(page).getByRole("button", { name: "Fit" }).click();
    const grab = await boxOf(v1);
    expect(grab.height).toBeGreaterThanOrEqual(44);
    expect(grab.width).toBeLessThanOrEqual(60);
    await swipe(cdp, { x: grab.x + grab.width / 2, y: grab.y + grab.height / 2 }, 0, 12);
    await expect.poll(() => value(v1)).toBeLessThan(volts);

    // A second finger turns a drag that began on a flag into a pinch.
    const unzoomed = await division(page).textContent();
    const flagNow = await boxOf(t1);
    await pinch(cdp, { x: flagNow.x + flagNow.width / 2, y: flagNow.y + flagNow.height / 2 });
    await expect(division(page)).not.toHaveText(unzoomed ?? "");
  } finally {
    await context.close();
  }
});
