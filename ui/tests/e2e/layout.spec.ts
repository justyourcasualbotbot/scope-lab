import type { Page } from "@playwright/test";
import { appPage } from "./support/app_plot_page";
import { expect, test } from "./support/app_test";
import { showOneBanner } from "./support/banners";

/** Blueprint section 2: the smallest and the largest size of every display class. */
const SIZES = [
  ["1", 1600, 900],
  ["1", 2560, 1080],
  ["2", 1280, 720],
  ["2", 1599, 900],
  ["3a", 900, 640],
  ["3a", 1279, 800],
  ["3b", 640, 900],
  ["3b", 899, 900],
  ["3b", 1080, 1920],
  ["4", 360, 800],
  ["4", 639, 900],
  ["4", 320, 640],
  ["5", 800, 480],
  ["5", 1280, 500],
] as const;

/** What a browser writes itself when a request or a socket fails. */
const FAILED_REQUEST = /Failed to load resource|WebSocket connection to|establish a connection/;

const CONTROLS = "button, input, select, textarea, summary, a[href]";

const TOP = ["Run|Stop", "Single", "Observe", "Manual"];
const FILTERS = ["MSO", "Analog", "Digital"];
const VIEW = ["Full", "Agent view", "T1 T2", "V1 V2", "Zoom out", "Zoom in", "Fit"];
const WIDE = [
  ...TOP,
  ...FILTERS,
  ...VIEW,
  "Release USB",
  "Commands",
  "Light or dark theme",
  "Copy",
];
const SEAM = ["Resize inspector", "Hide inspector"];
const MENU = ["Release USB", "Light or dark theme", "Commands", "Copy readings"];
const TABS = ["HW Config", "Measure", "Captures", "Agent Log", "JSON"];

/** What each display class must offer: on the page, or in the `…` menu. */
const REQUIRED = {
  "1": { page: [...WIDE, ...SEAM], menu: [] },
  "2": { page: [...WIDE, ...SEAM], menu: [] },
  "3a": { page: [...WIDE, "Inspector"], menu: [] },
  "3b": { page: [...WIDE, ...SEAM], menu: [] },
  "4": {
    page: [...TOP, ...FILTERS, ...VIEW, "More", "Fill the screen with the waveform", ...SEAM],
    menu: MENU,
  },
  // Held sideways there is no view bar. The signal filters are on the page only where it is wide.
  "5": {
    page: [...TOP, "More", "Inspector"],
    menu: [
      ...MENU,
      ...["Show MSO", "Show Analog", "Show Digital", "Switch to Manual"],
      ...["Zoom in", "Zoom out", "Fit the whole capture"],
      ...["Cursors T1 T2", "Cursors V1 V2", "Agent view"],
    ],
  },
} as const;

/** Those of `names` that no control on screen has, or only one that is covered. */
const unusable = (page: Page, names: readonly string[]): Promise<string[]> =>
  page.evaluate((wanted) => {
    const usable = (control: HTMLElement): boolean => {
      if (!control.checkVisibility({ visibilityProperty: true, opacityProperty: true })) {
        return false;
      }
      // The row of tabs scrolls sideways where it is narrow.
      if (control.role === "tab") control.scrollIntoView({ block: "nearest", inline: "nearest" });
      const box = control.getBoundingClientRect();
      // The pill lies over the middle of the resize line.
      const line = control.role === "separator";
      const x = box.left + box.width / (line && box.width > box.height ? 4 : 2);
      const y = box.top + box.height / (line && box.height > box.width ? 4 : 2);
      return control.contains(document.elementFromPoint(x, y));
    };
    const controls = [
      ...document.querySelectorAll<HTMLElement>("button, [role=tab], [role=separator]"),
    ];
    return wanted.filter((name) => {
      const labels = name.split("|");
      return !controls.some((control) => {
        const label = control.getAttribute("aria-label") ?? control.textContent?.trim() ?? "";
        // Manual shows the countdown behind its name.
        const named = labels.includes(label) || (name === "Manual" && label.startsWith(name));
        return named && usable(control);
      });
    });
  }, names);

/** Whether the plot itself is what lies in its middle. */
const plotCovered = (page: Page): Promise<boolean> =>
  page.evaluate(() => {
    const plot = document.querySelector("[data-scope-plot]") as HTMLElement;
    const box = plot.getBoundingClientRect();
    const hit = document.elementFromPoint(box.left + box.width / 2, box.top + box.height / 2);
    return !plot.contains(hit);
  });

/**
 * What is wrong with the layout on screen, in words. `controls` limits what must be usable: an
 * open drawer covers the plot and what is below it.
 */
