import type { Page } from "@playwright/test";
import { appPage, status, topButton } from "./support/app_plot_page";
import { expect, releaseManual, test } from "./support/app_test";
import type { Daemon } from "./support/daemon";

/** What the page does while the trigger does not come, on the real product. */

test.use({ viewport: { width: 1400, height: 800 } });

/** The simulator's channel A swings about ±1.2 V, inside a range of ±2 V. */
const UNREACHABLE_V = 1.9;

interface Trigger {
  mode: string;
  source: string;
  threshold_v: number;
}
interface Config {
  trigger: Trigger;
}

let initial: Config;
const active = async (daemon: Daemon): Promise<Config> =>
  ((await daemon.api("GET", "/api/v1/config")) as { config: Config }).config;

async function setTrigger(daemon: Daemon, change: Partial<Trigger>): Promise<void> {
  const config = await active(daemon);
  Object.assign(config.trigger, { source: "A", ...change });
  await daemon.api("PUT", "/api/v1/config", { config });
}

// One daemon serves every test file: the settings go back afterwards.
test.beforeEach(async ({ daemon }) => {
  await releaseManual(daemon);
  initial ??= await active(daemon);
  await setTrigger(daemon, { mode: "normal", threshold_v: UNREACHABLE_V });
});
test.afterEach(async ({ daemon }) => {
  await releaseManual(daemon);
  await daemon.api("PUT", "/api/v1/config", { config: initial });
});

const cancel = (page: Page) =>
  page.locator("header").getByRole("button", { name: "Cancel", exact: true });
const banners = (page: Page) => page.locator(".scope-banners");
const plot = (page: Page) => page.getByRole("main");

test("Single waits, and Cancel ends the wait", async ({ page, daemon }) => {
  await page.goto(daemon.url);
  await topButton(page, "Single").click();
  await expect(status(page)).toHaveAttribute("title", "Waiting for trigger");
  await expect(plot(page)).toContainText("Waiting for trigger");
  await cancel(page).click();
  await expect(status(page)).toHaveAttribute("title", "Stopped");
  await expect(topButton(page, "Single")).toBeEnabled();
  // A cancel is no problem to report.
  await expect(banners(page)).not.toContainText(/cancel|trigger|answer/i);
});

test("the focus of a button in the plot moves on to what replaces it", async ({ page, daemon }) => {
  await page.goto(daemon.url);
  const inPlot = (name: string) => plot(page).getByRole("button", { name, exact: true });
  // The one that can be focused inside the region of the waveform.
  const drawing = page.getByRole("region", { name: "Waveform" }).getByRole("group").first();
  await inPlot("Single").press("Enter");
  await expect(inPlot("Cancel")).toBeFocused();
  await inPlot("Cancel").press("Enter");
  await expect(inPlot("Single")).toBeFocused();
  await inPlot("Run").press("Enter");
  await expect(inPlot("Run")).toHaveCount(0);
  await expect(drawing).toBeFocused();
});

test("Single says that there was no trigger after the wait time", async ({ page, daemon }) => {
  await page.goto(daemon.url);
  await page.getByRole("textbox", { name: "Wait for Single" }).fill("1.5");
  await topButton(page, "Single").click();
  await expect(banners(page)).toContainText("No trigger", { timeout: 3000 });
  await expect(topButton(page, "Single")).toBeEnabled();
});

test("the live view waits calmly, and the picture is back with the level", async ({
  page,
  daemon,
}) => {
  await page.goto(daemon.url);
  await topButton(page, "Run").click();
  await expect(status(page)).toHaveAttribute("title", "Waiting for trigger", { timeout: 10_000 });
  await expect(plot(page)).toContainText("A picture appears as soon as the trigger happens.");

  // Longer than one preview wait of the daemon: the state must not come and go.
  const seen = await page.evaluate(async () => {
    const states = new Set<string>();
    const end = performance.now() + 7000;
    while (performance.now() < end) {
      states.add(document.querySelector("header [role=status]")?.getAttribute("title") ?? "");
      await new Promise((resolve) => setTimeout(resolve, 50));
    }
    return [...states];
  });
  expect(seen).toEqual(["Waiting for trigger"]);
  await expect(banners(page)).not.toContainText(/error|trigger|answer/i);

  await setTrigger(daemon, { threshold_v: 0 });
  await expect(status(page)).toHaveAttribute("title", "Live", { timeout: 3000 });
  await expect(plot(page)).not.toContainText("A picture appears");
});

