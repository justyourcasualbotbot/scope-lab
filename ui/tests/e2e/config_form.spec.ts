import type { Locator, Page } from "@playwright/test";
import { appPage, topButton } from "./support/app_plot_page";
import { expect, test } from "./support/app_test";
import type { Daemon } from "./support/daemon";

/** The settings form, the unsaved bar, and the trigger marker on the real product. */

test.use({ viewport: { width: 1400, height: 800 } });

interface Config {
  sample_rate_hz: number;
  num_samples: number;
  pre_trigger_ratio: number;
  channels: { channel: string; range_mv: number }[];
  digital_ports: { port: string; threshold_v: number }[];
  trigger: { threshold_v: number; auto_trigger_ms: number };
}
interface Active {
  config_revision: number;
  config: Config;
}

let initial: Config;
const active = async (daemon: Daemon) => (await daemon.api("GET", "/api/v1/config")) as Active;
/** Releases the lock on behalf of whoever holds it, as that holder. */
async function release(daemon: Daemon): Promise<void> {
  const lease = (await daemon.api("GET", "/api/v1/lock")) as { holder_id?: string };
  if (lease.holder_id !== undefined) {
    await daemon.api("POST", "/api/v1/lock", { action: "release", holder_id: lease.holder_id });
  }
}

// One daemon serves every test: each starts without a lock and with the same settings.
test.beforeEach(async ({ daemon }) => {
  await release(daemon);
  initial ??= (await active(daemon)).config;
  await daemon.api("PUT", "/api/v1/config", { config: initial });
});

const bar = (page: Page): Locator => page.getByRole("region", { name: "Unsaved changes" });
const marker = (page: Page): Locator => page.getByRole("slider", { name: /^Trigger marker/ });
const slider = (page: Page): Locator => page.getByRole("slider", { name: "Trigger level" });
const level = (page: Page): Locator =>
  page.getByRole("textbox", { name: "Trigger level in volts" });
const range = (page: Page, channel = "A"): Locator =>
  page.getByRole("combobox", { name: `Channel ${channel} range` });
const apply = (page: Page): Locator => bar(page).getByRole("button", { name: "Apply" });

async function openManual(page: Page, daemon: Daemon): Promise<void> {
  await appPage(daemon).openLive(page);
  await page.getByRole("button", { name: "Switch to Manual" }).click();
  await expect(range(page)).toBeEnabled();
}

test("Observe shows the settings read-only and the marker locked", async ({ page, daemon }) => {
  await appPage(daemon).openLive(page);
  await expect(range(page)).toBeDisabled();
  await expect(slider(page)).toBeDisabled();
  await expect(marker(page)).toHaveAttribute("aria-disabled", "true");
  await expect(marker(page)).toHaveAccessibleName(/Switch to Manual/);
  // The choices of this browser work anyway.
  await expect(page.getByRole("checkbox", { name: "D3", exact: true })).toBeEnabled();
  await expect(bar(page)).toBeHidden();
});

test("a new range is applied and the live view follows", async ({ page, daemon }) => {
  await openManual(page, daemon);
  await expect(marker(page)).toHaveAttribute("aria-valuemax", "2");
  await range(page).selectOption("5000");
  // The lanes wait for Apply.
  await expect(bar(page)).toContainText("1 change");
  await expect(marker(page)).toHaveAttribute("aria-valuemax", "2");
  await apply(page).click();
  await expect(bar(page)).toBeHidden();
  await expect(marker(page)).toHaveAttribute("aria-valuemax", "5");
  await expect(page.getByRole("status").filter({ hasText: "Settings applied" })).toBeVisible();
  expect((await active(daemon)).config.channels[0]?.range_mv).toBe(5000);
});

test("the marker, the slider, and the field are one level", async ({ page, daemon }) => {
  await openManual(page, daemon);
  const box = await marker(page).boundingBox();
  if (box === null) throw new Error("no marker");
  await page.mouse.move(box.x + box.width / 2, box.y + box.height / 2);
  await page.mouse.down();
  await page.mouse.move(box.x + box.width / 2, box.y + box.height / 2 - 20, { steps: 8 });
  await page.mouse.up();
  await expect(level(page)).not.toHaveValue("0");
  const dragged = Number(await level(page).inputValue());
  expect(dragged).toBeGreaterThan(0.2);
  await expect(slider(page)).toHaveAttribute("aria-valuetext", `${dragged} V`);
  await expect(marker(page)).toHaveAttribute("aria-valuenow", String(dragged));
  // Nothing has reached the oscilloscope.
  expect((await active(daemon)).config.trigger.threshold_v).toBe(initial.trigger.threshold_v);

  await marker(page).focus();
  // Down: the drag may have reached the top of the lane.
  await page.keyboard.press("ArrowDown");
  await expect.poll(async () => Number(await level(page).inputValue())).toBeLessThan(dragged);
  const set = Number(await level(page).inputValue());
  await apply(page).click();
  await expect(bar(page)).toBeHidden();
  expect((await active(daemon)).config.trigger.threshold_v).toBeCloseTo(set, 6);
});