const faults = (page: Page, controls: string): Promise<string[]> =>
  page.evaluate((scope) => {
    const found: string[] = [];
    const workspace = document.querySelector(".scope-workspace") as HTMLElement;
    for (const element of [document.documentElement, workspace]) {
      const extra = element.scrollWidth - element.clientWidth;
      if (extra > 0) found.push(`${extra} px wider than the window`);
    }
    // Not what is inside closed details, such as the Copy button of a banner.
    const onScreen = [...document.querySelectorAll<HTMLElement>(scope)].filter((control) =>
      control.checkVisibility({ visibilityProperty: true }),
    );
    const nameOf = (control: HTMLElement): string =>
      control.getAttribute("aria-label") ??
      (control.textContent || control.closest("label")?.textContent || control.tagName);
    /** Whether a part of a scrolling area around the control hides it. */
    const scrolledOut = (control: HTMLElement, box: DOMRect): boolean => {
      for (let area = control.parentElement; area !== null; area = area.parentElement) {
        const style = getComputedStyle(area);
        if (/auto|scroll/.test(`${style.overflowX} ${style.overflowY}`)) {
          const view = area.getBoundingClientRect();
          const cut = Math.max(
            view.left - box.left,
            box.right - view.right,
            view.top - box.top,
            box.bottom - view.bottom,
          );
          if (cut > 1) return true;
        }
      }
      return false;
    };
    for (const control of onScreen) {
      let box = control.getBoundingClientRect();
      if (box.width === 0) continue;
      let x = box.left + box.width / 2;
      let y = box.top + box.height / 2;
      const scrolled = scrolledOut(control, box);
      if (scrolled) {
        // It has to be possible to scroll it into its area.
        control.scrollIntoView({ block: "center", inline: "center" });
        box = control.getBoundingClientRect();
        x = box.left + box.width / 2;
        y = box.top + box.height / 2;
      }
      // A tab has to work up to its top edge too: the seam's pill lies right above the tabs.
      const heights = control.role === "tab" ? [y, box.top + 1] : [y];
      const reached = (h: number): boolean => {
        const hit = document.elementFromPoint(x, h);
        return control.contains(hit) || (control.closest("label")?.contains(hit) ?? false);
      };
      if (!heights.every(reached)) found.push(`"${nameOf(control)}" cannot be used`);
      if (scrolled) {
        for (let area = control.parentElement; area !== null; area = area.parentElement) {
          area.scrollTo(0, 0);
        }
      }
    }
    for (const panel of document.querySelectorAll("[role=tabpanel], [data-tab-body]")) {
      const extra = panel.scrollWidth - panel.clientWidth;
      if (panel.checkVisibility() && extra > 0) found.push(`panel ${extra} px wider than its box`);
    }
    // Phones get large controls by their size alone, without a touch screen.
    const phone = /[45]/.test(workspace.dataset["class"] ?? "");
    const buttons = onScreen.filter((control) => control.tagName === "BUTTON");
    for (const button of phone ? buttons : []) {
      const { width, height } = button.getBoundingClientRect();
      const name = button.getAttribute("aria-label") ?? button.textContent ?? "";
      // The pills are small on purpose, with a larger area around them: see `smoke.spec.ts`.
      const pill = /^(Hide|Show) (inspector|readings)$/.test(name);
      if (width > 0 && !pill && (width < 44 || height < 44)) {
        found.push(`"${name}" is only ${width} x ${height} px`);
      }
    }
    const sizeOf = (selector: string) => document.querySelector(selector)?.getBoundingClientRect();
    // The smallest screens with a banner still have to show some of the signal and the panel.
    const plot = sizeOf('[aria-label="Waveform"]');
    if (plot === undefined || plot.width < innerWidth / 2 - 8 || plot.height < 120) {
      found.push(`plot of ${plot?.width} x ${plot?.height} px`);
    }
    const inspector = sizeOf('[aria-label="Inspector"]');
    if (inspector !== undefined && inspector.width > 0) {
      const { width, height } = inspector;
      if (width < Math.min(320, innerWidth) || height < 160 || width > innerWidth) {
        found.push(`inspector of ${width} x ${height} px`);
      }
    }
    return found;
  }, controls);

/** Two display frames, so that the plot has followed. */
const settled = (page: Page): Promise<unknown> =>
  page.evaluate(
    () => new Promise((done) => requestAnimationFrame(() => requestAnimationFrame(done))),
  );

