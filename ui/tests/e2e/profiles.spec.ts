import type { Locator, Page } from "@playwright/test";
import { topButton } from "./support/app_plot_page";
import { expect, releaseManual, test } from "./support/app_test";
import { contrastFaults } from "./support/contrast";
import type { Daemon } from "./support/daemon";

/** The settings profiles of HW Config on the real product. */

test.use({ viewport: { width: 1400, height: 900 } });

interface Profile {
  name: string;
  config: { channels: { coupling: string; range_mv: number }[] };
}
interface Profiles {
  active: string;
  profiles: Profile[];
}

const stored = async (daemon: Daemon) =>
  (await daemon.api("GET", "/api/v1/settings-profiles")) as Profiles;
const names = async (daemon: Daemon) => (await stored(daemon)).profiles.map(({ name }) => name);

async function onlyDefault(daemon: Daemon): Promise<void> {
  await releaseManual(daemon);
  for (const name of (await names(daemon)).slice(1)) {
    await daemon.api("POST", "/api/v1/settings-profiles/delete", { name });
  }
  await daemon.api("POST", "/api/v1/settings-profiles/use", { name: "Default" });
}

/** The settings that the daemon had before this file; later files expect them. */
let initial: { config: unknown } | undefined;

// One daemon serves every test: each starts without a lock, with Default and nothing else.
test.beforeEach(async ({ daemon }) => {
  initial ??= (await daemon.api("GET", "/api/v1/config")) as { config: unknown };
  await onlyDefault(daemon);
});
test.afterAll(async ({ daemon }) => {
  await onlyDefault(daemon);
  await daemon.api("PUT", "/api/v1/config", { config: initial?.config });
});

const group = (page: Page): Locator => page.getByRole("group", { name: "Profile" });
const list = (page: Page): Locator => page.getByRole("combobox", { name: "Profile", exact: true });
const action = (page: Page, name: string): Locator =>
  group(page).getByRole("button", { name, exact: true });
const coupling = (page: Page): Locator =>
  page.getByRole("combobox", { name: "Channel A coupling" });
const toast = (page: Page): Locator => page.locator(".scope-toast");

async function openManual(page: Page, daemon: Daemon): Promise<void> {
  await page.goto(daemon.url);
  await page.getByRole("button", { name: "Switch to Manual" }).click();
  await expect(coupling(page)).toBeEnabled();
  await expect(list(page)).toHaveValue("Default");
}

async function saveAs(page: Page, name: string): Promise<void> {
  await action(page, "Save as new").click();
  await page.getByRole("textbox", { name: "Name" }).fill(name);
  await page.keyboard.press("Enter");
  await expect(list(page)).toHaveValue(name);
}

test("a saved profile survives a restart of the daemon", async ({ page, daemon }) => {
  await openManual(page, daemon);
  await coupling(page).selectOption("AC");
  await saveAs(page, "Bench");
  await expect(toast(page)).toHaveText("Saved as “Bench”");
  await expect(page.getByRole("region", { name: "Unsaved changes" })).toBeHidden();
  await releaseManual(daemon);
  await daemon.stop();
  await daemon.start();
  expect(await names(daemon)).toEqual(["Default", "Bench"]);
  expect((await stored(daemon)).active).toBe("Bench");
  // `start` has switched all channels on, which would make the page ask before it loads another.
  await daemon.api("POST", "/api/v1/settings-profiles/use", { name: "Bench" });
  await openPage(page, daemon);
  await expect(list(page)).toHaveValue("Bench");
  await list(page).selectOption("Default");
  // The settings can arrive before the answer; until then no other choice is taken.
  await expect(toast(page)).toHaveText("“Default” loaded");
  await expect(coupling(page)).toHaveValue("DC");
  await list(page).selectOption("Bench");
  await expect(coupling(page)).toHaveValue("AC");
});

/** As `openManual`, whatever profile is active. */
async function openPage(page: Page, daemon: Daemon): Promise<void> {
  await page.goto(daemon.url);
  await page.getByRole("button", { name: "Switch to Manual" }).click();
  await expect(coupling(page)).toBeEnabled();
}