test("the marker of a digital pin says where the pin is chosen", async ({ page, daemon }) => {
  await openManual(page, daemon);
  const source = page.getByRole("combobox", { name: "Source" });
  await source.selectOption("PORT0");
  await expect(page.getByRole("img", { name: /^Trigger marker on D0.*HW Config/ })).toBeVisible();
  await expect(marker(page)).toBeHidden();
  await source.selectOption("B");
  await marker(page).press("ArrowUp");
  await expect(level(page)).toHaveValue("0.02");
});

/** The level in every place that shows it. */
async function expectLevel(page: Page, volts: number): Promise<void> {
  await expect(level(page)).toHaveValue(String(volts));
  await expect(slider(page)).toHaveValue(String(volts));
  await expect(slider(page)).toHaveAttribute("aria-valuetext", `${volts} V`.replace("-", "−"));
  await expect(marker(page)).toHaveAttribute("aria-valuenow", String(volts));
}

test("the marker stops where the new range ends", async ({ page, daemon }) => {
  await openManual(page, daemon);
  // The lane still has ±2 V.
  await range(page).selectOption("200");
  const box = await marker(page).boundingBox();
  if (box === null) throw new Error("no marker");
  const [x, y] = [box.x + box.width / 2, box.y + box.height / 2];
  await page.mouse.move(x, y);
  await page.mouse.down();
  await page.mouse.move(x, y - 30, { steps: 5 });
  await expectLevel(page, 0.2);
  // Further up the draft stays the same, and so does the marker.
  await page.mouse.move(x, y - 60, { steps: 5 });
  await expectLevel(page, 0.2);
  await page.mouse.up();
  await marker(page).focus();
  await page.keyboard.press("ArrowUp");
  await expectLevel(page, 0.2);
  await expect(marker(page)).toHaveAttribute("aria-valuetext", /^0\.200 V/);
});

test("the slider stands at the level after a change of the range", async ({ page, daemon }) => {
  await openManual(page, daemon);
  await range(page).selectOption("20000");
  await level(page).fill("0.55");
  await level(page).blur();
  await expectLevel(page, 0.55);
  await range(page).selectOption("1000");
  await expectLevel(page, 0.55);
  await slider(page).press("ArrowRight");
  await expectLevel(page, 0.56);
  // With the mouse it takes whole steps, and all still agree.
  const box = await slider(page).boundingBox();
  if (box === null) throw new Error("no slider");
  await page.mouse.click(box.x + box.width * 0.3, box.y + box.height / 2);
  await expect(level(page)).toHaveValue(/^-0\.\d{1,2}$/);
  await expectLevel(page, Number(await level(page).inputValue()));
});

/** Drags the thumb of a slider to a share of its width. */
async function dragTo(page: Page, input: Locator, share: number): Promise<void> {
  await input.scrollIntoViewIfNeeded();
  const box = await input.boundingBox();
  if (box === null) throw new Error("no slider");
  /** Where the thumb is, as a share of the width. */
  const at = await input.evaluate((element: HTMLInputElement) => {
    const [min, max, value] = [element.min, element.max, element.value].map(Number) as [
      number,
      number,
      number,
    ];
    return (value - min) / (max - min);
  });
  const from = box.x + box.width * at;
  const y = box.y + box.height / 2;
  await page.mouse.move(from, y);
  await page.mouse.down();
  await page.mouse.move(box.x + box.width * share, y, { steps: 5 });
  await page.mouse.up();
}