async function resize(page: Page, displayClass: string, width: number, height: number) {
  await page.setViewportSize({ width, height });
  await expect(page.locator(".scope-workspace")).toHaveAttribute("data-class", displayClass);
  await settled(page);
}

/** Does nothing where the inspector is not a drawer. */
async function setDrawer(page: Page, open: boolean): Promise<void> {
  const opener = page.getByRole("button", { name: "Inspector", exact: true });
  if ((await opener.count()) === 0) return;
  if ((await opener.getAttribute("aria-expanded")) !== String(open)) await opener.click();
  await expect(opener).toHaveAttribute("aria-expanded", String(open));
}

for (const route of ["/", "/captures/:id"]) {
  test(`every size can be used on ${route}, also after resizing into it`, async ({
    page,
    daemon,
  }) => {
    test.slow();
    const errors: string[] = [];
    page.on("pageerror", (error) => errors.push(String(error)));
    page.on("console", (message) => {
      if (message.type() === "error" && !FAILED_REQUEST.test(message.text())) {
        errors.push(message.text());
      }
    });
    await page.setViewportSize({ width: 1600, height: 900 });
    if (route === "/") await appPage(daemon).openLive(page);
    else await appPage(daemon).openCapture(page);
    // A banner takes height from the plot, so every size is checked with one.
    await showOneBanner(page, daemon);
    const button = (name: string) => page.getByRole("button", { name, exact: true });
    const problems: string[] = [];

    for (const [displayClass, width, height] of SIZES) {
      const size = `class ${displayClass}, ${width} x ${height}`;
      await resize(page, displayClass, width, height);
      const report = (state: string, found: string[]): void => {
        problems.push(...found.map((fault) => `${size}${state}: ${fault}`));
      };
      const check = async (state: string, controls = CONTROLS): Promise<void> => {
        report(state, await faults(page, controls));
      };
      const required = REQUIRED[displayClass];
      await check("");
      report(", missing or covered", await unusable(page, required.page));
      if (await plotCovered(page)) report("", ["the plot is covered"]);
      if (displayClass !== "5") {
        const chips = page.getByRole("region", { name: "Readings" }).getByRole("listitem");
        await expect(chips, size).toHaveCount(4);
        for (const chip of await chips.all()) await expect(chip, size).toBeInViewport();
      }
      if (required.menu.length > 0) {
        await button("More").click({ timeout: 2000 });
        await check(", menu open", '[role="menu"] button');
        const items = await page.locator('[role="menu"] button').allTextContents();
        const missing = required.menu.filter(
          (name) => !items.some((item) => item.startsWith(name)),
        );
        report(", not in the menu", missing);
        await button("More").click();
      }
      if (displayClass === "3a" || displayClass === "5") {
        await button("Inspector").click({ timeout: 2000 });
        // The drawer starts below the top bar, which stays usable.
        const inDrawer = `header button, :is([aria-label="Inspector"]) :is(${CONTROLS})`;
        await check(", drawer open", inDrawer);
        report(", drawer open, missing or covered", await unusable(page, TABS));
        await button("Close inspector").click();
      } else if (problems.length === 0) {
        report(", missing or covered", await unusable(page, TABS));
        // Hidden and shown again: the button for that must be reachable both ways.
        await button("Hide inspector").click({ timeout: 2000 });
        await check(", inspector hidden");
        if (await plotCovered(page)) report(", inspector hidden", ["the plot is covered"]);
        await button("Show inspector").click({ timeout: 2000 });
      }
    }

    expect(problems).toEqual([]);
    expect(errors).toEqual([]);
  });
}

test("every tab of the inspector fits its box", async ({ page, daemon }) => {
  test.slow();
  await appPage(daemon).openCapture(page);
  // Something for every tab: a result, a list entry, and a line of an agent.
  await daemon.api("POST", "/api/v1/capture", {});
  await page.getByRole("tab", { name: "Measure" }).click();
  await page.getByTestId("measure-run").click();
  await expect(page.getByTestId("measure-result")).toBeVisible();
  const problems: string[] = [];
  for (const [displayClass, width, height] of [
    ["2", 1280, 720],
    ["3a", 900, 640],
    ["4", 320, 640],
  ] as const) {
    await resize(page, displayClass, width, height);
    // The drawer opens by itself when the focus was in the inspector.
    const opener = page.getByRole("button", { name: "Inspector", exact: true });
    if (displayClass === "3a" && (await opener.getAttribute("aria-expanded")) === "false") {
      await opener.click();
    }
    for (const name of TABS) {
      await page.getByRole("tab", { name }).click();
      await settled(page);
      const found = await faults(page, `[aria-label="Inspector"] :is(${CONTROLS})`);
      problems.push(...found.map((fault) => `${name}, ${width} x ${height}: ${fault}`));
    }
  }
  expect(problems).toEqual([]);
});