test("loading, saving changes, and deleting the active one", async ({ page, daemon }) => {
  await openManual(page, daemon);
  await coupling(page).selectOption("AC");
  await saveAs(page, "Bench");
  // Without changes nothing is asked.
  await list(page).selectOption("Default");
  await expect(toast(page)).toHaveText("“Default” loaded");
  await expect(coupling(page)).toHaveValue("DC");
  await expect(action(page, "Save changes")).toHaveAttribute("aria-disabled", "true");
  await expect(action(page, "Delete")).toHaveAttribute("aria-disabled", "true");

  // With changes it is asked first, and Cancel leaves everything.
  await coupling(page).selectOption("AC");
  // As a user who chose with the keyboard or mouse; `selectOption` alone leaves the focus.
  await list(page).focus();
  await list(page).selectOption("Bench");
  const dialog = page.getByRole("dialog");
  await expect(dialog).toContainText("Discard your changes and load “Bench”?");
  await dialog.getByRole("button", { name: "Cancel" }).click();
  await expect(list(page)).toHaveValue("Default");
  await expect(list(page)).toBeFocused();
  await expect(coupling(page)).toHaveValue("AC");
  await list(page).selectOption("Bench");
  await dialog.getByRole("button", { name: "Discard and load" }).click();
  await expect(list(page)).toHaveValue("Bench");

  await page.getByRole("combobox", { name: "Channel A range" }).selectOption("5000");
  await expect(group(page)).toContainText("Differs from the saved profile.");
  await action(page, "Save changes").click();
  await expect(group(page)).not.toContainText("Differs");
  expect((await stored(daemon)).profiles[1]?.config.channels[0]?.range_mv).toBe(5000);

  await action(page, "Delete").click();
  await expect(dialog).toContainText("The default profile will be loaded.");
  await dialog.getByRole("button", { name: "Delete" }).click();
  await expect(list(page)).toHaveValue("Default");
  await expect(coupling(page)).toHaveValue("DC");
  expect(await names(daemon)).toEqual(["Default"]);
});

test("keys in the closed list load nothing until Enter", async ({ page, daemon, browserName }) => {
  await openManual(page, daemon);
  await saveAs(page, "Bench 1");
  await saveAs(page, "Bench 2");
  await list(page).selectOption("Default");
  await expect(toast(page)).toHaveText("“Default” loaded");
  const loaded: unknown[] = [];
  page.on("request", (request) => {
    if (request.url().endsWith("/settings-profiles/use")) loaded.push(request.postDataJSON().name);
  });
  await list(page).focus();
  for (const key of ["ArrowDown", "ArrowDown", "ArrowDown"]) {
    await page.keyboard.press(key);
    await page.waitForTimeout(150);
  }
  expect(loaded).toEqual([]);
  // Playwright's keys do not reach an open list in Firefox.
  if (browserName === "firefox") {
    expect(await list(page).evaluate((element) => element.matches(":open"))).toBe(true);
    return;
  }
  await page.keyboard.press("Enter");
  await expect(list(page)).toHaveValue("Bench 2");
  expect(loaded).toEqual(["Bench 2"]);
});

test("applied settings that no profile has are not dropped without a question", async ({
  page,
  daemon,
}) => {
  await openManual(page, daemon);
  await saveAs(page, "Bench");
  await coupling(page).selectOption("AC");
  await page.getByRole("button", { name: "Apply" }).click();
  await expect(page.getByRole("region", { name: "Unsaved changes" })).toBeHidden();
  const loaded = loads(page);
  const dialog = page.getByRole("dialog");
  await list(page).selectOption("Default");
  await expect(dialog).toContainText(
    "The current settings are not saved in a profile. Load “Default” anyway?",
  );
  await page.keyboard.press("Escape");
  await expect(list(page)).toHaveValue("Bench");
  await expect(coupling(page)).toHaveValue("AC");
  expect(loaded).toEqual([]);
  // The command palette asks as well.
  await page.keyboard.press("Control+k");
  await page.keyboard.type("load profile default");
  await page.keyboard.press("Enter");
  await dialog.getByRole("button", { name: "Load", exact: true }).click();
  await expect(list(page)).toHaveValue("Default");
  await expect(coupling(page)).toHaveValue("DC");
  expect(loaded).toEqual(["Default"]);
});

