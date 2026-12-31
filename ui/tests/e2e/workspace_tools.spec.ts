import { execFile } from "node:child_process";
import path from "node:path";
import { fileURLToPath } from "node:url";
import { promisify } from "node:util";
import type { Locator, Page, Request } from "@playwright/test";
import { appPage, topButton } from "./support/app_plot_page";
import { expect, test } from "./support/app_test";
import { clearBanners } from "./support/banners";
import { plotStats } from "./support/frame_times";
import { cursorHandle, plotRegion } from "./support/scenarios";

/** Zoom, cursors, readings, and the Agent view on the real product. */

test.use({ viewport: { width: 1400, height: 800 } });

const CLI = path.resolve(
  fileURLToPath(new URL("../../..", import.meta.url)),
  process.env["SCOPE_CLI_BIN"] ?? "build/debug/scope-cli",
);
const run = promisify(execFile);

const viewBar = (page: Page): Locator => page.getByRole("region", { name: "View" });
const readings = (page: Page): Locator => page.getByRole("region", { name: "Readings" });
const division = (page: Page): Locator => viewBar(page).getByTitle("Time between two grid lines");

/** A request for a window of a capture, as zooming makes it. */
const isDetail = (request: Request): boolean =>
  request.url().includes("/envelope?") && request.url().includes("t_start_ns");

const binsOf = (request: Request): number =>
  Number(new URL(request.url()).searchParams.get("bins"));

const valueNow = async (handle: Locator): Promise<number> =>
  Number(await handle.getAttribute("aria-valuenow"));

/** Grabs a handle where it is and moves it by the given distance. */
async function drag(page: Page, handle: Locator, dx: number, dy: number): Promise<void> {
  const box = await handle.boundingBox();
  const plot = await plotRegion(page).boundingBox();
  if (box === null || plot === null) throw new Error("The handle is not visible.");
  // A time cursor is as high as the plot, a voltage cursor as wide.
  const x = dy === 0 ? box.x + box.width / 2 : plot.x + plot.width * 0.6;
  const y = dy === 0 ? plot.y + plot.height * 0.6 : box.y + box.height / 2;
  await page.mouse.move(x, y);
  await page.mouse.down();
  await page.mouse.move(x + dx, y + dy, { steps: 5 });
  await page.mouse.up();
}

test("zooming by wheel and buttons loads more detail", async ({ page, daemon }) => {
  await appPage(daemon).openCapture(page);
  const whole = await division(page).textContent();
  const plot = await plotRegion(page).boundingBox();
  if (plot === null) throw new Error("no plot");

  const [byButton] = await Promise.all([
    page.waitForRequest(isDetail),
    viewBar(page).getByRole("button", { name: "Zoom in" }).click(),
  ]);
  await expect(division(page)).not.toHaveText(whole ?? "");
  expect(binsOf(byButton)).toBeGreaterThan(plot.width);

  await page.mouse.move(plot.x + plot.width / 2, plot.y + plot.height / 2);
  const [byWheel] = await Promise.all([page.waitForRequest(isDetail), page.mouse.wheel(0, -600)]);
  expect((await byWheel.response())?.status()).toBe(200);

  await viewBar(page).getByRole("button", { name: "Fit" }).click();
  await expect(division(page)).toHaveText(whole ?? "");
  await expect(page.getByText("details did not load")).toHaveCount(0);
});

