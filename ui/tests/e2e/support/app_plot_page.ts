import { expect, type Locator, type Page } from "@playwright/test";
import type { Daemon } from "./daemon";
import type { PlotPage } from "./plot_page";
import { swing } from "./scenarios";

/** The page of the real product, used like a user uses it. */

/** A button of the top bar; the empty plot offers Run and Single a second time. */
export function topButton(page: Page, name: "Run" | "Stop" | "Single"): Locator {
  return page.locator("header").getByRole("button", { name, exact: true });
}

export function status(page: Page): Locator {
  return page.locator("header [role=status]");
}

export function appPage(daemon: Daemon): PlotPage {
  async function openLive(page: Page): Promise<void> {
    await page.goto(daemon.url);
    await topButton(page, "Run").click();
    await expect(status(page)).toHaveAttribute("title", "Live");
    // All four analog channels, so the digital ports are on as well.
    await expect(page.getByRole("region", { name: "Readings" }).getByRole("listitem")).toHaveCount(
      4,
    );
  }

  return {
    openLive,
    async openCapture(page) {
      await page.goto(daemon.url);
      await topButton(page, "Single").click();
      await page.waitForURL(/\/captures\//);
      await expect(status(page)).toHaveAttribute("title", /^Capture /);
    },
    /** Drags the seam between plot and inspector back and forth. */
    async resizeContinuously(page, durationMs) {
      const seam = page.getByRole("separator", { name: "Resize inspector" });
      const box = await seam.boundingBox();
      if (box === null) {
        throw new Error("The inspector cannot be resized here.");
      }
      const x = box.x + box.width / 2;
      // The middle, where the collapse button lies over the line, has to work as well.
      const y = box.y + box.height / 2;
      await page.mouse.move(x, y);
      await page.mouse.down();
      await swing(page, durationMs, (value) => ({ x: x - 140 * (1 + value), y }));
      await page.mouse.up();
    },
  };
}
