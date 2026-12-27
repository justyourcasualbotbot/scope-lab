import type { Locator } from "@playwright/test";
import { appPage, status, topButton } from "./support/app_plot_page";
import { expect, test } from "./support/app_test";
import { plotStats } from "./support/frame_times";

/** What a browser writes itself when a request or a socket fails. */
const FAILED_REQUEST = /Failed to load resource|WebSocket connection to|establish a connection/;

/** Height in pixels on which a press reaches the control, through the middle of it. */
const targetHeight = (control: Locator): Promise<number> =>
  control.evaluate((element) => {
    const box = element.getBoundingClientRect();
    const x = box.left + box.width / 2;
    let height = 0;
    for (let y = box.top - 40; y < box.bottom + 40; y += 1) {
      if (element.contains(document.elementFromPoint(x, y))) height += 1;
    }
    return height;
  });

test("what a pointer can grab is large enough", async ({ page, daemon }) => {
  await page.goto(daemon.url);
  const inspector = page.getByRole("button", { name: "Hide inspector" });
  // A finger that drags the pill must not scroll the page instead.
  await expect(inspector).toHaveCSS("touch-action", "none");
  const size = (touch: boolean): Promise<void> =>
    page.evaluate((value) => {
      document.documentElement.dataset["touch"] = value;
    }, String(touch));
  const readings = page.getByRole("button", { name: /(Hide|Show) readings/ });
  for (const state of ["shown", "collapsed"]) {
    await size(false);
    expect(await targetHeight(readings), state).toBeGreaterThanOrEqual(32);
    await size(true);
    expect(await targetHeight(readings), `${state}, touch`).toBeGreaterThanOrEqual(44);
    await readings.click();
  }
  // Developer tools must not look for source maps that a release leaves out.
  const script = await page.locator("script[type=module]").getAttribute("src");
  const code = await (await page.request.get(`${daemon.url}${script}`)).text();
  expect(code).not.toContain("sourceMappingURL=");
});

test("Back from a capture runs the live view again", async ({ page, daemon }) => {
  await daemon.api("POST", "/api/v1/capture", {});
  await appPage(daemon).openLive(page);
  await page.getByRole("tab", { name: "Captures" }).click();
  await page
    .getByRole("button", { name: /^Open the capture/ })
    .first()
    .click();
  await expect(status(page)).toHaveAttribute("title", /^Capture /);
  await page.goBack();
  await expect(status(page)).toHaveAttribute("title", "Live");
});

test("run, stop, and a daemon restart without a reload", async ({ page, daemon }) => {
  const errors: string[] = [];
  page.on("pageerror", (error) => errors.push(String(error)));
  page.on("console", (message) => {
    if (message.type() === "error" && !FAILED_REQUEST.test(message.text())) {
      errors.push(message.text());
    }
  });
  const drawn = async (): Promise<number> => (await plotStats(page))?.framesDrawn ?? 0;
  const moreThanNow = async (): Promise<void> => {
    const before = await drawn();
    await expect.poll(drawn).toBeGreaterThan(before + 10);
  };

  await appPage(daemon).openLive(page);
  await moreThanNow();

  const picture = page.waitForResponse((response) => response.url().includes("/envelope"));
  await topButton(page, "Stop").click();
  expect((await picture).ok()).toBe(true);
  await expect(status(page)).toHaveAttribute("title", "Stopped");
  await expect(page.getByRole("region", { name: "View" })).not.toContainText("not a capture");
  await expect(page.getByRole("region", { name: "View" })).toContainText("/ div");

  await topButton(page, "Run").click();
  await moreThanNow();

  await page.evaluate(() => Object.assign(window, { notReloaded: true }));
  await daemon.stop();
  await expect(page.getByText("Stale data — reconnecting...")).toBeVisible();
  await daemon.start();
  await expect(page.getByText("Stale data — reconnecting...")).toBeHidden({ timeout: 15_000 });
  await expect(status(page)).toHaveAttribute("title", "Live");
  await moreThanNow();
  expect(await page.evaluate(() => "notReloaded" in window)).toBe(true);
  expect(errors).toEqual([]);
});

test("the first render takes less than 2 s", async ({ page, daemon }) => {
  await page.goto(daemon.url);
  // The page's own clock starts with the navigation.
  const shownAt = await page.waitForFunction(() => {
    const seen = [...document.querySelectorAll("*")].some(
      (element) =>
        element.textContent === "No signal yet" &&
        // In the page is not enough: it has to be on screen.
        element.checkVisibility({ visibilityProperty: true, opacityProperty: true }),
    );
    return seen ? performance.now() : null;
  });
  expect(await shownAt.jsonValue()).toBeLessThan(2000);
});