test("another tab sees the changes and keeps its draft", async ({ page, daemon, context }) => {
  await openManual(page, daemon);
  const other = await context.newPage();
  await other.goto(daemon.url);
  await expect(list(other)).toBeDisabled();
  await saveAs(page, "Shared");
  await expect(list(other)).toHaveValue("Shared");
  await expect(coupling(other)).toBeDisabled();

  // The first tab has a draft while something else changes the profiles and settings.
  await coupling(page).selectOption("AC");
  await daemon.api("POST", "/api/v1/lock", { action: "release", holder_id: await holder(daemon) });
  const { config } = (await daemon.api("GET", "/api/v1/config")) as {
    config: { num_samples: number };
  };
  config.num_samples += 1000;
  await daemon.api("PUT", "/api/v1/config", { config });
  await daemon.api("POST", "/api/v1/settings-profiles/save", {
    name: "Theirs",
    create: true,
    config,
  });
  await expect(list(page)).toHaveValue("Theirs");
  await page.getByRole("button", { name: "Switch to Manual" }).click();
  await expect(coupling(page)).toHaveValue("AC");
  await expect(page.getByRole("region", { name: "Unsaved changes" })).toContainText(
    "The settings changed meanwhile.",
  );
  await other.close();
});

const holder = async (daemon: Daemon): Promise<string> =>
  ((await daemon.api("GET", "/api/v1/lock")) as { holder_id: string }).holder_id;

test("someone else in control locks the group, which still shows the profile", async ({
  page,
  daemon,
}) => {
  await daemon.api("POST", "/api/v1/settings-profiles/save", {
    name: "Theirs",
    create: true,
    config: (await stored(daemon)).profiles[0]?.config,
  });
  await daemon.api("POST", "/api/v1/lock", { action: "acquire", holder_id: "claude" });
  await page.goto(daemon.url);
  await expect(list(page)).toHaveValue("Theirs");
  await expect(list(page)).toBeDisabled();
  await expect(action(page, "Save as new")).toBeDisabled();
});

test("what is wrong with a name is said below it", async ({ page, daemon }) => {
  await openManual(page, daemon);
  await saveAs(page, "Bench");
  await action(page, "Save as new").click();
  const field = page.getByRole("textbox", { name: "Name" });
  await expect(field).toBeFocused();
  await field.fill("BENCH");
  await page.keyboard.press("Enter");
  await expect(field).toHaveAccessibleDescription("There is already a profile with this name.");
  await field.fill("   ");
  await group(page).getByRole("button", { name: "Save", exact: true }).click();
  await expect(field).toHaveAccessibleDescription("Enter a name.");
});

test("by keyboard alone, with the focus kept", async ({ page, daemon }) => {
  await openManual(page, daemon);
  await action(page, "Save as new").focus();
  await page.keyboard.press("Enter");
  await page.keyboard.press("Escape");
  await expect(action(page, "Save as new")).toBeFocused();
  await page.keyboard.press("Enter");
  await page.keyboard.type("Keys");
  await page.keyboard.press("Enter");
  await expect(list(page)).toHaveValue("Keys");
  await expect(action(page, "Save as new")).toBeFocused();

  await action(page, "Delete").focus();
  await page.keyboard.press("Enter");
  await expect(page.getByRole("dialog").getByRole("button", { name: "Cancel" })).toBeFocused();
  await page.keyboard.press("Escape");
  await expect(action(page, "Delete")).toBeFocused();

  await page.keyboard.press("Control+k");
  await page.keyboard.type("load profile default");
  await page.keyboard.press("Enter");
  await expect(list(page)).toHaveValue("Default");
});

/** As long as a name may be, without a place to break it. */
const NAME = "A".repeat(64);

