// @vitest-environment happy-dom
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import {
  button,
  hardwareConfig,
  openPage,
  plot,
  press,
  setSize,
  settle,
  text,
  wait,
} from "./app_page";
import { measurement, runButton, tab, type, withMeasurements } from "./measure_page";

vi.mock("../../src/ui-kit/plot/index", () => import("./plot_stub"));

type Page = Awaited<ReturnType<typeof openPage>>;
let page: Page;

async function open(path = "/captures/cap-1", size?: [number, number]): Promise<Page> {
  page = await openPage({ path, prepare: withMeasurements(), ...(size ? { size } : {}) });
  return page;
}

const search = (): HTMLInputElement | null => document.querySelector('[role="combobox"]');
const options = (): HTMLElement[] => [...document.querySelectorAll<HTMLElement>('[role="option"]')];
const option = (label: string): HTMLElement => {
  const found = options().find((item) => item.querySelector("span")?.textContent === label);
  if (found === undefined) throw new Error(`no command "${label}"`);
  return found;
};
const active = (): string | null | undefined =>
  document.querySelector('[role="option"][aria-selected="true"] span')?.textContent;

async function key(name: string, extra: KeyboardEventInit = {}): Promise<KeyboardEvent> {
  const event = new KeyboardEvent("keydown", {
    key: name,
    bubbles: true,
    cancelable: true,
    ...extra,
  });
  (document.activeElement ?? document.body).dispatchEvent(event);
  await settle();
  return event;
}
const ctrlK = () => key("k", { ctrlKey: true });

async function query(value: string): Promise<void> {
  const field = search();
  if (field === null) throw new Error("the palette is closed");
  field.value = value;
  field.dispatchEvent(new InputEvent("input", { bubbles: true }));
  await settle();
}

/** Opens it, finds one command, and presses Enter. */
async function command(label: string): Promise<void> {
  await ctrlK();
  await query(label);
  expect(active()).toBe(label);
  await key("Enter");
}

const lease = (holder: string) => ({
  lease: { mode: "manual", holder_id: holder, holder_type: "ui", remaining_ttl_s: 300 },
});

beforeEach(() => {
  vi.useFakeTimers();
  localStorage.clear();
});
afterEach(() => {
  page.dispose();
  vi.useRealTimers();
});

