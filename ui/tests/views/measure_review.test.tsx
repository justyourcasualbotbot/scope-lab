// @vitest-environment happy-dom
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { apiError, deferred, type Reply } from "../contract/fakes";
import {
  button,
  captureResponse,
  openPage,
  plot,
  press,
  serveCapture,
  settle,
  text,
  wait,
} from "./app_page";
import {
  answer,
  check,
  choose,
  input,
  measurement,
  outdated,
  PLUGINS,
  result,
  runButton,
  select,
  serveOtherChannels,
  tab,
  type,
  VOLTS,
  withMeasurements,
} from "./measure_page";

vi.mock("../../src/ui-kit/plot/index", () => import("./plot_stub"));

type Page = Awaited<ReturnType<typeof openPage>>;
let page: Page;

const ANALYZE = "POST /api/v1/analyze";
const sent = (): Record<string, unknown> => page.daemon.last(ANALYZE).body ?? {};
const panel = (): string => text('[role="tabpanel"]');
const unavailable = (): boolean => runButton().getAttribute("aria-disabled") === "true";

type Schema = { properties: Record<string, unknown>; required?: string[] };
const extraPlugin = (id: string, schema: Schema) => ({
  ...PLUGINS[0],
  id,
  params_schema: { type: "object", ...schema },
});

async function open(
  options: { path?: string; ids?: string[]; plugins?: unknown[] } = {},
): Promise<Page> {
  const ids = options.ids ?? ["cap-1"];
  page = await openPage({
    path: options.path ?? "/captures/cap-1",
    prepare: withMeasurements(ids, (next) => {
      if (options.plugins) {
        next.daemon.routes["GET /api/v1/capabilities"] = () => ({
          body: { plugins: [...PLUGINS, ...(options.plugins ?? [])] },
        });
      }
    }),
  });
  await tab("Measure");
  return page;
}

/** cap-2 has the channels B and C and no digital port. */
async function openSecond(plugins: unknown[] = []): Promise<Page> {
  page = await openPage({
    path: "/captures/cap-2",
    prepare: withMeasurements([], (next) => {
      serveCapture(next, "cap-2");
      serveOtherChannels(next);
      next.daemon.routes["GET /api/v1/capabilities"] = () => ({
        body: { plugins: [...PLUGINS, ...plugins] },
      });
    }),
  });
  await tab("Measure");
  return page;
}

async function run(): Promise<void> {
  runButton().click();
  await settle();
}

async function go(path: string): Promise<void> {
  window.history.pushState(null, "", path);
  window.dispatchEvent(new PopStateEvent("popstate"));
  await settle();
}

async function key(name: string, extra: KeyboardEventInit = {}, type = "keydown") {
  const event = new KeyboardEvent(type, { key: name, bubbles: true, cancelable: true, ...extra });
  (document.activeElement ?? document.body).dispatchEvent(event);
  await settle();
  return event;
}

async function palette(query: string): Promise<void> {
  await key("k", { ctrlKey: true });
  const field = document.querySelector<HTMLInputElement>('[role="combobox"]');
  if (field === null) throw new Error("the palette is closed");
  field.value = query;
  field.dispatchEvent(new InputEvent("input", { bubbles: true }));
  await settle();
}

const activeCommand = (): string | null | undefined =>
  document.querySelector('[role="option"][aria-selected="true"] span')?.textContent;

beforeEach(() => {
  vi.useFakeTimers();
  localStorage.clear();
});
afterEach(() => {
  page.dispose();
  vi.useRealTimers();
  vi.restoreAllMocks();
});