/** Tabs that are not wholly inside their row, or not what a press at their place reaches. */
const hiddenTabs = (page: Page): Promise<string[]> =>
  page.getByRole("tablist", { name: "Inspector" }).evaluate((list) => {
    const row = list.getBoundingClientRect();
    return [...list.querySelectorAll<HTMLElement>("[role=tab]")].flatMap((tab) => {
      const box = tab.getBoundingClientRect();
      const inside = box.left >= row.left - 0.5 && box.right <= row.right + 0.5;
      const reached = [box.left + 2, box.left + box.width / 2, box.right - 2].every((x) =>
        tab.contains(document.elementFromPoint(x, box.top + box.height / 2)),
      );
      return inside &&
        reached &&
        box.height >= (document.documentElement.dataset["touch"] === "true" ? 44 : 0)
        ? []
        : [
            `${tab.textContent}: ${Math.round(box.left)} to ${Math.round(box.right)} of ${row.right}`,
          ];
    });
  });

/** How much of the row of tabs is still free behind the last one. */
const spareRoom = (page: Page): Promise<number> =>
  page.getByRole("tablist", { name: "Inspector" }).evaluate((list) => {
    const tabs = [...list.querySelectorAll("[role=tab]")];
    const end = (tabs.at(-1) as Element).getBoundingClientRect().right;
    return (
      list.getBoundingClientRect().right - end - parseFloat(getComputedStyle(list).paddingRight)
    );
  });

test("all five tabs of the inspector are in sight", async ({ page, daemon }) => {
  await appPage(daemon).openCapture(page);
  const problems: string[] = [];
  for (const [displayClass, width, height] of [
    ["1", 1600, 900],
    ["3a", 900, 640],
    ["3a", 1279, 800],
    ["5", 800, 480],
    ["5", 1280, 500],
    ["4", 360, 800],
    ["4", 320, 640],
  ] as const) {
    await resize(page, displayClass, width, height);
    const drawer = displayClass === "3a" || displayClass === "5";
    const opener = page.getByRole("button", { name: "Inspector", exact: true });
    if (drawer && (await opener.getAttribute("aria-expanded")) === "false") await opener.click();
    // The side inspector at its narrowest.
    if (displayClass === "1") {
      await page.getByRole("separator", { name: "Resize inspector" }).press("Home");
      await settled(page);
    }
    // The chosen tab is bold, and so a little wider.
    for (const name of TABS) {
      await page.getByRole("tab", { name }).click();
      const found = await hiddenTabs(page);
      const spare = drawer ? await spareRoom(page) : 8;
      if (spare < 8) found.push(`only ${spare} px to spare`);
      problems.push(...found.map((fault) => `${width} x ${height}, ${name} chosen: ${fault}`));
    }
  }
  expect(problems).toEqual([]);
});

test("a message never lies over Discard and Apply", async ({ page, daemon }) => {
  await appPage(daemon).openLive(page);
  const bar = page.getByRole("region", { name: "Unsaved changes" });
  const toast = page.locator(".scope-toast");
  const button = (name: string) => page.getByRole("button", { name, exact: true });
  await button("Switch to Manual").click();
  await page.getByRole("combobox", { name: "Channel A range" }).selectOption("5000");
  await expect(bar).toBeVisible();
  try {
    for (const [displayClass, width, height, drawer] of [
      ["1", 1600, 900, false],
      ["3a", 900, 640, false],
      ["3a", 900, 640, true],
      ["4", 360, 800, false],
    ] as const) {
      await resize(page, displayClass, width, height);
      await setDrawer(page, drawer);
      // Any message will do; this one can be had while there are unsaved changes.
      await page.keyboard.press("Control+k");
      await page.getByRole("combobox", { name: /command/i }).fill("Copy readings");
      await page.keyboard.press("Enter");
      await expect(toast).toBeVisible();
      const [message, row] = [await toast.boundingBox(), await bar.boundingBox()];
      if (message === null || row === null) throw new Error("not on screen");
      expect(message.y + message.height, `${width} x ${height}`).toBeLessThanOrEqual(row.y);
      expect(message.x, `${width} x ${height}`).toBeGreaterThanOrEqual(0);
      await expect(toast).toBeHidden();
      if (drawer) {
        // Discard and Apply are a part of the open drawer, also for Escape.
        await bar.getByRole("button", { name: "Discard" }).focus();
        await page.keyboard.press("Escape");
        await expect(button("Inspector")).toHaveAttribute("aria-expanded", "false");
        await expect(bar).toBeVisible();
      }
    }
  } finally {
    await bar.getByRole("button", { name: "Discard" }).click();
    await button("Observe").click();
  }
});

