import type { Locator, Page } from "@playwright/test";
import { appPage, status, topButton } from "./support/app_plot_page";
import { expect, test } from "./support/app_test";
import { clearBanners } from "./support/banners";
import { cursorHandle } from "./support/scenarios";

/** What the user has set up survives every display class and every rotation. */

test.use({ viewport: { width: 1600, height: 900 } });

/** Blueprint section 2: down through all classes, then landscape and portrait by turns. */
const SWEEP = [
  ["1", 2560, 1080],
  ["1", 1600, 900],
  ["2", 1599, 900],
  ["2", 1280, 720],
  ["3a", 1279, 800],
  ["3a", 900, 640],
  ["3b", 899, 900],
  ["3b", 640, 900],
  ["4", 639, 900],
  ["4", 360, 800],
  ["3b", 1080, 1920],
  ["1", 1920, 1080],
  ["3b", 1080, 1920],
  ["5", 800, 480],
  ["4", 480, 800],
  ["5", 800, 480],
  ["1", 1600, 900],
] as const;

// Also while it is inside a closed drawer.
const measureTab = (page: Page): Locator =>
  page.getByRole("tab", { name: "Measure", includeHidden: true });

/** Everything about the picture and the form that a resize must not change. */
async function stateOf(page: Page): Promise<unknown> {
  const sliders: (string | null)[] = [];
  for (const name of ["Cursor T1", "Cursor T2", "Cursor V1", "Cursor V2"]) {
    const slider = page.getByRole("slider", { name });
    for (const value of ["aria-valuenow", "aria-valuemin", "aria-valuemax"]) {
      // For a time cursor, minimum and maximum are the window that is shown: the zoom.
      sliders.push(await slider.getAttribute(value));
    }
  }
  return {
    sliders,
    address: new URL(page.url()).pathname,
    status: await status(page).getAttribute("title"),
    tab: await measureTab(page).getAttribute("aria-selected"),
  };
}

for (const route of ["/", "/captures/:id"]) {
  test(`cursors, zoom, an unsaved change and the tab survive the sweep on ${route}`, async ({
    page,
    daemon,
  }) => {
    test.slow();
    if (route === "/") {
      // Stop keeps its picture on `/`, where it can be zoomed like any capture.
      await appPage(daemon).openLive(page);
      await topButton(page, "Stop").click();
      await expect(status(page)).toHaveAttribute("title", "Stopped");
    } else {
      await appPage(daemon).openCapture(page);
    }
    await clearBanners(page, daemon);
    const view = page.getByRole("region", { name: "View" });
    const division = view.getByTitle("Time between two grid lines");
    const whole = await division.textContent();
    await view.getByRole("button", { name: "Zoom in" }).click();
    await view.getByRole("button", { name: "Zoom in" }).click();
    await expect(division).not.toHaveText(whole ?? "");
    // After zooming, so that the cursors are placed inside what is shown.
    await view.getByRole("button", { name: "T1 T2" }).click();
    await view.getByRole("button", { name: "V1 V2" }).click();

    await measureTab(page).click();
    await page.getByRole("radio", { name: /timing_edges/ }).check();
    await page.getByTestId("measure-more").locator("summary").click();
    const threshold = page.getByLabel("Threshold", { exact: true });
    await threshold.fill("0.1");
    await page.getByTestId("measure-run").click();
    const result = page.getByTestId("measure-result");
    await expect(result).toBeVisible();
    await page.getByRole("tab", { name: "HW Config" }).click();
    await page.getByRole("button", { name: "Switch to Manual" }).click();
    const range = page.getByRole("combobox", { name: "Channel A range" });
    await range.selectOption("5000");
    await measureTab(page).click();

    const cursor = cursorHandle(page, "T1");
    await cursor.focus();
    const placed = await cursor.getAttribute("aria-valuenow");
    await page.keyboard.press("ArrowRight");
    await expect(cursor).not.toHaveAttribute("aria-valuenow", placed ?? "");
    const before = await stateOf(page);
    const bar = page.getByRole("region", { name: "Unsaved changes" });

    for (const [displayClass, width, height] of SWEEP) {
      const size = `${width} x ${height}`;
      await page.setViewportSize({ width, height });
      await expect(page.locator(".scope-workspace")).toHaveAttribute("data-class", displayClass);
      await expect.poll(() => stateOf(page), size).toEqual(before);
      await expect(cursor, size).toBeFocused();
      await expect(bar, size).toContainText("1 change");
      await expect(bar, size).toBeInViewport();
      await expect(bar.getByRole("button", { name: "Apply" }), size).toBeEnabled();
      await expect(threshold, size).toHaveValue("0.1");
      await expect(result, size).not.toContainText("Outdated");
      const wide = await page.evaluate(() => document.documentElement.scrollWidth - innerWidth);
      expect(wide, size).toBeLessThanOrEqual(0);
    }

    // The focus in a field of the inspector: it stays there, also when that becomes a drawer.
    await threshold.focus();
    for (const [displayClass, width, height] of [
      ["3a", 1100, 750],
      ["4", 390, 800],
      ["5", 800, 480],
      ["1", 1600, 900],
    ] as const) {
      await page.setViewportSize({ width, height });
      // First the new layout: before it, everything is still as it was.
      await expect(page.locator(".scope-workspace")).toHaveAttribute("data-class", displayClass);
      await expect(threshold, `${width}`).toBeFocused();
      await expect(threshold, `${width}`).toBeVisible();
      await expect(result, `${width}`).toBeVisible();
    }

    // Also without the inspector, the unsaved change can be applied.
    await page.getByRole("button", { name: "Hide inspector" }).click();
    await expect(bar.getByRole("button", { name: "Apply" })).toBeInViewport();
    await page.getByRole("button", { name: "Show inspector" }).click();
    await expect(measureTab(page)).toHaveAttribute("aria-selected", "true");
    await page.getByRole("tab", { name: "HW Config" }).click();
    await expect(range).toHaveValue("5000");
    // The daemon is shared with the next tests, which must not find it locked.
    await bar.getByRole("button", { name: "Discard" }).click();
    await page.locator("header").getByRole("button", { name: "Observe" }).click();
    await expect(page.getByRole("button", { name: "Switch to Manual" })).toBeVisible();
  });
}
