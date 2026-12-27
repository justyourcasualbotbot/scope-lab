import { expect, type Locator, type Page, type Response, test } from "@playwright/test";
import { appPage, status, topButton } from "./support/app_plot_page";
import { clearBanners } from "./support/banners";
import { type Daemon, startDaemon } from "./support/daemon";
import { plotStats } from "./support/frame_times";
import { slowProxy } from "./support/proxy";
import { cursorHandle } from "./support/scenarios";

/** What the page does when something goes away, is wrong, or is slow. */

test.use({ viewport: { width: 1400, height: 800 } });

let daemon: Daemon;
test.beforeAll(async () => {
  daemon = await startDaemon();
});
test.afterAll(async () => {
  await daemon?.dispose();
});

const stale = (page: Page): Locator => page.getByText("Stale data — reconnecting...");
const drawn = async (page: Page): Promise<number> => (await plotStats(page))?.framesDrawn ?? 0;
const detail = (response: Response): boolean => response.url().includes("t_start_ns");

/** The window of a capture that is shown: a time cursor cannot leave it. */
const windowOf = async (page: Page): Promise<(string | null)[]> => [
  await cursorHandle(page, "T1").getAttribute("aria-valuemin"),
  await cursorHandle(page, "T1").getAttribute("aria-valuemax"),
  await cursorHandle(page, "T1").getAttribute("aria-valuenow"),
];

test("the daemon stops and returns: zoom and an unsaved change are kept", async ({ page }) => {
  await appPage(daemon).openCapture(page);
  await clearBanners(page, daemon);
  const address = page.url();
  const view = page.getByRole("region", { name: "View" });
  const zoom = view.getByRole("button", { name: "Zoom in" });
  await zoom.click();
  await Promise.all([page.waitForResponse(detail), zoom.click()]);
  await view.getByRole("button", { name: "T1 T2" }).click();
  await page.getByRole("button", { name: "Switch to Manual" }).click();
  const range = page.getByRole("combobox", { name: "Channel A range" });
  await range.selectOption("5000");
  const bar = page.getByRole("region", { name: "Unsaved changes" });
  await expect(bar).toContainText("1 change");
  const before = await windowOf(page);

  await daemon.stop();
  await expect(stale(page)).toBeVisible();
  await expect(status(page)).toHaveAttribute("title", "Reconnecting");
  // The picture stays, is marked as old, and nothing of the set-up is lost.
  await expect(page.getByRole("region", { name: "Waveform" })).toContainText("Old data");
  expect(await windowOf(page)).toEqual(before);
  await expect(range).toHaveValue("5000");

  await daemon.start();
  await expect(stale(page)).toBeHidden({ timeout: 15_000 });
  await expect(status(page)).toHaveAttribute("title", /^Capture /);
  expect(page.url()).toBe(address);
  expect(await windowOf(page)).toEqual(before);
  const [loaded] = await Promise.all([page.waitForResponse(detail), zoom.click()]);
  expect(loaded.status()).toBe(200);
  // The restart took Manual away; the change waits for it to come back.
  await expect(bar).toContainText("You no longer have Manual control.");
  await expect(bar.getByRole("button", { name: "Apply" })).toBeDisabled();
  await page.getByRole("button", { name: "Switch to Manual" }).click();
  await bar.getByRole("button", { name: "Apply" }).click();
  await expect(bar).toBeHidden();
  const { config } = (await daemon.api("GET", "/api/v1/config")) as {
    config: { channels: { range_mv: number }[] };
  };
  expect(config.channels[0]?.range_mv).toBe(5000);
  await page.locator("header").getByRole("button", { name: "Observe" }).click();
  await expect(page.getByRole("button", { name: "Switch to Manual" })).toBeVisible();
});

test("an address without a capture explains itself and leads back", async ({
  page,
  context,
  browserName,
}) => {
  // Only Chromium lets a test read the clipboard.
  const readable = browserName === "chromium";
  if (readable) await context.grantPermissions(["clipboard-read", "clipboard-write"]);
  /** The correlation IDs of all refusals, as the daemon wrote them. */
  const refused: string[] = [];
  page.on("response", async (response) => {
    if (response.url().includes("/api/v1/captures/") && !response.ok()) {
      const { correlation_id } = (await response.json()) as { correlation_id: string };
      refused.push(correlation_id);
    }
  });
  for (const [id, title] of [
    ["bad-id", "Capture not found"],
    ["bad%20id", "Bad capture address"],
  ] as const) {
    refused.length = 0;
    await page.goto(`${daemon.url}/captures/${id}`);
    const plot = page.getByRole("region", { name: "Waveform" });
    await expect(plot).toContainText(title);
    await expect(status(page)).toHaveAttribute("title", "No capture");
    await plot.getByText("Details").click();
    const details = plot.locator("pre");
    const [, shown = ""] = /Correlation ID: (\S+)/.exec((await details.textContent()) ?? "") ?? [];
    await expect.poll(() => refused, id).toContain(shown);
    await plot.getByRole("button", { name: "Copy" }).click();
    await expect(plot.getByRole("button", { name: "Copied" })).toBeVisible();
    if (readable) {
      expect(await page.evaluate(() => navigator.clipboard.readText())).toBe(
        await details.textContent(),
      );
    }
    await expect(plot.getByRole("button", { name: "Try again" })).toHaveCount(0);
    await plot.getByRole("button", { name: "Back to live view" }).click();
    expect(new URL(page.url()).pathname).toBe("/");
  }
});