for (const [width, height] of [
  [360, 800],
  [320, 640],
] as const) {
  test(`a long name keeps the layout at ${width} x ${height}`, async ({ page, daemon }) => {
    await page.setViewportSize({ width, height });
    await openManual(page, daemon);
    await saveAs(page, NAME);
    await list(page).selectOption("Default");
    // A choice while the first one still loads is not taken.
    await expect(toast(page)).toHaveText("“Default” loaded");
    await list(page).selectOption(NAME);
    const wider = () =>
      page.evaluate(() =>
        [document.documentElement, ...document.querySelectorAll("main, aside, fieldset, dialog")]
          .filter((part) => part.scrollWidth > part.clientWidth + 1)
          .map((part) => part.tagName),
      );
    await expect(list(page)).toHaveAttribute("title", NAME);
    expect(await wider()).toEqual([]);
    await action(page, "Delete").click();
    expect(await wider()).toEqual([]);
    await page.keyboard.press("Escape");
    await page.keyboard.press("Control+k");
    expect(await wider()).toEqual([]);
  });
}

test("the group, its name field, and the dialog are readable in both themes", async ({
  page,
  daemon,
}) => {
  await openManual(page, daemon);
  await saveAs(page, "Bench");
  const faults: string[] = [];
  const check = async (state: string): Promise<void> => {
    const theme = await page.locator("html").getAttribute("data-theme");
    faults.push(...(await contrastFaults(page)).map((fault) => `${theme}, ${state}: ${fault}`));
  };
  for (let round = 0; round < 2; round++) {
    await coupling(page).selectOption("AC");
    await check("differs");
    await list(page).selectOption("Default");
    await check("the question");
    await page.keyboard.press("Escape");
    await action(page, "Save as new").click();
    await page.getByRole("textbox", { name: "Name" }).fill("Bench");
    await page.keyboard.press("Enter");
    await check("a name that is taken");
    await page.keyboard.press("Escape");
    await action(page, "Delete").click();
    await check("delete");
    await page.keyboard.press("Escape");
    await coupling(page).selectOption("DC");
    await page.getByRole("button", { name: "Light or dark theme" }).click();
  }
  expect(faults).toEqual([]);
});

test("the live view goes on while profiles change", async ({ page, daemon }) => {
  await openManual(page, daemon);
  await topButton(page, "Run").click();
  await expect(page.locator("header [role=status]")).toHaveAttribute("title", "Live");
  await saveAs(page, "Running");
  await expect(page.locator("header [role=status]")).toHaveAttribute("title", "Live");
});

const loads = (page: Page): unknown[] => {
  const loaded: unknown[] = [];
  page.on("request", (request) => {
    if (request.url().endsWith("/settings-profiles/use")) loaded.push(request.postDataJSON().name);
  });
  return loaded;
};

/** Makes the profiles through the API, without the page. */
async function store(daemon: Daemon, wanted: readonly string[]): Promise<void> {
  const config = (await stored(daemon)).profiles[0]?.config;
  for (const name of wanted) {
    await daemon.api("POST", "/api/v1/settings-profiles/save", { name, create: true, config });
  }
  await daemon.api("POST", "/api/v1/settings-profiles/use", { name: "Default" });
}

