import type { Page } from "@playwright/test";
import { appPage, status } from "./support/app_plot_page";
import { expect, test } from "./support/app_test";
import { showOneBanner } from "./support/banners";

/** Blueprint section 2: the smallest and the largest size of every display class. */
const SIZES = [
  ["1", 1600, 900],
  ["1", 2560, 1080],
  ["2", 1280, 720],
  ["2", 1599, 900],
  ["3a", 900, 640],
  ["3a", 1279, 800],
  ["3b", 640, 900],
  ["3b", 899, 900],
  ["3b", 1080, 1920],
  ["4", 360, 800],
  ["4", 639, 900],
  ["4", 320, 640],
  ["5", 800, 480],
  ["5", 1280, 500],
] as const;

/** What a browser writes itself when a request or a socket fails. */
const FAILED_REQUEST = /Failed to load resource|WebSocket connection to|establish a connection/;

/**
 * What is wrong with the layout on screen, in words. `buttons` limits which buttons must be
 * clickable: an open drawer covers the plot and what is below it.
 */
const faults = (page: Page, buttons: string): Promise<string[]> =>
  page.evaluate((scope) => {
    const found: string[] = [];
    const workspace = document.querySelector(".scope-workspace") as HTMLElement;
    for (const element of [document.documentElement, workspace]) {
      const extra = element.scrollWidth - element.clientWidth;
      if (extra > 0) found.push(`${extra} px wider than the window`);
    }
    // Not what is inside closed details, such as the Copy button of a banner.
    const onScreen = [...document.querySelectorAll<HTMLElement>(scope)].filter((button) =>
      button.checkVisibility({ visibilityProperty: true }),
    );
    for (const button of onScreen) {
      const box = button.getBoundingClientRect();
      if (box.width === 0) continue;
      const x = box.left + box.width / 2;
      const y = box.top + box.height / 2;
      // What is scrolled out of a scrolling area can be scrolled into it.
      let scrolledOut = false;
      for (let area = button.parentElement; area !== null; area = area.parentElement) {
        const style = getComputedStyle(area);
        if (/auto|scroll/.test(`${style.overflowX} ${style.overflowY}`)) {
          const view = area.getBoundingClientRect();
          scrolledOut ||= x < view.left || x > view.right || y < view.top || y > view.bottom;
        }
      }
      // A tab has to work up to its top edge too: the seam's pill lies right above the tabs.
      const heights = button.role === "tab" ? [y, box.top + 1] : [y];
      if (!scrolledOut && !heights.every((h) => button.contains(document.elementFromPoint(x, h)))) {
        const name = button.getAttribute("aria-label") ?? button.textContent;
        found.push(`"${name}" cannot be clicked`);
      }
    }
    // Phones get large controls by their size alone, without a touch screen.
    const phone = /[45]/.test(workspace.dataset["class"] ?? "");
    for (const button of phone ? onScreen : []) {
      const { width, height } = button.getBoundingClientRect();
      const name = button.getAttribute("aria-label") ?? button.textContent ?? "";
      // The pills are small on purpose, with a larger area around them: see `smoke.spec.ts`.
      const pill = /^(Hide|Show) (inspector|readings)$/.test(name);
      if (width > 0 && !pill && (width < 44 || height < 44)) {
        found.push(`"${name}" is only ${width} x ${height} px`);
      }
    }
    const sizeOf = (selector: string) => document.querySelector(selector)?.getBoundingClientRect();
    // The smallest screens with a banner still have to show some of the signal and the panel.
    const plot = sizeOf('[aria-label="Waveform"]');
    if (plot === undefined || plot.width < innerWidth / 2 - 8 || plot.height < 120) {
      found.push(`plot of ${plot?.width} x ${plot?.height} px`);
    }
    const inspector = sizeOf('[aria-label="Inspector"]');
    if (inspector !== undefined && inspector.width > 0) {
      const { width, height } = inspector;
      if (width < Math.min(320, innerWidth) || height < 160 || width > innerWidth) {
        found.push(`inspector of ${width} x ${height} px`);
      }
    }
    return found;
  }, buttons);