test("USB released by another program during live, and taken back", async ({ page }) => {
  await appPage(daemon).openLive(page);
  const hardware = async (): Promise<string> =>
    ((await daemon.api("GET", "/api/v1/status")) as { hardware_state: string }).hardware_state;
  await daemon.api("POST", "/api/v1/hardware/release", {});
  await expect(page.getByText("USB released.")).toBeVisible();
  await expect(status(page)).toHaveAttribute("title", "No signal");
  await expect(topButton(page, "Single")).toBeDisabled();
  expect(await hardware()).toBe("released");

  await page.locator(".scope-banners").getByRole("button", { name: "Acquire USB" }).click();
  await expect(page.getByText("USB released.")).toBeHidden();
  await expect(status(page)).toHaveAttribute("title", "Live");
  const before = await drawn(page);
  await expect.poll(() => drawn(page)).toBeGreaterThan(before + 10);
  expect(await hardware()).not.toBe("released");
});

/**
 * Milliseconds from the next click or key press until the page shows what was asked for: an element
 * that matches `shown` exists, and the frame after that was drawn.
 */
async function reaction(
  page: Page,
  type: "click" | "keydown",
  shown: string,
  act: () => Promise<void>,
): Promise<number> {
  await expect(page.locator(shown)).toHaveCount(0);
  await page.evaluate(
    ([event, selector]) => {
      const root = window as unknown as { reactionMs?: number };
      delete root.reactionMs;
      window.addEventListener(
        event as string,
        () => {
          const start = performance.now();
          const observer = new MutationObserver(() => {
            if (document.querySelector(selector as string) === null) return;
            observer.disconnect();
            requestAnimationFrame(() =>
              setTimeout(() => {
                root.reactionMs = performance.now() - start;
              }),
            );
          });
          observer.observe(document, { subtree: true, childList: true, attributes: true });
        },
        { capture: true, once: true },
      );
    },
    [type, shown],
  );
  await act();
  const handle = await page.waitForFunction(
    () => (window as unknown as { reactionMs?: number }).reactionMs,
  );
  return (await handle.jsonValue()) as number;
}

test("on a slow connection the controls still react at once", async ({ page }) => {
  test.slow();
  // 150 ms each way and 8 Mbit/s: a long SSH tunnel.
  const wire = await slowProxy(Number(new URL(daemon.url).port), {
    delayMs: 150,
    bytesPerSecond: 1_000_000,
  });
  try {
    await page.goto(`http://127.0.0.1:${wire.port}`);
    await topButton(page, "Run").click();
    await expect(status(page)).toHaveAttribute("title", "Live", { timeout: 15_000 });
    await expect.poll(() => drawn(page), { timeout: 15_000 }).toBeGreaterThan(2);

    const times: Record<string, number> = {};
    const captures = page.getByRole("tab", { name: "Captures" });
    times["tab"] = await reaction(
      page,
      "click",
      '[data-tab="captures"][aria-selected="true"]',
      () => captures.click(),
    );
    const cursors = page
      .getByRole("region", { name: "View" })
      .getByRole("button", { name: "T1 T2" });
    const handle = '[aria-label="Cursor T1"]:not([hidden])';
    times["cursors"] = await reaction(page, "click", handle, () => cursors.click());
    const t1 = cursorHandle(page, "T1");
    await t1.focus();
    const placed = await t1.getAttribute("aria-valuenow");
    const moved = `[aria-label="Cursor T1"]:not([aria-valuenow="${placed}"])`;
    times["nudge"] = await reaction(page, "keydown", moved, () =>
      page.keyboard.press("ArrowRight"),
    );

    // Dragging a cursor follows the mouse while pictures keep arriving.
    const box = await t1.boundingBox();
    if (box === null) throw new Error("no cursor");
    const [x, y] = [box.x + box.width / 2, box.y + box.height / 2];
    const from = Number(await t1.getAttribute("aria-valuenow"));
    const shown = await drawn(page);
    await page.mouse.move(x, y);
    await page.mouse.down();
    await page.mouse.move(x + 100, y, { steps: 20 });
    await page.mouse.up();
    await expect
      .poll(async () => Number(await t1.getAttribute("aria-valuenow")))
      .toBeGreaterThan(from);
    await expect.poll(() => drawn(page)).toBeGreaterThan(shown);

    // The wire really is slow: what needs the daemon takes a round trip or more.
    const asked = Date.now();
    const [picture] = await Promise.all([
      page.waitForResponse((response) => response.url().includes("/envelope")),
      topButton(page, "Stop").click(),
    ]);
    await picture.finished();
    // A capture and then its picture: two round trips.
    expect(Date.now() - asked).toBeGreaterThan(500);

    for (const [name, ms] of Object.entries(times)) {
      expect(ms, name).toBeLessThan(100);
    }
  } finally {
    await wire.close();
  }
});