test("in the open list only Enter or a click loads", async ({ page, daemon, browserName }) => {
  // Playwright's keys do not reach an open list in Firefox.
  test.skip(browserName === "firefox");
  await store(daemon, ["Beta", "Gamma"]);
  // A drawer, which Escape in the list must not close.
  await page.setViewportSize({ width: 900, height: 700 });
  await page.goto(daemon.url);
  await page.getByRole("button", { name: "Inspector", exact: true }).click();
  await page.getByRole("button", { name: "Switch to Manual" }).click();
  await expect(coupling(page)).toBeEnabled();
  const loaded = loads(page);
  const open = () => list(page).evaluate((element) => element.matches(":open"));
  for (const [opener, closer] of [
    ["ArrowDown", "Escape"],
    ["ArrowDown", "Tab"],
    ["Space", "Escape"],
    ["Enter", "Tab"],
  ] as const) {
    await list(page).focus();
    await page.keyboard.press(opener);
    await expect.poll(open, { message: opener }).toBe(true);
    await page.keyboard.press("ArrowDown");
    await page.keyboard.press("ArrowDown");
    await page.keyboard.press(closer);
    await expect.poll(open, { message: closer }).toBe(false);
    await page.waitForTimeout(200);
    expect(loaded, `${opener}, ${closer}`).toEqual([]);
    await expect(list(page)).toBeVisible();
    await expect(list(page)).toHaveValue("Default");
  }
  await list(page).focus();
  await page.keyboard.press("ArrowDown");
  await page.keyboard.press("ArrowDown");
  await page.keyboard.press("Enter");
  await expect(list(page)).toHaveValue("Beta");
  await expect(toast(page)).toHaveText("“Beta” loaded");
  await list(page).click();
  await page.getByRole("option", { name: "Gamma" }).click();
  await expect(list(page)).toHaveValue("Gamma");
  expect(loaded).toEqual(["Beta", "Gamma"]);
});

test("the list of 100 profiles scrolls on a small phone, with targets for fingers", async ({
  page,
  daemon,
  browserName,
}) => {
  test.slow();
  const names = Array.from({ length: 98 }, (_, index) => `Bench ${index + 1}`);
  await store(daemon, [...names, NAME]);
  await page.setViewportSize({ width: 320, height: 640 });
  await openPage(page, daemon);
  await list(page).click();
  if (browserName === "chromium") {
    const option = page.getByRole("option", { name: "Bench 1", exact: true });
    const box = await option.boundingBox();
    expect(box?.height ?? 0).toBeGreaterThanOrEqual(44);
    await expect(option).toBeInViewport({ ratio: 1 });
    const last = page.getByRole("option", { name: NAME });
    await last.scrollIntoViewIfNeeded();
    await expect(last).toBeInViewport({ ratio: 1 });
    await last.click();
    await expect(list(page)).toHaveValue(NAME);
  } else {
    await page.keyboard.press("Escape");
    await list(page).selectOption(NAME);
  }
  const wider = await page.evaluate(() =>
    [document.documentElement, ...document.querySelectorAll("main, aside, fieldset")]
      .filter((part) => part.scrollWidth > part.clientWidth + 1)
      .map((part) => part.tagName),
  );
  expect(wider).toEqual([]);
});

/** Where the parts of the settings are, within the inspector. */
const formPlaces = (page: Page): Promise<string[]> =>
  page.evaluate(() => {
    const inspector = document.querySelector('[aria-label="Inspector"]');
    const from = inspector?.getBoundingClientRect().y ?? 0;
    return [...(inspector?.querySelectorAll(".scope-group") ?? [])].map((group) => {
      const { y, height } = group.getBoundingClientRect();
      return `${Math.round(y - from)} ${Math.round(height)}`;
    });
  });

const SETTINGS_SIZES = [
  ["2", 1280, 800],
  ["3a", 900, 700],
  ["3b", 640, 900],
  ["5", 640, 360],
  ["4", 390, 844],
  ["4", 360, 800],
  ["4", 320, 640],
] as const;

test("the settings stay where they are when another takes or gives back Manual", async ({
  page,
  daemon,
}) => {
  await page.goto(daemon.url);
  const faults: string[] = [];
  const watching = page.getByRole("button", { name: "Switch to Manual" });
  for (const [displayClass, width, height] of SETTINGS_SIZES) {
    await page.setViewportSize({ width, height });
    await expect(page.locator(".scope-workspace")).toHaveAttribute("data-class", displayClass);
    const drawer = page.getByRole("button", { name: "Inspector", exact: true });
    if ((await drawer.isVisible()) && (await drawer.getAttribute("aria-expanded")) !== "true") {
      await drawer.click();
    }
    await expect(watching).toBeEnabled();
    const before = await formPlaces(page);
    for (const holder_id of ["ui-1234", "claude"]) {
      await daemon.api("POST", "/api/v1/lock", { action: "acquire", holder_id });
      await expect(watching).toBeDisabled();
      const during = await formPlaces(page);
      if (during.join() !== before.join()) {
        faults.push(`${width} x ${height}, ${holder_id}: ${before} became ${during}`);
      }
      await releaseManual(daemon);
      await expect(watching).toBeEnabled();
    }
  }
  expect(faults).toEqual([]);
});