test("every size can be used, also after resizing into it", async ({ page, daemon }) => {
  const errors: string[] = [];
  page.on("pageerror", (error) => errors.push(String(error)));
  page.on("console", (message) => {
    if (message.type() === "error" && !FAILED_REQUEST.test(message.text())) {
      errors.push(message.text());
    }
  });
  await page.setViewportSize({ width: 1600, height: 900 });
  await appPage(daemon).openLive(page);
  // A banner takes height from everything below it, so every size is checked with one.
  await showOneBanner(page, daemon);
  const button = (name: string) => page.getByRole("button", { name, exact: true });
  const problems: string[] = [];

  for (const [displayClass, width, height] of SIZES) {
    const size = `class ${displayClass}, ${width} x ${height}`;
    await page.setViewportSize({ width, height });
    await expect(page.locator(".scope-workspace")).toHaveAttribute("data-class", displayClass);
    // Two display frames, so that the plot has followed.
    await page.evaluate(
      () => new Promise((done) => requestAnimationFrame(() => requestAnimationFrame(done))),
    );
    const check = async (state: string, buttons = "button"): Promise<void> => {
      problems.push(...(await faults(page, buttons)).map((fault) => `${size}${state}: ${fault}`));
    };
    await check("");
    if (displayClass === "3a" || displayClass === "5") {
      await button("Inspector").click();
      // The drawer starts below the top bar, which stays usable, its menu too.
      await check(", drawer open", 'header button, [aria-label="Inspector"] button');
      if (displayClass === "5" && problems.length === 0) {
        await button("More").click();
        await check(", drawer and menu open", '[role="menu"] button');
        await button("More").click();
      }
      await button("Close inspector").click();
    } else if (problems.length === 0) {
      // Hidden and shown again: the button for that must be reachable both ways.
      await button("Hide inspector").click({ timeout: 2000 });
      await check(", inspector hidden");
      await button("Show inspector").click({ timeout: 2000 });
    }
  }

  expect(problems).toEqual([]);
  await expect(status(page)).toHaveAttribute("title", "Live");
  expect(errors).toEqual([]);
});

test("a fade shows that the plot can be scrolled further", async ({ page, daemon }) => {
  await page.setViewportSize({ width: 640, height: 900 });
  await appPage(daemon).openLive(page);
  const signal = page.getByRole("group", { name: "Live signal" });
  const fade = page.locator("[data-plot-more]");
  await expect(fade).toBeVisible();
  // Above the time axis, and a press goes through to the plot.
  const [below, area] = [await fade.boundingBox(), await signal.boundingBox()];
  if (below === null || area === null) throw new Error("not on screen");
  expect(below.y + below.height).toBeLessThanOrEqual(area.y + area.height - 24);
  const [x, y] = [below.x + below.width / 2, below.y + below.height / 2];
  // Also once "Waiting for the signal", which lies over the plot, is gone.
  const reachesPlot = (): Promise<boolean> =>
    signal.evaluate((plot, [atX, atY]) => plot.contains(document.elementFromPoint(atX, atY)), [
      x,
      y,
    ] as const);
  await expect.poll(reachesPlot).toBe(true);

  // More than once: the plot takes its new size a moment later, and then has more to scroll.
  const hiddenAtTheEnd = async (): Promise<boolean> => {
    await signal.evaluate((plot) => {
      plot.scrollTop = plot.scrollHeight;
    });
    return fade.isHidden();
  };
  await expect.poll(hiddenAtTheEnd).toBe(true);
  await signal.evaluate((plot) => {
    plot.scrollTop = 0;
  });
  await expect(fade).toBeVisible();
  // In a zoomed browser sizes are fractions, which the browser rounds when it scrolls.
  for (const height of [250.3, 250.5, 250.8]) {
    await signal.evaluate((plot, pixels) => {
      (plot.parentElement as HTMLElement).style.height = `${pixels}px`;
    }, height);
    await expect.poll(hiddenAtTheEnd, `${height} px`).toBe(true);
  }
  await signal.evaluate((plot) => {
    (plot.parentElement as HTMLElement).style.height = "100%";
  });
  // Everything fits here.
  await page.setViewportSize({ width: 1600, height: 900 });
  await expect(fade).toBeHidden();
});