test("position and thresholds are dragged, applied, and reach the oscilloscope", async ({
  page,
  daemon,
}) => {
  await openManual(page, daemon);
  await page.getByRole("button", { name: "T1 T2" }).click();
  const cursor = page.getByRole("slider", { name: "Cursor T1" });
  const start = async () => Number(await cursor.getAttribute("aria-valuemin"));
  const before = await start();

  const position = page.getByRole("slider", { name: "Trigger position" });
  await dragTo(page, position, 0.8);
  const percent = page.getByRole("textbox", { name: "Trigger position in percent" });
  await expect(percent).toHaveValue(/^(79|80|81)$/);
  const ratio = Number(await percent.inputValue()) / 100;
  const volts: number[] = [];
  for (const [port, share] of [
    ["PORT0", 0.2],
    ["PORT1", 0.9],
  ] as const) {
    await dragTo(page, page.getByRole("slider", { name: `${port} threshold` }), share);
    const field = page.getByRole("textbox", { name: `${port} threshold in volts` });
    await expect(field).toHaveValue(/^-?\d(\.\d)?$/);
    volts.push(Number(await field.inputValue()));
  }
  expect(volts[0]).toBeLessThan(-2);
  expect(volts[1]).toBeGreaterThan(3);

  await apply(page).click();
  await expect(bar(page)).toBeHidden();
  const after = (await active(daemon)).config;
  expect(after.pre_trigger_ratio).toBeCloseTo(ratio, 12);
  expect(after.digital_ports.map((port) => port.threshold_v)).toEqual(volts);
  // The time axis starts earlier now, and T1 is still on it.
  await expect.poll(start).toBeLessThan(before);
  const now = Number(await cursor.getAttribute("aria-valuenow"));
  expect(now).toBeGreaterThanOrEqual(await start());
  expect(now).toBeLessThanOrEqual(Number(await cursor.getAttribute("aria-valuemax")));
});

test.describe("on a touch phone", () => {
  test.use({ viewport: { width: 360, height: 800 }, hasTouch: true });

  test("a finger that scrolls the form moves no slider", async ({ page, daemon, browserName }) => {
    test.skip(browserName !== "chromium", "only Chromium sends touch gestures");
    await openManual(page, daemon);
    const cdp = await page.context().newCDPSession(page);
    const touch = (type: "touchStart" | "touchMove" | "touchEnd", x?: number, y?: number) =>
      cdp.send("Input.dispatchTouchEvent", {
        type,
        touchPoints: x === undefined || y === undefined ? [] : [{ x, y }],
      });
    /** From a share of the slider's width, moved by `dx` and `dy`. */
    async function swipe(input: Locator, share: number, dx: number, dy: number): Promise<void> {
      await input.evaluate((element) => element.scrollIntoView({ block: "center" }));
      const box = await input.boundingBox();
      if (box === null) throw new Error("no slider");
      const [x, y] = [box.x + box.width * share, box.y + box.height / 2];
      await touch("touchStart", x, y);
      for (let step = 1; step <= 8; step += 1) {
        await touch("touchMove", x + (dx * step) / 8, y + (dy * step) / 8);
      }
      await touch("touchEnd");
    }

    for (const name of ["Trigger level", "Trigger position", "PORT0 threshold"]) {
      const input = page.getByRole("slider", { name });
      const before = await input.inputValue();
      await swipe(input, 0.15, 10, -80);
      await expect(input).toHaveValue(before);
      await expect(bar(page)).toBeHidden();
      // Sideways it is a drag, also from the same place.
      await swipe(input, 0.15, 60, 0);
      await expect(input).not.toHaveValue(before);
      await bar(page).getByRole("button", { name: "Discard" }).click();
    }
  });
});

test("a refused number is not applied from another tab", async ({ page, daemon }) => {
  await openManual(page, daemon);
  await level(page).click();
  await level(page).press("ControlOrMeta+a");
  await page.keyboard.type("15");
  await expect(level(page)).toHaveAttribute("aria-invalid", "true");
  await page.getByRole("tab", { name: "Captures" }).click();
  await expect(apply(page)).toBeDisabled();
  await expect(bar(page)).toContainText("Correct “Trigger level” first. Between −2 V and 2 V.");
  await page.getByRole("tab", { name: "HW Config" }).click();
  await expect(level(page)).toHaveValue("15");
  await range(page).selectOption("20000");
  await expectLevel(page, 15);
  await apply(page).click();
  await expect(bar(page)).toBeHidden();
  expect((await active(daemon)).config.trigger.threshold_v).toBe(15);
});

test("a time that is too long is explained in the field", async ({ page, daemon }) => {
  await openManual(page, daemon);
  const time = page.getByRole("textbox", { name: "Trigger by itself after" });
  await time.fill("90000");
  await expect(time).toHaveAccessibleDescription("Between 0 and 60000.");
  await expect(apply(page)).toBeDisabled();
  await time.fill("60000");
  await apply(page).click();
  await expect(bar(page)).toBeHidden();
  expect((await active(daemon)).config.trigger.auto_trigger_ms).toBe(60000);
});

test("two faults at once are named before and after Apply", async ({ page, daemon }) => {
  await openManual(page, daemon);
  await page.getByRole("combobox", { name: "Sample rate" }).selectOption("1000000000");
  await page.getByRole("combobox", { name: "Resolution" }).selectOption("16");
  const sentence = "The oscilloscope does not take this combination of settings.";
  await expect(bar(page)).toContainText(sentence);
  await apply(page).click();
  await expect(bar(page)).toContainText(`Not applied. ${sentence}`);
});