for (const [width, height] of [
  [1280, 800],
  [390, 844],
  [360, 800],
] as const) {
  test(`the form does not jump at the first change at ${width} x ${height}`, async ({
    page,
    daemon,
  }) => {
    await page.setViewportSize({ width, height });
    await openManual(page, daemon);
    const analog = page.getByRole("group", { name: "Analog channels" });
    const top = async (): Promise<number> => {
      const box = await analog.boundingBox();
      const form = await page.locator(".scope-form").boundingBox();
      return Math.round((box?.y ?? 0) - (form?.y ?? 0));
    };
    const check = async (): Promise<void> => {
      const before = await top();
      await page.getByRole("checkbox", { name: "Channel B" }).click();
      await expect(group(page)).toContainText("Differs");
      expect(await top()).toBe(before);
      await page.getByRole("button", { name: "Discard" }).click();
    };
    // With Default, then with a saved profile.
    await check();
    await saveAs(page, "Bench");
    await check();
  });
}

test("a double click on Save does not press what appears under the pointer", async ({
  page,
  daemon,
}) => {
  await openManual(page, daemon);
  await action(page, "Save as new").click();
  await page.getByRole("textbox", { name: "Name" }).fill("Twice");
  const save = await group(page).getByRole("button", { name: "Save", exact: true }).boundingBox();
  if (save === null) throw new Error("no Save button");
  const [x, y] = [save.x + save.width / 2, save.y + save.height / 2];
  await page.mouse.move(x, y);
  await page.mouse.down();
  await page.mouse.up();
  await expect(list(page)).toHaveValue("Twice");
  // The second click of the double click, when Delete is already there.
  const below = await action(page, "Delete").boundingBox();
  expect(below && x >= below.x && x <= below.x + below.width).toBe(true);
  await page.mouse.down({ clickCount: 2 });
  await page.mouse.up({ clickCount: 2 });
  await page.waitForTimeout(200);
  await expect(page.getByRole("dialog")).toHaveCount(0);
  // A single click still asks.
  await action(page, "Delete").click();
  await expect(page.getByRole("dialog")).toBeVisible();
});

test("every column of the form is packed, whatever is in the next one", async ({
  page,
  daemon,
}) => {
  await openManual(page, daemon);
  await saveAs(page, "Bench");
  const faults: string[] = [];
  const seen = new Set<number>();
  for (const width of [390, 640, 660, 700, 800, 935, 960, 1100, 1179, 1290, 1400, 1700]) {
    await page.setViewportSize({ width, height: 1800 });
    await expect(page.locator(".scope-form")).toBeVisible();
    const { columns, gaps, wider } = await page.evaluate(() => {
      const byColumn = new Map<number, DOMRect[]>();
      const form = document.querySelector(".scope-form") as HTMLElement;
      for (const group of form.querySelectorAll(".scope-group")) {
        const box = group.getBoundingClientRect();
        byColumn.set(box.x, [...(byColumn.get(box.x) ?? []), box]);
      }
      const gaps = [...byColumn.values()].flatMap((boxes) =>
        boxes.slice(1).map((box, index) => Math.round(box.y - (boxes[index] as DOMRect).bottom)),
      );
      return { columns: byColumn.size, gaps, wider: form.scrollWidth > form.clientWidth + 1 };
    });
    seen.add(columns);
    if (wider || gaps.some((gap) => gap !== 20)) faults.push(`${width}, ${columns}: ${gaps}`);
  }
  expect(faults).toEqual([]);
  expect([...seen].sort()).toEqual([1, 2, 3, 4, 5]);
});