test("cursors can be dragged and moved by keys", async ({ page, daemon }) => {
  await appPage(daemon).openCapture(page);
  await viewBar(page).getByRole("button", { name: "T1 T2" }).click();
  await viewBar(page).getByRole("button", { name: "V1 V2" }).click();
  const t1 = cursorHandle(page, "T1");
  const v1 = page.getByRole("slider", { name: "Cursor V1" });
  await expect(v1).toBeVisible();

  const delta = readings(page).getByRole("listitem").filter({ hasText: /^Δt/ });
  const volts = readings(page).getByRole("listitem").filter({ hasText: /^ΔV A/ });
  const before = [await valueNow(t1), await valueNow(v1)];
  const texts = [await delta.textContent(), await volts.textContent()];
  const stats = await plotStats(page);
  await drag(page, t1, 60, 0);
  await drag(page, v1, 0, 20);
  await expect.poll(() => valueNow(t1)).toBeGreaterThan(before[0] ?? 0);
  await expect.poll(() => valueNow(v1)).toBeLessThan(before[1] ?? 0);
  await expect(delta).not.toHaveText(texts[0] ?? "");
  await expect(volts).not.toHaveText(texts[1] ?? "");
  // Moving cursors redraws them alone.
  const after = await plotStats(page);
  expect(after?.layers.traces.redraws).toBe(stats?.layers.traces.redraws);
  expect(after?.layers.grid.redraws).toBe(stats?.layers.grid.redraws);

  const dragged = await valueNow(v1);
  await v1.focus();
  await page.keyboard.press("ArrowUp");
  await expect.poll(() => valueNow(v1)).toBeGreaterThan(dragged);
  await t1.focus();
  const moved = await valueNow(t1);
  await page.keyboard.press("Shift+ArrowLeft");
  await expect.poll(() => valueNow(t1)).toBeLessThan(moved);
});

test("the Agent view draws what an agent gets", async ({ page, daemon }) => {
  await appPage(daemon).openCapture(page);
  const [request] = await Promise.all([
    page.waitForRequest(isDetail),
    viewBar(page).getByRole("button", { name: "Agent view" }).click(),
  ]);
  expect(binsOf(request)).toBe(50);
  expect((await request.response())?.status()).toBe(200);
  await viewBar(page).getByRole("button", { name: "Full", exact: true }).click();
  await expect(viewBar(page).getByRole("button", { name: "Full", exact: true })).toHaveAttribute(
    "aria-pressed",
    "true",
  );
});

test("Show opens what an agent looked at", async ({ page, daemon }) => {
  await appPage(daemon).openLive(page);
  const { capture_id: id, metadata } = (await daemon.api("POST", "/api/v1/capture", {
    persist: false,
  })) as { capture_id: string; metadata: { t_start_ns: number; t_end_ns: number } };
  const span = metadata.t_end_ns - metadata.t_start_ns;
  const from = Math.round(metadata.t_start_ns + span * 0.4);
  const to = Math.round(metadata.t_start_ns + span * 0.5);
  // As `scope-cli slice` asks.
  await daemon.api(
    "GET",
    `/api/v1/captures/${id}/envelope?source=agent&source_tool=scope-cli%20slice&bins=50` +
      `&t_start_ns=${from}&t_end_ns=${to}`,
  );
  await page.getByRole("tab", { name: "Agent Log" }).click();
  await page
    .getByRole("listitem")
    .filter({ hasText: "scope-cli slice" })
    .getByRole("button", { name: /^Show the part/ })
    .first()
    .click();
  await page.waitForURL(new RegExp(`/captures/${id}$`));
  const remove = viewBar(page).getByRole("button", { name: "Remove the agent mark" });
  await expect(remove).toBeVisible();
  await expect(viewBar(page)).toContainText("AGENT scope-cli slice");
  // The window fills 60 % of the view, so a cursor pair placed now lies around it.
  await viewBar(page).getByRole("button", { name: "T1 T2" }).click();
  const visible = (to - from) / 0.6;
  const t1 = cursorHandle(page, "T1");
  await expect
    .poll(async () => Number(await t1.getAttribute("aria-valuemax")) - (await minimum(t1)))
    .toBeLessThan(visible * 1.01);
  await remove.click();
  await expect(remove).toHaveCount(0);
  await topButton(page, "Run").click();
  await expect(viewBar(page).getByRole("button", { name: "Zoom in" })).toBeDisabled();
});

