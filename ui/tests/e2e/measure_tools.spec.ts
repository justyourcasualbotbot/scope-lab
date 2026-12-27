import { readFile } from "node:fs/promises";
import type { Download, Locator, Page } from "@playwright/test";
import { appPage, status, topButton } from "./support/app_plot_page";
import { expect, test } from "./support/app_test";
import { clearBanners } from "./support/banners";
import type { Daemon } from "./support/daemon";

/** Measure, the command palette, and the download of a capture on the real product. */

test.use({ viewport: { width: 1400, height: 800 } });

const inspector = (page: Page): Locator => page.getByRole("complementary", { name: "Inspector" });
const result = (page: Page): Locator => page.getByTestId("measure-result");
const measureButton = (page: Page): Locator => page.getByTestId("measure-run");

/** The value beside a name in the result. */
const value = (page: Page, name: string): Locator =>
  result(page)
    .locator("dl > div")
    .filter({ has: page.getByText(name, { exact: true }) })
    .locator("dd");

async function openTab(page: Page, name: string): Promise<void> {
  await inspector(page).getByRole("tab", { name, exact: true }).click();
}

/** A voltage as the page writes it, in volts. */
async function volts(cell: Locator): Promise<number> {
  const [, number = "", unit = ""] =
    /^([−-]?[\d.]+) ?(µV|mV|V)$/.exec((await cell.textContent()) ?? "") ?? [];
  const scale = unit === "µV" ? 1e-6 : unit === "mV" ? 1e-3 : 1;
  return Number(number.replace("−", "-")) * scale;
}

/** The page writes four digits. */
async function expectVolts(cell: Locator, expected: number): Promise<void> {
  await expect(cell).toContainText("V");
  expect(Math.abs((await volts(cell)) - expected)).toBeLessThanOrEqual(
    Math.abs(expected) * 6e-4 + 1e-9,
  );
}

const captureId = (page: Page): string => new URL(page.url()).pathname.split("/").at(-1) ?? "";

type Analysis = {
  measurements: Record<string, number> & {
    channels?: { name: string; total_edges: number }[];
  };
};
const analyze = async (daemon: Daemon, body: Record<string, unknown>): Promise<Analysis> =>
  (await daemon.api("POST", "/api/v1/analyze", body)) as Analysis;

const noSidewaysScroll = async (page: Page): Promise<void> => {
  const wide = await page.evaluate(() => document.documentElement.scrollWidth - innerWidth);
  expect(wide).toBeLessThanOrEqual(0);
};

test("Single, then Measure shows the daemon's numbers, also from T1 to T2", async ({
  page,
  daemon,
}) => {
  await page.goto(daemon.url);
  // A banner that arrives late moves the page between mouse down and up.
  await clearBanners(page, daemon);
  await openTab(page, "Measure");
  await expect(inspector(page)).toContainText("Measuring needs a capture.");
  await inspector(page).getByRole("button", { name: "Single" }).click();
  await expect(measureButton(page)).toBeEnabled();
  await expect(inspector(page).getByRole("tab", { name: "Measure", exact: true })).toHaveAttribute(
    "aria-selected",
    "true",
  );

  await measureButton(page).click();
  const request = {
    capture_id: captureId(page),
    plugin: "basic_voltage",
    params: { channel: "A" },
  };
  const whole = (await analyze(daemon, request)).measurements;
  await expectVolts(value(page, "Peak to peak"), whole["v_pp"] ?? Number.NaN);
  await expectVolts(value(page, "Mean"), whole["v_mean"] ?? Number.NaN);

  await inspector(page).getByRole("button", { name: "Switch T1 T2 on" }).click();
  await inspector(page).getByLabel("T1 to T2").check();
  await expect(result(page)).toContainText("Outdated");
  /** Presses Measure and asks the daemon the same thing that the page asked. */
  const measured = async (): Promise<Analysis["measurements"]> => {
    const [asked] = await Promise.all([
      page.waitForRequest((r) => r.url().endsWith("/api/v1/analyze")),
      measureButton(page).click(),
    ]);
    await expect(result(page)).not.toContainText("Outdated");
    await expect(page.getByTestId("measure-error")).toHaveCount(0);
    return (await analyze(daemon, asked.postDataJSON() as Record<string, unknown>)).measurements;
  };
  const count = (n: number | undefined): string => (n ?? Number.NaN).toLocaleString("en-US");

  const window = await measured();
  expect(window["sample_count"]).toBeLessThan(whole["sample_count"] ?? 0);
  await expect(value(page, "Samples measured")).toHaveText(count(window["sample_count"]));
  await expectVolts(value(page, "Peak to peak"), window["v_pp"] ?? Number.NaN);
  await expectVolts(value(page, "Mean"), window["v_mean"] ?? Number.NaN);

  await inspector(page).getByLabel("Whole capture").check();
  // Channel B is the square wave of the simulator, so it has edges.
  await inspector(page)
    .getByRole("radio", { name: /timing_edges/ })
    .check();
  await inspector(page).getByLabel("Channel", { exact: true }).selectOption("B");
  const timing = await measured();
  expect(timing["rising_edges"]).toBeGreaterThan(0);
  await expect(value(page, "Rising edges")).toHaveText(count(timing["rising_edges"]));
  await expect(value(page, "Falling edges")).toHaveText(count(timing["falling_edges"]));

  await inspector(page)
    .getByRole("radio", { name: /gpio_events/ })
    .check();
  const edges = await measured();
  await expect(result(page).locator("tbody tr")).toHaveCount(16);
  const pin = edges.channels?.find((channel) => channel.name === "D5");
  await expect(result(page).locator("tbody tr").nth(5).locator("td").nth(1)).toHaveText(
    count(pin?.total_edges),
  );
});