describe("command palette", () => {
  it("opens with Ctrl+K and Cmd+K only, and gives the focus back on Escape", async () => {
    await open();
    const from = button("Fit");
    from.focus();
    await key("k");
    await key("k", { ctrlKey: true, altKey: true });
    await key("k", { ctrlKey: true, shiftKey: true });
    expect(search()).toBeNull();
    const pressed = await ctrlK();
    expect(pressed.defaultPrevented).toBe(true);
    expect(document.activeElement).toBe(search());
    await key("Escape");
    expect(search()).toBeNull();
    expect(document.activeElement).toBe(from);
    await key("k", { metaKey: true });
    expect(search()).not.toBeNull();
    await ctrlK();
    expect(search()).toBeNull();
  });

  it("does not open over another dialog, and closes when a token is needed", async () => {
    await open();
    await press("Release USB", "header");
    await ctrlK();
    expect(search()).toBeNull();
    await press("Cancel", "dialog");
    await ctrlK();
    page.daemon.token = "secret";
    await page.app.captures.refresh();
    await settle();
    expect(search()).toBeNull();
    expect(text("dialog")).toContain("Access token needed");
    await ctrlK();
    expect(search()).toBeNull();
  });

  it("filters by every word, moves with the arrows, and says when nothing matches", async () => {
    await open();
    await ctrlK();
    await query("zoom");
    expect(options().map((item) => item.querySelector("span")?.textContent)).toEqual([
      "Zoom in",
      "Zoom out",
    ]);
    expect(active()).toBe("Zoom in");
    await key("ArrowDown");
    expect(active()).toBe("Zoom out");
    await key("ArrowDown");
    expect(active()).toBe("Zoom in");
    await key("ArrowUp");
    expect(active()).toBe("Zoom out");
    expect(search()?.getAttribute("aria-activedescendant")).toBe(option("Zoom out").id);
    await query("in zoom");
    expect(options()).toHaveLength(1);
    await query("nothing at all");
    expect(options()).toHaveLength(0);
    expect(text("dialog")).toContain("No command matches.");
    await key("Enter");
    expect(search()).not.toBeNull();
  });

  it("shows what cannot run now with the reason, and Enter leaves it", async () => {
    await open("/");
    await ctrlK();
    for (const [label, reason] of [
      ["Zoom in", "Zoom works on a capture."],
      ["Agent view", "The Agent view works on a capture."],
      ["Measure: Voltage", "Measuring needs a capture."],
      ["Download data (.bin)", "No capture is on screen"],
      ["Apply changes", "There are no changes"],
      ["Back to live view", "No saved capture is open"],
    ] as const) {
      expect(option(label).getAttribute("aria-disabled"), label).toBe("true");
      expect(option(label).textContent).toContain(reason);
    }
    await query("zoom in");
    await key("Enter");
    expect(search()).not.toBeNull();
  });

  it("follows a change of another client while it is open", async () => {
    await open();
    await ctrlK();
    await query("single");
    expect(option("Single").getAttribute("aria-disabled")).toBeNull();
    page.sockets.current.event("lease.changed", lease("someone"));
    await settle();
    expect(option("Single").textContent).toContain("Someone else is in control");
    await key("Enter");
    expect(search()).not.toBeNull();
    expect(page.daemon.count("POST /api/v1/capture")).toBe(0);
  });

  it("runs commands as the buttons do", async () => {
    await open();
    await command("Agent view");
    expect(search()).toBeNull();
    expect(plot.props.displayMode).toBe("agent");
    await command("Full view");
    expect(plot.props.displayMode).toBe("full");
    await command("Cursors T1 T2");
    expect(plot.props.cursors).not.toBeNull();
    await command("Show Digital");
    expect(plot.lanes().analog).toHaveLength(0);
    await command("Release USB");
    // It still asks first.
    expect(text("dialog")).toContain("Release the oscilloscope?");
    expect(page.daemon.count("POST /api/v1/hardware/release")).toBe(0);
  });

  it("opens tabs, also in the drawer and with a collapsed inspector", async () => {
    await open("/captures/cap-1", [800, 480]);
    await command("Open Agent Log");
    const selected = () => document.querySelector('[role="tab"][aria-selected="true"]');
    expect(selected()?.textContent).toBe("Agent Log");
    expect(document.querySelector("aside")?.hidden).toBe(false);
    expect(document.activeElement).toBe(selected());
    setSize(1600, 900);
    await settle();
    await command("Open JSON");
    expect(selected()?.textContent).toBe("JSON");
  });

  it("measures with a chosen plugin, with that plugin's inputs", async () => {
    await open();
    await tab("Measure");
    await measurement("timing_edges");
    await type("Threshold", "1");
    await measurement("basic_voltage");
    await command("Measure: Timing");
    expect(page.daemon.last("POST /api/v1/analyze").body).toMatchObject({
      plugin: "timing_edges",
      params: { channel: "A", threshold_v: 1 },
    });
    await measurement("timing_edges");
    await type("Threshold", "-");
    await ctrlK();
    await query("timing");
    expect(option("Measure: Timing").textContent).toContain("Correct “Threshold”");
    await key("Escape");
    expect(runButton().getAttribute("aria-disabled")).toBe("true");
  });

  it("applies and discards, and refuses to leave Manual with changes", async () => {
    await open("/");
    page.daemon.routes["PUT /api/v1/config"] = () => ({
      body: {
        success: true,
        config_revision: 4,
        config: hardwareConfig().config,
        warnings: [],
      },
    });
    page.sockets.current.event("lease.changed", lease(page.app.control.holderId));
    await settle();
    await tab("HW Config");
    await type("Samples", "200");
    await ctrlK();
    expect(option("Switch to Observe").textContent).toContain(
      "Apply or discard your changes before you leave Manual.",
    );
    await query("discard");
    await key("Enter");
    expect(document.querySelector<HTMLElement>(".scope-unsaved")?.hidden).toBe(true);
    await type("Samples", "300");
    await command("Apply changes");
    await wait(100);
    expect(page.daemon.last("PUT /api/v1/config").body).toMatchObject({
      config: { num_samples: 300 },
    });
  });

  it("is in the … menu on a phone", async () => {
    await open("/", [390, 800]);
    await press("More", "header");
    await press("Commands", '[role="menu"]');
    expect(search()).not.toBeNull();
    await press("Close", "dialog");
    expect(search()).toBeNull();
  });
});