test("the plot keeps its size when Discard and Apply come and go", async ({ page, daemon }) => {
  await appPage(daemon).openLive(page);
  const bar = page.getByRole("region", { name: "Unsaved changes" });
  const button = (name: string) => page.getByRole("button", { name, exact: true });
  await button("Switch to Manual").click();
  try {
    for (const [displayClass, width, height] of [
      ["1", 1600, 900],
      ["2", 1280, 720],
      ["3a", 960, 900],
      ["3b", 800, 1000],
      ["3b", 640, 900],
      ["4", 360, 800],
      ["4", 360, 640],
      ["4", 320, 560],
      ["5", 800, 480],
    ] as const) {
      await resize(page, displayClass, width, height);
      await setDrawer(page, true);
      const position = page.getByRole("slider", { name: "Trigger position" });
      await position.scrollIntoViewIfNeeded();
      await position.focus();
      // Every height the plot has, also for a single frame. Who keeps no observer loses it.
      const watched = await page.evaluateHandle(() => {
        const heights = new Set<number>();
        const plot = document.querySelector(".scope-plot-box") as Element;
        const note = () => heights.add(plot.getBoundingClientRect().height);
        note();
        const observer = new ResizeObserver(note);
        observer.observe(plot);
        return { heights, observer };
      });
      const before = await position.boundingBox();
      expect(before).not.toBeNull();
      // Away from the applied value and back to it, as when the thumb is dragged across it.
      await page.keyboard.press("ArrowRight");
      await expect(bar).toBeVisible();
      await settled(page);
      const during = await position.boundingBox();
      await page.keyboard.press("ArrowLeft");
      await expect(bar).toBeHidden();
      await settled(page);
      const size = `${width} x ${height}`;
      const heights = await watched.evaluate(({ heights, observer }) => {
        observer.disconnect();
        return [...heights];
      });
      expect.soft(heights, `${size}: heights of the plot`).toHaveLength(1);
      expect.soft(during?.y, `${size}: the slider stays under the pointer`).toBe(before?.y);
    }
  } finally {
    if (await bar.isVisible()) await bar.getByRole("button", { name: "Discard" }).click();
    await button("Observe").click();
  }
});

test("a fade shows that the plot can be scrolled further", async ({ page, daemon }) => {
  await page.setViewportSize({ width: 640, height: 900 });
  await appPage(daemon).openLive(page);
  const signal = page.getByRole("group", { name: "Live signal" });
  const fade = page.locator("[data-plot-more]");
  await expect(fade).toBeVisible();
  // Above the time axis, and a press goes through to the plot.
  const [below, area] = [await fade.boundingBox(), await signal.boundingBox()];
  if (below === null || area === null) throw new Error("not on screen");
  expect(below.y + below.height).toBeLessThanOrEqual(area.y + area.height - 24);
  const [x, y] = [below.x + below.width / 2, below.y + below.height / 2];
  // Also once "Waiting for the signal", which lies over the plot, is gone.
  const reachesPlot = (): Promise<boolean> =>
    signal.evaluate((plot, [atX, atY]) => plot.contains(document.elementFromPoint(atX, atY)), [
      x,
      y,
    ] as const);
  await expect.poll(reachesPlot).toBe(true);

  // More than once: the plot takes its new size a moment later, and then has more to scroll.
  const hiddenAtTheEnd = async (): Promise<boolean> => {
    await signal.evaluate((plot) => {
      plot.scrollTop = plot.scrollHeight;
    });
    return fade.isHidden();
  };
  await expect.poll(hiddenAtTheEnd).toBe(true);
  await signal.evaluate((plot) => {
    plot.scrollTop = 0;
  });
  await expect(fade).toBeVisible();
  // In a zoomed browser sizes are fractions, which the browser rounds when it scrolls.
  for (const height of [250.3, 250.5, 250.8]) {
    await signal.evaluate((plot, pixels) => {
      (plot.parentElement as HTMLElement).style.height = `${pixels}px`;
    }, height);
    await expect.poll(hiddenAtTheEnd, `${height} px`).toBe(true);
  }
  await signal.evaluate((plot) => {
    (plot.parentElement as HTMLElement).style.height = "100%";
  });
  // Everything fits here.
  await page.setViewportSize({ width: 1600, height: 900 });
  await expect(fade).toBeHidden();
});