test("the palette is used by keyboard alone", async ({ page, daemon }) => {
  await page.goto(daemon.url);
  const palette = page.getByRole("dialog", { name: "Commands" });
  const search = page.getByRole("combobox", { name: "Search commands" });
  const run = async (words: string): Promise<void> => {
    await page.keyboard.press("Control+k");
    await expect(search).toBeFocused();
    await page.keyboard.type(words);
    await page.keyboard.press("Enter");
    await expect(palette).toBeHidden();
  };
  await expect(topButton(page, "Run")).toBeEnabled();
  await run("single");
  await expect(status(page)).toHaveAttribute("title", /^Capture /);
  await run("measure voltage");
  await expect(value(page, "Peak to peak")).toBeVisible();

  const full = page.getByRole("button", { name: "Full", exact: true });
  await full.focus();
  await page.keyboard.press("Control+k");
  await page.keyboard.press("Escape");
  await expect(full).toBeFocused();

  await page.keyboard.press("Control+k");
  await page.keyboard.type("zoom");
  await page.keyboard.press("ArrowDown");
  await expect(page.getByRole("option", { name: /Zoom out/ })).toHaveAttribute(
    "aria-selected",
    "true",
  );
  await page.keyboard.press("Escape");

  await run("release usb");
  const confirm = page.getByRole("dialog", { name: "Release the oscilloscope?" });
  await expect(confirm.getByRole("button", { name: "Cancel" })).toBeFocused();
  await page.keyboard.press("Control+k");
  await expect(palette).toBeHidden();
});

async function saved(download: Download): Promise<Buffer> {
  return readFile(await download.path());
}

test("both files download under the capture's name, as the daemon has them", async ({
  page,
  daemon,
}) => {
  await appPage(daemon).openCapture(page);
  const id = captureId(page);
  await openTab(page, "Captures");
  await inspector(page).getByTestId("row-files").click();
  for (const [button, part] of [
    ["Data (.bin)", "bin"],
    ["Description (.json)", "json"],
  ] as const) {
    const [download] = await Promise.all([
      page.waitForEvent("download"),
      inspector(page).getByRole("button", { name: button }).click(),
    ]);
    expect(download.suggestedFilename()).toBe(`${id}.${part}`);
    const response = await page.request.get(`${daemon.url}/api/v1/captures/${id}/raw?part=${part}`);
    const expected = await response.body();
    expect((await saved(download)).equals(expected)).toBe(true);
    expect(expected.length).toBeGreaterThan(100);
  }
});

test("a capture that is only in memory downloads too", async ({ page, daemon }) => {
  await page.goto(daemon.url);
  await topButton(page, "Run").click();
  await topButton(page, "Stop").click();
  await openTab(page, "JSON");
  await expect(inspector(page)).toContainText("Only in memory");
  const [download] = await Promise.all([
    page.waitForEvent("download"),
    inspector(page).getByRole("button", { name: "Data (.bin)" }).click(),
  ]);
  expect((await saved(download)).length).toBeGreaterThan(100);
});

test("inputs and the result survive every display class", async ({ page, daemon }) => {
  await appPage(daemon).openCapture(page);
  await openTab(page, "Measure");
  await inspector(page)
    .getByRole("radio", { name: /timing_edges/ })
    .check();
  await page.getByTestId("measure-more").locator("summary").click();
  const threshold = inspector(page).getByLabel("Threshold", { exact: true });
  await threshold.fill("0.1");
  await measureButton(page).click();
  await expect(result(page)).toBeVisible();

  for (const [width, height, shape] of [
    [1000, 700, "3a"],
    [820, 1180, "3b"],
    [390, 800, "4"],
    [844, 390, "5"],
    [320, 640, "4"],
    [1600, 900, "1"],
  ] as const) {
    await page.setViewportSize({ width, height });
    // The page lays itself out a moment after the window changed.
    await expect(page.locator(".scope-workspace")).toHaveAttribute("data-class", shape);
    const opener = page.locator("[data-opens-inspector]");
    if ((await opener.isVisible()) && (await opener.getAttribute("aria-expanded")) === "false") {
      await opener.click();
    }
    await expect(threshold, `${width}`).toHaveValue("0.1");
    await expect(result(page)).toBeVisible();
    await expect(result(page)).not.toContainText("Outdated");
    await noSidewaysScroll(page);
    // The last tab is reached by scrolling inside the tab row.
    await openTab(page, "JSON");
    await openTab(page, "Measure");
    await noSidewaysScroll(page);
  }
});