test("the marker sets the level for the next capture", async ({ page, daemon }) => {
  await openManual(page, daemon);
  await topButton(page, "Single").click();
  await page.waitForURL(/\/captures\//);
  await expect(marker(page)).toHaveAccessibleName("Trigger marker for the next capture");
  await marker(page).press("ArrowUp");
  await expect(level(page)).not.toHaveValue("0");
  await bar(page).getByRole("button", { name: "Discard" }).click();
  await page.getByRole("group", { name: "Control" }).getByText("Observe").click();
  await expect(marker(page)).toBeHidden();
});

test("changes of others arrive under the edits, also after Manual was lost", async ({
  page,
  daemon,
}) => {
  await openManual(page, daemon);
  await range(page).selectOption("5000");
  await release(daemon);
  await expect(bar(page)).toContainText("You no longer have Manual control.");
  await expect(apply(page)).toBeDisabled();
  await expect(range(page)).toBeDisabled();
  const samples = page.getByRole("textbox", { name: "Samples" });
  const { config } = await active(daemon);
  await daemon.api("PUT", "/api/v1/config", { config: { ...config, num_samples: 2000 } });
  await expect(samples).toHaveValue("2000");
  await expect(range(page)).toHaveValue("5000");
  await page.getByRole("button", { name: "Switch to Manual" }).click();
  await expect(bar(page)).toContainText("The settings changed meanwhile. Your changes are kept.");
  await apply(page).click();
  await expect(bar(page)).toBeHidden();
  const after = (await active(daemon)).config;
  expect([after.num_samples, after.channels[0]?.range_mv]).toEqual([2000, 5000]);
});

test("a bad combination is shown before Apply", async ({ page, daemon }) => {
  await openManual(page, daemon);
  const rate = page.getByRole("combobox", { name: "Sample rate" });
  await rate.selectOption("1000000000");
  await expect(rate).toHaveAttribute("aria-invalid", "true");
  await expect(rate).toHaveAccessibleDescription(/Too fast/);
  await apply(page).click();
  await expect(bar(page)).toContainText("Not applied.");
  await expect(page.locator(".scope-banners")).toBeEmpty();
  await bar(page).getByRole("button", { name: "Discard" }).click();
  await expect(rate).toHaveValue(String(initial.sample_rate_hz));
});

test("every control of the form is reached by keyboard", async ({ page, daemon }) => {
  await openManual(page, daemon);
  const panel = page.getByRole("tabpanel");
  const expected = await panel.locator("input:enabled, select:enabled, button:enabled").count();
  await page.getByRole("tab", { name: "HW Config" }).focus();
  const reached = new Set<string>();
  for (let step = 0; step < expected + 5; step += 1) {
    await page.keyboard.press("Tab");
    const id = await page.evaluate(() => {
      const element = document.activeElement as HTMLElement;
      if (!element.matches('[role="tabpanel"] :is(input, select, button)')) return null;
      element.dataset["reached"] ??= String(Math.random());
      const style = getComputedStyle(element);
      return style.outlineStyle === "none" ? "no visible focus" : element.dataset["reached"];
    });
    if (id !== null) reached.add(id);
  }
  expect(reached.has("no visible focus")).toBe(false);
  expect(reached.size).toBe(expected);

  // Enter applies, and the focus stays in the field.
  const samples = page.getByRole("textbox", { name: "Samples" });
  await samples.fill("2000");
  await samples.press("Enter");
  await expect(bar(page)).toBeHidden();
  await expect(samples).toBeFocused();
  expect((await active(daemon)).config.num_samples).toBe(2000);
});

/** How much wider than its box anything in the workspace is. */
const overflow = (page: Page): Promise<number> =>
  page.evaluate(() =>
    Math.max(
      ...[
        document.documentElement,
        ...document.querySelectorAll(".scope-inspector, [role=tabpanel] > div, .scope-unsaved"),
      ].map((element) => element.scrollWidth - element.clientWidth),
    ),
  );

for (const [name, width, height, deviceScaleFactor] of [
  ["a phone of 320 px", 320, 640, 1],
  ["200 % zoom", 640, 400, 2],
] as const) {
  test.describe(name, () => {
    test.use({ viewport: { width, height }, deviceScaleFactor });

    test("has no sideways scrolling in the form", async ({ page, daemon }) => {
      await page.goto(daemon.url);
      await topButton(page, "Run").click();
      if (height === 400) {
        await page.getByRole("button", { name: "Inspector", exact: true }).click();
      }
      await page.getByRole("button", { name: "Switch to Manual" }).click();
      await range(page).selectOption("5000");
      await page.getByRole("combobox", { name: "Sample rate" }).selectOption("1000000000");
      await expect(page.getByText("Too fast")).toBeAttached();
      expect(await overflow(page)).toBe(0);
    });
  });
}