test("the Agent view after Show is what scope-cli slice printed", async ({ page, daemon }) => {
  await appPage(daemon).openLive(page);
  const { capture_id: id, metadata } = (await daemon.api("POST", "/api/v1/capture", {
    persist: false,
  })) as { capture_id: string; metadata: { t_start_ns: number; t_end_ns: number } };
  const span = metadata.t_end_ns - metadata.t_start_ns;
  const from = Math.round(metadata.t_start_ns + span * 0.4);
  const to = Math.round(metadata.t_start_ns + span * 0.5);
  const args = `--unix ${daemon.dir}/s slice ${id} --from-ns ${from} --to-ns ${to}`;
  const { stdout } = await run(CLI, `${args} --bins 40 --channels A,PORT0`.split(" "));
  const printed = JSON.parse(stdout) as Record<string, unknown>;
  await page.getByRole("tab", { name: "Agent Log" }).click();
  await page
    .getByRole("listitem")
    .filter({ hasText: "scope-cli slice" })
    .filter({ hasText: "A, PORT0" })
    .getByRole("button", { name: /^Show the part/ })
    .first()
    .click();
  await page.waitForURL(new RegExp(`/captures/${id}$`));
  const [request] = await Promise.all([
    page.waitForRequest(isDetail),
    viewBar(page).getByRole("button", { name: "Agent view" }).click(),
  ]);
  const drawn = (await (await request.response())?.json()) as Record<string, unknown>;
  expect(drawn["bin_count"]).toBe(40);
  for (const field of ["t_start_ns", "t_end_ns", "bin_count", "analog", "digital_envelope"]) {
    expect(drawn[field], field).toEqual(printed[field]);
  }
  await expect(page.getByText("not what the agent got")).toHaveCount(0);
  await page.screenshot({ path: test.info().outputPath("inspection.png") });
});

const minimum = async (handle: Locator): Promise<number> =>
  Number(await handle.getAttribute("aria-valuemin"));

test("nothing scrolls sideways at 320 px with everything switched on", async ({ page, daemon }) => {
  await page.setViewportSize({ width: 320, height: 640 });
  await appPage(daemon).openCapture(page);
  await viewBar(page).getByRole("button", { name: "T1 T2" }).click();
  await viewBar(page).getByRole("button", { name: "V1 V2" }).click();
  await expect(viewBar(page).getByRole("combobox")).toBeVisible();
  const extra = await page.evaluate(() =>
    [document.documentElement, ...document.querySelectorAll('[aria-label="View"]')].map(
      (element) => element.scrollWidth - element.clientWidth,
    ),
  );
  expect(extra).toEqual([0, 0]);
  // Readings and view bar wrap; the inspector gives way to them, not the plot.
  expect((await plotRegion(page).boundingBox())?.height).toBeGreaterThanOrEqual(120);
  expect((await page.getByRole("tablist").boundingBox())?.y).toBeLessThan(640 - 44);
});

test("the pill of the inspector does not reach over the view bar", async ({ page, daemon }) => {
  await appPage(daemon).openCapture(page);
  /** Buttons of the view bar of which the lower edge belongs to something else. */
  const covered = (): Promise<string[]> =>
    page.evaluate(() =>
      [...document.querySelectorAll<HTMLElement>('[aria-label="View"] button')]
        .filter((button) => {
          const box = button.getBoundingClientRect();
          return [box.left + 2, box.left + box.width / 2, box.right - 2].some(
            (x) => !button.contains(document.elementFromPoint(x, box.bottom - 2)),
          );
        })
        .map((button) => button.getAttribute("aria-label") ?? button.textContent ?? ""),
    );
  for (const [width, height] of [
    [320, 640],
    [360, 800],
    [390, 800],
    [639, 900],
    [700, 900],
  ] as const) {
    await page.setViewportSize({ width, height });
    await expect.poll(covered, { message: `${width} x ${height}` }).toEqual([]);
    await page.getByRole("button", { name: "Hide inspector" }).click();
    await expect.poll(covered, { message: `${width} x ${height}, hidden` }).toEqual([]);
    await page.getByRole("button", { name: "Show inspector" }).click();
  }
});