test("a held Enter in the palette presses nothing behind it", async ({ page, daemon }) => {
  await appPage(daemon).openLive(page);
  await clearBanners(page, daemon);
  let captures = 0;
  page.on("request", (request) => {
    if (request.method() === "POST" && request.url().endsWith("/api/v1/capture")) captures += 1;
  });
  for (const [words, outcome] of [
    ["open captures", page.getByRole("tab", { name: "Captures" })],
    ["release usb", page.getByRole("dialog", { name: "Release the oscilloscope?" })],
  ] as const) {
    await topButton(page, "Stop").focus();
    await page.keyboard.press("Control+k");
    await page.keyboard.type(words);
    // The second press of a key that is still down is its repeat.
    await page.keyboard.down("Enter");
    await page.keyboard.down("Enter");
    await page.keyboard.down("Enter");
    await page.keyboard.up("Enter");
    await expect(outcome).toBeVisible();
  }
  await expect(page.getByRole("dialog", { name: "Release the oscilloscope?" })).toBeVisible();
  await expect(status(page)).toHaveAttribute("title", "Live");
  expect(captures).toBe(0);
});

test("the focus is never lost", async ({ page, daemon }) => {
  await appPage(daemon).openCapture(page);
  await clearBanners(page, daemon);
  await openTab(page, "Measure");
  // A slow answer, so that Cancel appears.
  await page.route("**/api/v1/analyze", async (route) => {
    await new Promise((resolve) => setTimeout(resolve, 1200));
    await route.continue();
  });
  await measureButton(page).focus();
  const width = (await measureButton(page).boundingBox())?.width;
  await page.keyboard.press("Enter");
  await expect(measureButton(page)).toHaveText("Cancel");
  await expect(measureButton(page)).toBeFocused();
  expect((await measureButton(page).boundingBox())?.width).toBe(width);
  await expect(result(page)).toBeVisible();
  await expect(measureButton(page)).toBeFocused();

  // Discard from the palette hides the bar that had the focus.
  await openTab(page, "HW Config");
  await page.getByRole("button", { name: "Switch to Manual" }).click();
  await inspector(page).getByLabel("Samples").fill("2000");
  const bar = page.getByRole("region", { name: "Unsaved changes" });
  await bar.getByRole("button", { name: "Discard" }).focus();
  await page.keyboard.press("Control+k");
  await page.keyboard.type("discard");
  await page.keyboard.press("Enter");
  await expect(bar).toBeHidden();
  // Where the bar's own buttons would put it: on something that can be seen.
  await expect(page.locator(":focus")).toBeVisible();
  // The daemon is shared with the next tests, which must not find it locked.
  await page.locator("header").getByRole("button", { name: "Observe" }).click();
  await expect(page.getByRole("button", { name: "Switch to Manual" })).toBeVisible();

  // Over the open menu of a phone.
  await page.setViewportSize({ width: 390, height: 800 });
  const more = page.locator("header").getByRole("button", { name: "More" });
  await more.click();
  await page.keyboard.press("Control+k");
  await page.keyboard.press("Escape");
  await expect(more).toBeFocused();
});

test("a double click on Open stays in the list", async ({ page, daemon }) => {
  await daemon.api("POST", "/api/v1/capture", {});
  await appPage(daemon).openCapture(page);
  await clearBanners(page, daemon);
  await openTab(page, "Captures");
  const captures = page.getByRole("tab", { name: "Captures" });
  await inspector(page)
    // The newest one is open already.
    .getByRole("button", { name: /^Open the capture/, disabled: false })
    .first()
    .dblclick();
  await expect(page.getByTestId("row-files")).toBeVisible();
  await expect(captures).toHaveAttribute("aria-selected", "true");
});

test("on a small phone a new result comes into view", async ({ page, daemon }) => {
  await page.setViewportSize({ width: 320, height: 640 });
  await appPage(daemon).openCapture(page);
  await clearBanners(page, daemon);
  await openTab(page, "Measure");
  await inspector(page)
    .getByRole("radio", { name: /gpio_events/ })
    .check();
  await measureButton(page).focus();
  await page.keyboard.press("Enter");
  await expect(result(page).getByRole("heading")).toBeInViewport({ ratio: 1 });
  await expect(measureButton(page)).toBeFocused();
});
