import { expect, test } from "@playwright/test";
import { appPage, topButton } from "./support/app_plot_page";
import { showOneBanner } from "./support/banners";
import { contrastFaults, focusRingRatio } from "./support/contrast";
import { type Daemon, startDaemon } from "./support/daemon";

/** Both themes, on the states that a user meets, from the colours that are really drawn. */

test.use({ viewport: { width: 1400, height: 900 } });

// Its own daemon: it takes a capture, which another file may have left locked.
let daemon: Daemon;
test.beforeAll(async () => {
  daemon = await startDaemon();
});
test.afterAll(async () => {
  await daemon?.dispose();
});

test("text, fields, icons and the focus ring are readable in both themes", async ({ page }) => {
  test.slow();
  await daemon.api("POST", "/api/v1/capture", { persist: false });
  await appPage(daemon).openLive(page);
  await showOneBanner(page, daemon);
  const faults = new Set<string>();
  const check = async (state: string): Promise<void> => {
    const theme = await page.locator("html").getAttribute("data-theme");
    for (const fault of await contrastFaults(page)) faults.add(`${theme}, ${state}: ${fault}`);
  };
  const open = (tab: string): Promise<void> => page.getByRole("tab", { name: tab }).click();
  const themes = new Set<string | null>();

  for (let round = 0; round < 2; round++) {
    themes.add(await page.locator("html").getAttribute("data-theme"));
    await open("HW Config");
    await check("observing");
    await page.getByRole("button", { name: "Switch to Manual" }).click();
    await page.getByRole("combobox", { name: "Channel A range" }).selectOption("5000");
    await page.getByRole("combobox", { name: "Sample rate" }).selectOption("1000000000");
    await expect(page.getByText("Too fast")).toBeVisible();
    await check("an unsaved change and a refused choice");
    await page
      .getByRole("region", { name: "Unsaved changes" })
      .getByRole("button", { name: "Discard" })
      .click();
    await page.locator("header").getByRole("button", { name: "Observe" }).click();

    for (const tab of ["Captures", "Agent Log", "JSON"]) {
      await open(tab);
      await check(tab);
    }
    await topButton(page, "Stop").click();
    await page.getByRole("button", { name: "T1 T2" }).click();
    await open("Measure");
    await page.getByTestId("measure-run").click();
    await expect(page.getByTestId("measure-result")).toBeVisible();
    await check("a result with cursors");
    await page.getByRole("button", { name: "T1 T2" }).click();
    await topButton(page, "Run").click();

    await page.getByRole("button", { name: "Release USB" }).click();
    await check("a dialog");
    await page.keyboard.press("Escape");
    await page.keyboard.press("Control+k");
    await check("the palette");
    await page.keyboard.press("Escape");

    // Through the page by keyboard.
    for (let press = 0; press < 25; press++) {
      await page.keyboard.press("Tab");
      const ring = await focusRingRatio(page);
      if (ring !== null && ring < 3) {
        const where = await page.evaluate(() => document.activeElement?.outerHTML.slice(0, 80));
        faults.add(`focus ring ${ring.toFixed(2)} < 3 on ${where}`);
      }
    }
    await page.getByRole("button", { name: "Light or dark theme" }).click();
  }

  expect([...themes].sort()).toEqual(["dark", "light"]);
  expect([...faults]).toEqual([]);
});