describe("review findings", () => {
  it("1: a held Enter or Space does nothing after the palette is gone", async () => {
    await open();
    button("Fit").focus();
    await palette("release usb");
    await key("Enter");
    expect(text("dialog")).toContain("Release the oscilloscope?");
    for (const name of ["Enter", " "]) {
      expect((await key(name, { repeat: true })).defaultPrevented, name).toBe(true);
    }
    await key("Enter", {}, "keyup");
    expect((await key("Enter")).defaultPrevented).toBe(false);
  });

  it("2, 3: a result says what it measured: capture, window, and every input", async () => {
    await open();
    await press("Switch T1 T2 on");
    await check("T1 to T2");
    plot.props.onCursorMove?.("T1", 12_345_600);
    plot.props.onCursorMove?.("T2", 12_345_900);
    await settle();
    await measurement("gpio_events");
    await press("D3");
    await run();
    expect(result()).toContain("Capture ");
    expect(result()).toContain("cap-1");
    expect(result()).toContain("12.3456 ms to 12.3459 ms");
    expect(result()).toContain("Pins D3");
    await choose("Read from", "analog");
    await type("Lower threshold", "-0.5");
    await type("Upper threshold", "0.1");
    await run();
    const copied: string[] = [];
    Object.defineProperty(navigator, "clipboard", {
      configurable: true,
      value: { writeText: async (value: string) => void copied.push(value) },
    });
    for (const part of [
      "Read from Analog channel",
      "Channel A",
      "Lower threshold −0.5 V",
      "Upper threshold 0.1 V",
    ]) {
      expect(result()).toContain(part);
    }
    await press("Copy", '[data-testid="measure-result"]');
    expect(copied[0]).toContain("Lower threshold -0.5 V");
    expect(copied[0]).toContain("cap-1");
    expect(copied[0]).toContain("12.3456 ms to 12.3459 ms");
  });

  it("4: the pins note counts only pins that this capture has", async () => {
    page = await openPage({
      path: "/captures/cap-1",
      prepare: withMeasurements(["cap-1"], (next) => {
        serveCapture(next, "cap-2");
        const response = captureResponse("cap-2");
        next.daemon.routes["GET /api/v1/captures/cap-2"] = () => ({
          body: {
            ...response,
            metadata: { ...response.metadata, enabled_digital_ports: ["PORT0", "PORT1"] },
          },
        });
      }),
    });
    await go("/captures/cap-2");
    await tab("Measure");
    await measurement("gpio_events");
    await press("D9");
    expect(panel()).toContain("Only the marked pins.");
    await go("/captures/cap-1");
    expect(panel()).toContain("All captured pins are measured.");
  });

  it("5: one button becomes Cancel, keeps the focus, and a double press does not start anew", async () => {
    await open();
    page.daemon.routes[ANALYZE] = () => new Promise<Reply>(() => {});
    const measure = runButton();
    measure.focus();
    await run();
    await wait(600);
    expect(runButton()).toBe(measure);
    expect(measure.textContent).toBe("Cancel");
    expect(document.activeElement).toBe(measure);
    await run();
    expect(measure.textContent).toBe("Measure");
    await run();
    expect(page.daemon.count(ANALYZE)).toBe(1);
    await wait(600);
    await run();
    expect(page.daemon.count(ANALYZE)).toBe(2);
    expect(document.activeElement).toBe(measure);
  });

  it("6a: Ctrl+K over the open menu returns to the button of the menu", async () => {
    page = await openPage({ size: [390, 800] });
    await press("More", "header");
    await key("k", { ctrlKey: true });
    await key("Escape");
    expect(document.activeElement).toBe(button("More", "header"));
  });

  it("6b: Discard from the palette does not leave the focus in the hidden bar", async () => {
    page = await openPage();
    page.sockets.current.event("lease.changed", {
      lease: { mode: "manual", holder_id: page.app.control.holderId, remaining_ttl_s: 300 },
    });
    await settle();
    await type("Samples", "200");
    button("Discard").focus();
    await palette("discard");
    await key("Enter");
    const focused = document.activeElement;
    expect(focused?.closest(".scope-unsaved")).toBeNull();
    expect(focused).not.toBe(document.body);
  });

  it("8: Cancel Single is off while a cancel is on its way", async () => {
    page = await openPage();
    page.daemon.routes["POST /api/v1/capture"] = () => new Promise<Reply>(() => {});
    page.daemon.routes["POST /api/v1/capture/cancel"] = () => new Promise<Reply>(() => {});
    await press("Single", "header");
    await wait(600);
    await press("Cancel", "header");
    expect(button("Cancel", "header").getAttribute("aria-busy")).toBe("true");
    await palette("cancel single");
    await key("Enter");
    expect(text("dialog")).toContain("Still working");
    expect(page.daemon.count("POST /api/v1/capture/cancel")).toBe(1);
  });

  it("9: a late error names the capture it belongs to", async () => {
    await open({ ids: ["cap-1", "cap-2"] });
    const later = deferred();
    page.daemon.routes[ANALYZE] = () => later.promise;
    await run();
    await go("/captures/cap-2");
    later.resolve(apiError("CaptureNotFound", 404));
    await settle();
    expect(text('[data-testid="measure-error"]')).toContain("cap-1");
    await go("/captures/cap-1");
    expect(document.querySelector('[data-testid="measure-error"]')).toBeNull();
  });

  it("10: the arrow keys start at the default that the empty field shows", async () => {
    await open();
    await measurement("timing_edges");
    const field = input("Rise and fall from");
    field.focus();
    await key("ArrowUp");
    expect(field.value).toBe("11");
  });

  it("11: negative integers and tiny numbers are taken as typed", async () => {
    await open({
      plugins: [
        extraPlugin("odd", {
          properties: {
            offset: { type: "integer", minimum: -10, maximum: 10 },
            free: { type: "integer" },
            tiny: { type: "number" },
          },
        }),
      ],
    });
    await measurement("odd");
    await type("offset", "-5");
    await type("free", "-7");
    await type("tiny", "0.0000001");
    await run();
    expect(sent()["params"]).toEqual({ offset: -5, free: -7, tiny: 1e-7 });
    await type("tiny", "1e-9");
    await run();
    expect(sent()["params"]).toEqual({ offset: -5, free: -7, tiny: 1e-9 });
    input("tiny").focus();
    await key("ArrowUp");
    await run();
    expect((sent()["params"] as { tiny: number }).tiny).toBeCloseTo(0.100000001, 12);
  });

  it("12: channels and pins that are not there block only what needs them", async () => {
    const channels = (options: string[]) => ({ type: "string", enum: options });
    await openSecond([
      extraPlugin("ab_only", { properties: { channel: channels(["A"]) } }),
      extraPlugin("spare", {
        properties: {
          channel: channels(["A"]),
          pins: { type: "array", items: { type: "integer", minimum: 0, maximum: 15 } },
        },
      }),
      extraPlugin("needs", { properties: { channel: channels(["A"]) }, required: ["channel"] }),
      extraPlugin("fallback", {
        properties: { mode: { type: "string", enum: ["x", "y"], default: "y" } },
        required: ["mode"],
      }),
    ]);
    for (const id of ["ab_only", "spare"]) {
      await measurement(id);
      expect(unavailable(), id).toBe(false);
      await run();
      expect(sent()["params"], id).toEqual({});
    }
    await measurement("needs");
    expect(unavailable()).toBe(true);
    expect(panel()).toContain("none of the channels");
    await measurement("basic_voltage");
    expect(select("Channel").value).toBe("B");
    await measurement("fallback");
    expect(select("mode").value).toBe("y");
    await run();
    expect(sent()["params"]).toEqual({ mode: "y" });
  });

  it("13: names that every object has do not break anything", async () => {
    await open({
      plugins: [extraPlugin("constructor", { properties: { valueOf: { type: "number" } } })],
    });
    await measurement("constructor");
    expect(panel()).toContain("constructorconstructor");
    page.daemon.routes[ANALYZE] = () => answer({ toString: 1, hasOwnProperty: null });
    await run();
    expect(result()).toContain("toString1");
  });

  it("14: a missing pulse and the reference channel are said in words", async () => {
    await open();
    page.daemon.routes[ANALYZE] = () =>
      answer({
        channels: [{ name: "D0", pin: 0, total_edges: 0, min_high_pulse_ns: null }],
      });
    await measurement("gpio_events");
    await run();
    expect(result()).toContain("–: no complete pulse");
    page.daemon.routes[ANALYZE] = () => answer({ reference_channel: "B" });
    await measurement("timing_edges");
    await run();
    expect(result()).toContain("Reference channelB");
  });

  it("16: a huge or endlessly nested answer is cut, not shown whole", async () => {
    await open();
    const many = Object.fromEntries(Array.from({ length: 3000 }, (_, i) => [`f${i}`, i]));
    page.daemon.routes[ANALYZE] = () => ({
      body: `{"capture_id":"cap-1","plugin":"basic_voltage","kind":"measurement","duration_us":1,"warnings":[],"measurements":${JSON.stringify(many).slice(0, -1)},"deep":${"[".repeat(20_000)}1${"]".repeat(20_000)}}}`,
    });
    await run();
    expect(document.querySelectorAll('[data-testid="measure-result"] dl > div').length).toBe(100);
    expect(result()).toContain("more fields");
  });

  it("17: the preselected command does not move while the text stays", async () => {
    await open({ path: "/" });
    const later = deferred();
    page.daemon.routes["GET /api/v1/captures/cap-1"] = () => later.promise;
    await go("/captures/cap-1");
    await palette("measure");
    const first = activeCommand();
    expect(first).toBe("Open Measure");
    later.resolve({ body: { ...captureResponse("cap-1"), in_ram: true, temporary: false } });
    await settle();
    expect(activeCommand()).toBe(first);
  });

  it("18: an arrow key in a number field logs nothing", async () => {
    await open();
    await measurement("timing_edges");
    const warn = vi.spyOn(console, "warn");
    input("Threshold").focus();
    await key("ArrowUp");
    await key("ArrowDown");
    expect(warn).not.toHaveBeenCalled();
  });

  it("19: cut event lists are one quiet line in the raw result, and real warnings stay", async () => {
    await open();
    const cut = (pin: number) =>
      `RLE summary for D${pin} truncated to max_rle_events (4); total events: 9`;
    page.daemon.routes[ANALYZE] = () => answer({ channels: [] }, [cut(0), cut(1), "Real one"]);
    await measurement("gpio_events");
    await run();
    expect(text('[data-testid="measure-warnings"]')).toBe("Real one");
    const note = text('[data-testid="measure-cut"]');
    expect(note).toContain("D0, D1");
    expect(
      document.querySelector('[data-testid="measure-cut"]')?.closest("details"),
    ).not.toBeNull();
    expect(document.querySelector('[data-testid="measure-cut"]')?.className).not.toContain(
      "text-warning",
    );
  });

  it("20: every negative number has the same minus sign", async () => {
    await open();
    page.daemon.routes[ANALYZE] = () => answer({ ...VOLTS, duty_cycle_pct: -1, phase_deg: -90 });
    await measurement("timing_edges");
    await run();
    expect(result()).toContain("Duty cycle−1 %");
    expect(outdated()).toBe(false);
  });
});