/** Tenths of the time axis in which the traces layer is empty. */
const emptyTenths = (page: Page): Promise<number[]> =>
  page.evaluate(() => {
    const canvas = document.querySelector('[data-plot-layer="traces"]') as HTMLCanvasElement;
    const host = document.querySelector("[data-scope-plot]") as HTMLElement;
    const scale = canvas.width / canvas.getBoundingClientRect().width;
    // The digital label column and the marker margin, as in `lane_layout.ts`.
    const left = Math.round(32 * scale);
    const width = Math.round((host.clientWidth - 20) * scale) - left;
    const height = Math.round(host.clientHeight * scale);
    const { data } = (canvas.getContext("2d") as CanvasRenderingContext2D).getImageData(
      left,
      0,
      width,
      height,
    );
    return Array.from({ length: 10 }, (_, tenth) => tenth).filter((tenth) => {
      for (let x = Math.floor((tenth * width) / 10); x < ((tenth + 1) * width) / 10; x++) {
        for (let y = 0; y < height; y++) {
          if (data[4 * (y * width + x) + 3] !== 0) return false;
        }
      }
      return true;
    });
  });

test("panning past what is loaded never leaves an empty stretch", async ({ page, daemon }) => {
  await appPage(daemon).openCapture(page);
  const zoom = viewBar(page).getByRole("button", { name: "Zoom in" });
  await zoom.click();
  await zoom.click();
  const [response] = await Promise.all([
    page.waitForResponse((answer) => isDetail(answer.request())),
    zoom.click(),
  ]);
  await response.finished();
  // Nothing more arrives: what was loaded and the whole capture are all there is.
  await page.route("**/envelope?*t_start_ns*", () => {});
  expect(await emptyTenths(page)).toEqual([]);
  await plotRegion(page).locator("[role=group]").focus();
  for (let step = 0; step < 3; step++) {
    await page.keyboard.press("Shift+ArrowRight");
    await expect.poll(() => emptyTenths(page)).toEqual([]);
  }
});

test("a phone with both cursor pairs on still shows the plot", async ({ page, daemon }) => {
  await page.setViewportSize({ width: 390, height: 664 });
  await appPage(daemon).openCapture(page);
  await clearBanners(page, daemon);
  await viewBar(page).getByRole("button", { name: "T1 T2" }).click();
  await viewBar(page).getByRole("button", { name: "V1 V2" }).click();
  const heightOf = async (name: string): Promise<number> =>
    (await page.getByRole(name === "Waveform" ? "region" : "complementary", { name }).boundingBox())
      ?.height ?? 0;
  // The inspector gives way first: the plot keeps more than one lane.
  await expect.poll(() => heightOf("Waveform")).toBeGreaterThanOrEqual(180);
  const inspector = await heightOf("Inspector");
  expect(inspector).toBeGreaterThanOrEqual(160);

  // A height that the user chooses is taken, starting from what is on screen.
  const seam = page.getByRole("separator", { name: "Resize inspector" });
  await seam.focus();
  await page.keyboard.press("ArrowUp");
  await expect.poll(() => heightOf("Inspector")).toBeGreaterThan(inspector + 10);
  expect(await heightOf("Inspector")).toBeLessThan(inspector + 24);
  await page.keyboard.press("ArrowDown");
  await expect.poll(() => heightOf("Inspector")).toBeLessThan(inspector + 6);
});

test("the focused plot has an outline, in both themes", async ({ page, daemon }) => {
  await appPage(daemon).openCapture(page);
  const scroller = page.locator("[data-plot-scroller]");
  const box = await scroller.boundingBox();
  if (box === null) throw new Error("no plot");
  // A piece of the left edge, where nothing else is drawn differently by the focus.
  const clip = { x: box.x, y: box.y + box.height / 2, width: 2, height: 40 };
  const themes: (string | null)[] = [];
  for (let theme = 0; theme < 2; theme += 1) {
    themes.push(await page.locator("html").getAttribute("data-theme"));
    await scroller.focus();
    await page.keyboard.press("Shift+Tab");
    await expect(scroller).not.toBeFocused();
    const before = await page.screenshot({ clip });
    await page.keyboard.press("Tab");
    await expect(scroller).toBeFocused();
    expect((await page.screenshot({ clip })).equals(before)).toBe(false);
    await page.getByRole("button", { name: "Light or dark theme" }).click();
    await expect(page.locator("html")).not.toHaveAttribute("data-theme", themes[theme] ?? "");
  }
  expect([...themes].sort()).toEqual(["dark", "light"]);
});
