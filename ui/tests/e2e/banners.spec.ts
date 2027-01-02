import type { Page } from "@playwright/test";
import { appPage, topButton } from "./support/app_plot_page";
import { expect, test } from "./support/app_test";
import { showOneBanner, showSettingsBanner } from "./support/banners";

/** Banners stand above the plot, and only the plot gives way to them (blueprint section 2). */

test("a banner that appears while Single is pressed does not take the press", async ({
  page,
  daemon,
}) => {
  await appPage(daemon).openLive(page);
  await expect(page.getByText("Restart needed.")).toHaveCount(0);
  await topButton(page, "Single").hover();
  await page.mouse.down();
  await showOneBanner(page, daemon);
  await page.mouse.up();
  await page.waitForURL(/\/captures\//);
});

/** Where everything is that a banner must not move. */
const places = (page: Page): Promise<Record<string, string>> =>
  page.evaluate(() => {
    const found: Record<string, string> = {};
    const zones = [
      "header",
      '[aria-label="Readings"]',
      '[aria-label="View"]',
      ".scope-seam",
      '[aria-label="Inspector"]',
      '[aria-label="Unsaved changes"]',
    ];
    for (const zone of zones) {
      const element = document.querySelector(zone);
      if (element === null) continue;
      const parts = [element, ...element.querySelectorAll("button, input, select")];
      parts.forEach((part, index) => {
        const { x, y, width, height } = part.getBoundingClientRect();
        found[`${zone} ${index}`] = [x, y, width, height].map(Math.round).join(" ");
      });
    }
    return found;
  });

/** What is wrong with the banners themselves, in words. */
const bannerFaults = (page: Page): Promise<string[]> =>
  page.evaluate(() => {
    const found: string[] = [];
    const box = (selector: string) => document.querySelector(selector)?.getBoundingClientRect();
    const banners = box(".scope-banners") as DOMRect;
    const plot = box('[aria-label="Waveform"]') as DOMRect;
    const readings = box('[aria-label="Readings"]');
    const phone = document.querySelector(".scope-workspace")?.getAttribute("data-class") === "4";
    const above = phone || readings === undefined ? box("header") : readings;
    if (banners.top < (above as DOMRect).bottom - 0.5) found.push("not below what is above");
    if (banners.bottom > plot.top + 0.5) found.push("not above the plot");
    if (banners.height < 40) found.push(`only ${banners.height} px high`);
    const drawer = box('[aria-label="Inspector"]');
    if (document.querySelector("[data-drawer-open]")) {
      // A narrow window has no room for both: the drawer covers the banners, as wide as before.
      if (window.innerWidth < 640) {
        if (banners.width < window.innerWidth - 1) found.push(`only ${banners.width} px wide`);
        return found;
      }
      if (banners.right > (drawer?.left ?? 0) + 0.5) found.push("under the drawer");
    }
    // Also in a banner that has to scroll, its button is in sight without scrolling.
    const button = document.querySelector('.scope-banners [aria-label="Dismiss"]') as HTMLElement;
    const { x, y, width, height } = button.getBoundingClientRect();
    for (const atY of [y + 2, y + height - 2]) {
      if (!button.contains(document.elementFromPoint(x + width / 2, atY))) {
        found.push("button of the banner cut off");
        break;
      }
    }
    // The pill of the readings takes no press that is meant for a banner, and gets its own.
    const pill = document.querySelector('[aria-label$=" readings"]');
    if (pill !== null) {
      const { left, right } = pill.getBoundingClientRect();
      for (let x = left - 8; x < right + 8; x += 8) {
        for (let y = banners.top + 1; y < banners.top + 24; y += 2) {
          if (document.elementFromPoint(x, y) === pill) found.push(`pill over banner at ${x} ${y}`);
        }
      }
      const { top, height } = pill.getBoundingClientRect();
      const hit = document.elementFromPoint((left + right) / 2, top + height / 2);
      if (!pill.contains(hit)) found.push("pill covered");
    }
    return found;
  });

const SIZES = [
  ["1", 1600, 900],
  ["2", 1280, 720],
  ["3a", 900, 640],
  ["3b", 640, 900],
  ["3b", 1080, 1920],
  ["4", 360, 800],
  ["4", 320, 640],
  ["5", 800, 480],
  ["5", 640, 360],
  ["5", 568, 320],
  ["5", 480, 320],
] as const;

/**
 * Too small for the plot's least height and a banner: the zone above the inspector scrolls, and
 * with it the readings and the view bar.
 */
const SCROLLS = "320 x 640";

test("banners move nothing but the plot, in every display class", async ({ page, daemon }) => {
  test.slow();
  await appPage(daemon).openLive(page);
  await page.getByRole("button", { name: "Switch to Manual" }).click();
  // So that the row with Discard and Apply is there as well.
  await page.getByRole("combobox", { name: "Channel A range" }).selectOption("5000");
  const bar = page.getByRole("region", { name: "Unsaved changes" });
  await expect(bar).toBeVisible();

  const drawerButton = page.getByRole("button", { name: "Inspector", exact: true });
  const states: { name: string; prepare: () => Promise<void> }[] = [];
  for (const [displayClass, width, height] of SIZES) {
    const resize = async (): Promise<void> => {
      await page.setViewportSize({ width, height });
      await expect(page.locator(".scope-workspace")).toHaveAttribute("data-class", displayClass);
    };
    const drawer = displayClass === "3a" || displayClass === "5";
    const open = async (wanted: boolean): Promise<void> => {
      if (drawer && (await drawerButton.getAttribute("aria-expanded")) !== String(wanted)) {
        await (wanted
          ? drawerButton
          : page.getByRole("button", { name: "Close inspector" })
        ).click();
      }
    };
    const name = `${width} x ${height}`;
    states.push({ name, prepare: () => resize().then(() => open(false)) });
    if (drawer) states.push({ name: `${name}, drawer`, prepare: () => open(true) });
    const toggle = page.getByRole("button", { name: /^(Hide|Show) readings$/ });
    if (displayClass === "2" || displayClass === "3b") {
      states.push({ name: `${name}, readings hidden`, prepare: () => toggle.click() });
      states.push({ name: `${name}, readings shown`, prepare: () => toggle.click() });
    }
  }

  /** Two display frames, then until nothing moves any more: the stacked inspector follows late. */
  const settled = async (): Promise<Record<string, string>> => {
    let before = "";
    await expect
      .poll(
        async () => {
          const last = before;
          before = JSON.stringify(await places(page));
          return before === last;
        },
        { intervals: [80] },
      )
      .toBe(true);
    return JSON.parse(before);
  };

  const without: Record<string, string>[] = [];
  for (const state of states) {
    await state.prepare();
    without.push(await settled());
  }
  const problems: string[] = [];
  /** Goes through the states again and compares them with the ones without a banner. */
  const compare = async (count: string): Promise<void> => {
    for (const [index, state] of states.entries()) {
      await state.prepare();
      const now = await settled();
      const scrolls = state.name === SCROLLS;
      const moved = Object.entries(without[index] ?? {}).filter(
        ([part, at]) => now[part] !== at && !(scrolls && /"(Readings|View)"/.test(part)),
      );
      if (scrolls) {
        const view = page.getByRole("region", { name: "View" });
        await view.scrollIntoViewIfNeeded();
        await expect(view).toBeInViewport({ ratio: 1 });
        await page.locator("main").evaluate((main) => main.scrollTo(0, 0));
      }
      const found = [
        ...moved.slice(0, 3).map(([part, at]) => `${part} moved from ${at} to ${now[part]}`),
        ...(await bannerFaults(page)),
      ];
      problems.push(...found.map((fault) => `${state.name}, ${count}: ${fault}`));
    }
  };
  await page.setViewportSize({ width: 1600, height: 900 });
  await showOneBanner(page, daemon);
  await compare("one banner");
  await page.setViewportSize({ width: 1600, height: 900 });
  const restore = await showSettingsBanner(page, daemon, ["colour", "zoom_steps"]);
  try {
    await compare("two banners");
  } finally {
    await restore();
    await page.setViewportSize({ width: 1600, height: 900 });
    await bar.getByRole("button", { name: "Discard" }).click();
    await page.locator("header").getByRole("button", { name: "Observe" }).click();
  }
  expect(problems).toEqual([]);
});

test("on a phone the others open and fold, also by keyboard, and above the full-screen plot", async ({
  page,
  daemon,
}) => {
  await page.setViewportSize({ width: 360, height: 800 });
  await appPage(daemon).openLive(page);
  await showOneBanner(page, daemon);
  let restore = await showSettingsBanner(page, daemon, ["colour"]);
  const banners = page.locator(".scope-banners");
  const more = banners.getByRole("button", { name: "1 more" });
  const fewer = banners.getByRole("button", { name: "Show fewer" });

  // The button moves to another banner, and the focus with it.
  await more.focus();
  await page.keyboard.press("Enter");
  await expect(fewer).toBeFocused();
  await expect(page.getByText("Some display settings were not used.")).toBeVisible();
  await page.keyboard.press("Enter");
  await expect(more).toBeFocused();
  await more.click();
  await expect(fewer).toBeFocused();

  // Fewer than the limit again: the next flood starts folded.
  await restore();
  await expect(fewer).toHaveCount(0);
  restore = await showSettingsBanner(page, daemon, ["colour"]);
  try {
    await expect(more).toBeVisible();
    await page.getByRole("button", { name: "Fill the screen with the waveform" }).click();
    await more.click();
    await expect(fewer).toBeVisible();
    const above = await banners.boundingBox();
    const plot = await page.getByRole("region", { name: "Waveform" }).boundingBox();
    expect(above?.height ?? 0).toBeGreaterThan(40);
    expect((above?.y ?? 0) + (above?.height ?? 0)).toBeLessThanOrEqual((plot?.y ?? 0) + 0.5);
    expect(plot?.height ?? 0).toBeGreaterThanOrEqual(122);
  } finally {
    await restore();
  }
});

test("on the smallest phone a long word in a title stays clear of the buttons", async ({
  page,
  daemon,
}) => {
  await appPage(daemon).openLive(page);
  await page.setViewportSize({ width: 320, height: 640 });
  await daemon.api("POST", "/api/v1/hardware/release", { holder_id: "test" });
  const restore = await showSettingsBanner(page, daemon, ["colour"]);
  try {
    const banners = page.locator(".scope-banners");
    await banners.getByRole("button", { name: "1 more" }).click();
    await expect(banners.getByRole("button", { name: "Show fewer" })).toBeVisible();
    // The simulator cannot lose its oscilloscope, so the title of that banner is put in by hand.
    await banners
      .locator("strong")
      .first()
      .evaluate((title) => {
        title.textContent = "Oscilloscope not ready.";
      });
    expect(await hiddenButtons(page)).toEqual([]);
  } finally {
    await restore();
    await daemon.api("POST", "/api/v1/hardware/acquire", { holder_id: "test" });
  }
});

/** What hides a part of the first banner's buttons, in words. */
const hiddenButtons = (page: Page): Promise<string[]> =>
  page.evaluate(() => {
    const found: string[] = [];
    const banner = document.querySelector(".scope-banners [data-list] > *");
    const buttons = [...(banner?.querySelectorAll("button") ?? [])].filter(
      (button) => button.closest("details") === null,
    );
    if (buttons.length === 0) found.push("no button");
    for (const button of buttons) {
      const name = button.getAttribute("aria-label") ?? button.textContent;
      const box = button.getBoundingClientRect();
      let [top, bottom, left, right] = [0, window.innerHeight, 0, window.innerWidth];
      for (let part = button.parentElement; part; part = part.parentElement) {
        if (getComputedStyle(part).overflowY === "visible") continue;
        const clip = part.getBoundingClientRect();
        [top, bottom] = [Math.max(top, clip.top), Math.min(bottom, clip.bottom)];
        [left, right] = [Math.max(left, clip.left), Math.min(right, clip.right)];
      }
      if (box.top < top - 0.5 || box.bottom > bottom + 0.5) found.push(`${name} cut in height`);
      if (box.left < left - 0.5 || box.right > right + 0.5) found.push(`${name} cut in width`);
      // Nothing lies over it either.
      for (const y of [box.top + 2, box.bottom - 2]) {
        if (!button.contains(document.elementFromPoint(box.x + box.width / 2, y))) {
          found.push(`${name} covered`);
          break;
        }
      }
      // The text beside it, which would not take the press, does not run into it.
      const title = document.createRange();
      title.selectNodeContents(banner?.querySelector("strong") as Element);
      if (title.getBoundingClientRect().right > box.left) found.push(`${name} under the title`);
    }
    return found;
  });

const PHONES = [
  [320, 640],
  [360, 640],
  [360, 740],
  [390, 844],
  [430, 932],
] as const;

test("on an upright phone the buttons of the first banner are whole", async ({ page, daemon }) => {
  await appPage(daemon).openLive(page);
  await daemon.api("POST", "/api/v1/hardware/release", { holder_id: "test" });
  let restore = async (): Promise<void> => {};
  try {
    const banners = page.locator(".scope-banners");
    await expect(banners.getByRole("button", { name: "Acquire USB" })).toBeVisible();
    const faults: string[] = [];
    const check = async (state: string): Promise<void> => {
      for (const [width, height] of PHONES) {
        await page.setViewportSize({ width, height });
        await banners.evaluate((region) => region.scrollTo(0, 0));
        const found = await hiddenButtons(page);
        faults.push(...found.map((fault) => `${width} x ${height}, ${state}: ${fault}`));
        // More text than fits is marked.
        const marked = () =>
          banners.evaluate(
            (region) =>
              region.scrollHeight - region.clientHeight <= 1 ||
              region.hasAttribute("data-more-below"),
          );
        await expect.poll(marked, { message: `${width} x ${height}, ${state}` }).toBe(true);
      }
    };
    await check("one banner");
    restore = await showSettingsBanner(page, daemon, ["colour", "zoom_steps"]);
    await daemon.needRestart();
    await expect(banners.getByRole("button", { name: "2 more" })).toBeVisible();
    await check("three banners");
    for (const [width, height] of PHONES) {
      await page.setViewportSize({ width, height });
      const rows = () => banners.evaluate((region) => region.clientHeight);
      const folded = await rows();
      await banners.getByRole("button", { name: "2 more" }).click();
      // The next banner comes into view, not only a word on the button.
      const message = `${width} x ${height}, open`;
      await expect.poll(rows, { message }).toBeGreaterThan(folded + 44);
      await expect(banners.getByRole("button", { name: "Show fewer" })).toBeFocused();
      // The top of the list is in view, with the button that folds it again.
      const scrolled = await banners.evaluate((region) => region.scrollTop);
      if (scrolled > 0) faults.push(`${width} x ${height}, open: scrolled by ${scrolled} px`);
      const found = await hiddenButtons(page);
      faults.push(...found.map((fault) => `${width} x ${height}, open: ${fault}`));
      await banners.getByRole("button", { name: "Show fewer" }).click();
    }
    expect(faults).toEqual([]);
  } finally {
    await restore();
    await daemon.api("POST", "/api/v1/hardware/acquire", { holder_id: "test" });
  }
});