test("Stop before the first picture says why there is none", async ({ page, daemon }) => {
  await page.goto(daemon.url);
  await topButton(page, "Run").click();
  await expect(status(page)).toHaveAttribute("title", "Waiting for trigger", { timeout: 10_000 });
  await topButton(page, "Stop").click();
  await expect(plot(page)).toContainText("No signal yet");
  await expect(plot(page)).toContainText("the trigger did not happen in time");
  await expect(page.locator("main")).not.toContainText(/Loading|last live picture/);
  await expect(status(page)).toHaveAttribute("title", "Stopped");
});

test("the capture of Stop never looks like waiting, and Single takes over without an error", async ({
  page,
  daemon,
}) => {
  await page.goto(daemon.url);
  await topButton(page, "Run").click();
  // At once, before the page can know that the trigger does not come.
  await topButton(page, "Stop").click();
  const states = await page.evaluate(async () => {
    const seen = new Set<string>();
    const end = performance.now() + 1500;
    while (performance.now() < end) {
      const header = document.querySelector("header");
      const buttons = [...(header?.querySelectorAll("button") ?? [])].map((b) => b.textContent);
      seen.add(header?.querySelector("[role=status]")?.getAttribute("title") ?? "");
      if (buttons.includes("Cancel")) seen.add("Cancel");
      await new Promise((resolve) => setTimeout(resolve, 50));
    }
    return [...seen];
  });
  expect(states).toEqual(["Stopped"]);
  await topButton(page, "Single").click();
  await expect(status(page)).toHaveAttribute("title", "Waiting for trigger");
  await expect(cancel(page)).toBeVisible();
  await expect(banners(page)).toHaveText("");
  await cancel(page).click();
  await expect(status(page)).toHaveAttribute("title", "Stopped");
});

test("after a drag of the marker the signal crosses the new level at time zero", async ({
  page,
  daemon,
}) => {
  await setTrigger(daemon, { threshold_v: 0 });
  await appPage(daemon).openLive(page);
  await page.getByRole("button", { name: "Switch to Manual" }).click();
  const marker = page.getByRole("slider", { name: /^Trigger marker/ });
  await expect(marker).toHaveAttribute("aria-disabled", "false");
  const box = await marker.boundingBox();
  if (box === null) throw new Error("no marker");
  const [x, y] = [box.x + box.width / 2, box.y + box.height / 2];
  await page.mouse.move(x, y);
  await page.mouse.down();
  await page.mouse.move(x, y - 6, { steps: 3 });
  await page.mouse.up();
  const bar = page.getByRole("region", { name: "Unsaved changes" });
  await bar.getByRole("button", { name: "Apply" }).click();
  await expect(bar).toBeHidden();
  const level = (await active(daemon)).trigger.threshold_v;
  expect(level).toBeGreaterThan(0.1);
  expect(level).toBeLessThan(1);

  await topButton(page, "Single").click();
  await page.waitForURL(/\/captures\//);
  const id = new URL(page.url()).pathname.split("/").at(-1);
  // Two samples on each side of the trigger.
  const envelope = (await daemon.api(
    "GET",
    `/api/v1/captures/${id}/envelope?t_start_ns=-200&t_end_ns=200&bins=100`,
  )) as { analog: { channel: string; min_v: number[]; max_v: number[] }[] };
  const trace = envelope.analog.find((entry) => entry.channel === "A");
  if (trace === undefined) throw new Error("no channel A");
  const low = Math.min(...trace.min_v);
  const high = Math.max(...trace.max_v);
  // Rising through the level, within a few samples.
  expect(low).toBeLessThanOrEqual(level + 0.01);
  expect(high).toBeGreaterThanOrEqual(level - 0.01);
  expect(high - low).toBeLessThan(0.1);
  expect(trace.max_v.at(-1) ?? 0).toBeGreaterThan(trace.min_v[0] ?? 0);
});
