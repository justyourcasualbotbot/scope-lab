// @vitest-environment happy-dom
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { apiError, type Call, deferred, type Reply } from "../contract/fakes";
import { openPage, plot, press, serveCapture, settle, text, wait } from "./app_page";
import {
  answer,
  check,
  choose,
  hasField,
  input,
  measurement,
  outdated,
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

async function open(options: { path?: string; ids?: string[] } = {}): Promise<Page> {
  page = await openPage({
    path: options.path ?? "/captures/cap-1",
    prepare: withMeasurements(options.ids ?? ["cap-1"]),
  });
  await tab("Measure");
  return page;
}

async function run(): Promise<void> {
  runButton().click();
  await settle();
}

async function openOther(id: string): Promise<void> {
  window.history.pushState(null, "", `/captures/${id}`);
  window.dispatchEvent(new PopStateEvent("popstate"));
  await settle();
}

/** A reply that the test gives later. */
function held(): { give: (reply: Reply) => Promise<void>; calls: Call[] } {
  const calls: Call[] = [];
  const later = deferred();
  page.daemon.routes[ANALYZE] = (call) => {
    calls.push(call);
    return later.promise;
  };
  return {
    calls,
    async give(reply) {
      later.resolve(reply);
      await settle();
    },
  };
}

beforeEach(() => {
  vi.useFakeTimers();
  localStorage.clear();
});
afterEach(() => {
  page.dispose();
  vi.useRealTimers();
});

describe("Measure tab", () => {
  it("lists the measurements by name and ID, and sends what the form shows", async () => {
    await open();
    for (const name of ["Voltagebasic_voltage", "Timingtiming_edges", "Digital edgesgpio_events"]) {
      expect(panel()).toContain(name);
    }
    expect(panel()).toContain("my_pluginmy_plugin");
    await run();
    expect(sent()).toEqual({
      capture_id: "cap-1",
      plugin: "basic_voltage",
      params: { channel: "A" },
      source: "ui",
    });
    expect(result()).toContain("Peak to peak2.500 V");
    expect(result()).toContain("Mean250.0 mV");
    expect(outdated()).toBe(false);
  });

  it("needs a capture: offers Single and is then ready in the same tab", async () => {
    await open({ path: "/" });
    expect(panel()).toContain("Measuring needs a capture.");
    expect(document.querySelector('[data-testid="measure-run"]')).toBeNull();
    page.daemon.routes["POST /api/v1/capture"] = () => ({
      body: { capture_id: "cap-1", metadata: {}, config_revision: 3 },
    });
    await press("Single", '[role="tabpanel"]');
    await wait(1000);
    expect(document.querySelector('[role="tab"][aria-selected="true"]')?.textContent).toBe(
      "Measure",
    );
    expect(unavailable()).toBe(false);
  });

  it("sends only what the user set, and takes a cleared value back", async () => {
    await open();
    await measurement("timing_edges");
    await run();
    expect(sent()["params"]).toEqual({ channel: "A" });
    await type("Threshold", "0,5");
    await type("Rise and fall from", "20");
    await run();
    expect(sent()["params"]).toEqual({ channel: "A", threshold_v: 0.5, low_pct: 20 });
    await type("Threshold", "");
    await type("Rise and fall from", "");
    await run();
    expect(sent()["params"]).toEqual({ channel: "A" });
  });

  it("builds each kind of input and leaves unknown parts out", async () => {
    await open();
    await measurement("my_plugin");
    expect(hasField("mystery")).toBe(false);
    expect(hasField("words")).toBe(false);
    await choose("invert", "false");
    await type("gain", "3");
    await run();
    expect(sent()["params"]).toEqual({ channel: "A", invert: false, gain: 3 });
    await type("gain", "9");
    expect(unavailable()).toBe(true);
    expect(panel()).toContain("Between 1 and 8.");
    await type("gain", "2");
    await choose("invert", "");
    await run();
    expect(sent()["params"]).toEqual({ channel: "A", gain: 2 });
  });

  it("refuses a limit that is itself not allowed, also for the arrow keys", async () => {
    await open();
    await measurement("timing_edges");
    await type("Rise and fall from", "0");
    expect(unavailable()).toBe(true);
    await type("Rise and fall from", "0,5");
    input("Rise and fall from").dispatchEvent(
      new KeyboardEvent("keydown", { key: "ArrowDown", bubbles: true }),
    );
    await settle();
    expect(input("Rise and fall from").value).toBe("0,5");
  });

  it("does not measure with half-typed input, keeps it over a tab change, and leaves Apply alone", async () => {
    await open();
    page.daemon.routes["GET /api/v1/lock"] = () => ({ body: { mode: "observe" } });
    await measurement("timing_edges");
    await type("Threshold", "1");
    await type("Threshold", "-");
    const why = "Correct “Threshold” under More options.";
    expect(unavailable()).toBe(true);
    expect(panel()).toContain(why);
    await run();
    expect(page.daemon.count(ANALYZE)).toBe(0);
    await tab("HW Config");
    expect(text(".scope-unsaved")).not.toContain("marked fields");
    await tab("Measure");
    expect(input("Threshold").value).toBe("-");
    expect(panel()).toContain(why);
    await type("Threshold", "-2");
    await run();
    expect(sent()["params"]).toEqual({ channel: "A", threshold_v: -2 });
  });

  it("keeps the inputs of each measurement apart", async () => {
    await open();
    await measurement("timing_edges");
    await type("Threshold", "1");
    await measurement("gpio_events");
    expect(hasField("Threshold")).toBe(false);
    await run();
    expect(sent()["params"]).toEqual({});
    await measurement("timing_edges");
    expect(input("Threshold").value).toBe("1");
  });

  it("offers the channels of the capture only, also after another capture is chosen", async () => {
    page = await openPage({
      path: "/captures/cap-1",
      prepare: withMeasurements(["cap-1"], serveOtherChannels),
    });
    const envelope = page.daemon.routes["GET /api/v1/captures/cap-1/envelope"];
    if (envelope) page.daemon.routes["GET /api/v1/captures/cap-2/envelope"] = envelope;
    await tab("Measure");
    expect([...select("Channel").options].map((o) => o.value)).toEqual(["A"]);
    await openOther("cap-2");
    expect([...select("Channel").options].map((o) => o.value)).toEqual(["B", "C"]);
    await choose("Channel", "C");
    await run();
    expect(sent()["params"]).toEqual({ channel: "C" });
    await openOther("cap-1");
    expect(select("Channel").value).toBe("A");
    await run();
    expect(sent()["params"]).toEqual({ channel: "A" });
  });

  it("does not offer digital edges for a capture without digital pins", async () => {
    page = await openPage({
      path: "/captures/cap-2",
      prepare: withMeasurements([], (next) => {
        serveCapture(next, "cap-2");
        serveOtherChannels(next);
      }),
    });
    await tab("Measure");
    await measurement("gpio_events");
    expect(unavailable()).toBe(true);
    expect(panel()).toContain("This capture has no digital pins.");
    await choose("Read from", "analog");
    expect(panel()).toContain("Enter the lower and the upper threshold.");
  });

  it("measures from T1 to T2 in either order, and only with the cursors on", async () => {
    await open();
    expect(input("T1 to T2").disabled).toBe(true);
    expect(panel()).toContain("T1 to T2 needs the time cursors.");
    await press("Switch T1 T2 on");
    await check("T1 to T2");
    plot.props.onCursorMove?.("T1", 60.5);
    plot.props.onCursorMove?.("T2", 10.5);
    await settle();
    await run();
    expect(sent()).toMatchObject({ t_start_ns: 10, t_end_ns: 61 });
    expect(outdated()).toBe(false);
    plot.props.onCursorMove?.("T1", 50);
    await settle();
    expect(outdated()).toBe(true);
    expect(result()).toContain("Outdated");
    plot.props.onCursorMove?.("T1", 60.5);
    await settle();
    expect(outdated()).toBe(false);
    plot.props.onCursorMove?.("T1", 10.5);
    await settle();
    expect(panel()).toContain("T1 and T2 are at the same time.");
    await press("T1 T2", '[aria-label="View"]');
    expect(unavailable()).toBe(true);
    expect(panel()).toContain("Switch the time cursors T1 T2 on first.");
    expect(outdated()).toBe(true);
    await check("Whole capture");
    await run();
    expect(sent()).not.toHaveProperty("t_start_ns");
  });

  it("marks the result as old for another input, another capture, and the live view", async () => {
    await open({ ids: ["cap-1", "cap-2"] });
    await run();
    await measurement("timing_edges");
    expect(outdated()).toBe(true);
    await measurement("basic_voltage");
    expect(outdated()).toBe(false);
    await openOther("cap-2");
    expect(outdated()).toBe(true);
    expect(result()).toContain("Peak to peak");
    await openOther("cap-1");
    expect(outdated()).toBe(false);
    window.history.pushState(null, "", "/");
    window.dispatchEvent(new PopStateEvent("popstate"));
    await settle();
    expect(panel()).toContain("Measuring needs a capture.");
    expect(result()).toContain("Peak to peak");
    expect(outdated()).toBe(true);
  });

  it("cancels a running one and drops its late answer", async () => {
    await open();
    const later = held();
    await run();
    // A double click must not cancel at once.
    await run();
    expect(later.calls).toHaveLength(1);
    expect(panel()).toContain("Measuring…");
    await wait(600);
    await press("Cancel", '[role="tabpanel"]');
    expect(later.calls[0]?.signal.aborted).toBe(true);
    expect(unavailable()).toBe(false);
    await later.give(answer(VOLTS));
    expect(document.querySelector('[data-testid="measure-result"]')).toBeNull();
    expect(document.querySelector('[data-testid="measure-error"]')).toBeNull();
  });

  it("shows an answer that arrives after another capture was chosen as old", async () => {
    await open({ ids: ["cap-1", "cap-2"] });
    const later = held();
    await run();
    await openOther("cap-2");
    await tab("JSON");
    await later.give(answer(VOLTS));
    await tab("Measure");
    expect(result()).toContain("Peak to peak");
    expect(outdated()).toBe(true);
    expect(unavailable()).toBe(false);
  });

  it("shows a problem inline until the inputs change, and keeps the old result", async () => {
    await open();
    await run();
    page.daemon.routes[ANALYZE] = () => apiError("MissingInputChannel", 400);
    await run();
    expect(text('[data-testid="measure-error"]')).toContain("Voltage: Channel missing.");
    expect(result()).toContain("Peak to peak");
    expect(document.querySelector(".scope-toast")).toBeNull();
    await measurement("timing_edges");
    expect(document.querySelector('[data-testid="measure-error"]')).toBeNull();
  });

  it("says why a value is missing and writes warnings in plain words", async () => {
    await open();
    page.daemon.routes[ANALYZE] = () =>
      answer(
        {
          channel: "A",
          sample_count: 100,
          rising_edges: 0,
          falling_edges: 0,
          period_ns: null,
          frequency_hz: null,
          duty_cycle_pct: null,
          rise_time_ns: null,
          fall_time_ns: 400,
          reference_channel: null,
          delta_t_ns: null,
          phase_deg: null,
          new_field: [1, 2],
        },
        ["Signal is constant (v_pp == 0 V); no edges detected", "Something new"],
      );
    await measurement("timing_edges");
    await run();
    expect(result()).toContain("Frequency–no complete period");
    expect(result()).toContain("Rise time–no complete rising edge");
    expect(result()).toContain("Fall time400.0 ns");
    expect(result()).not.toContain("Delay to the reference");
    expect(result()).toContain("new_field[1,2]");
    expect(text('[data-testid="measure-warnings"]')).toBe(
      "The signal does not change, so there are no edges.Something new",
    );
  });

  it("shows digital edges as a table, and sends no pins to the analog source", async () => {
    await open();
    await measurement("gpio_events");
    await press("D3");
    await press("D1");
    await run();
    expect(sent()["params"]).toEqual({ pins: [1, 3] });
    page.daemon.routes[ANALYZE] = () =>
      answer({
        source: "digital",
        sample_count: 100,
        max_rle_events: 1024,
        channels: [
          {
            name: "D1",
            pin: 1,
            total_edges: 8,
            duty_cycle_pct: 26.85546875,
            min_high_pulse_ns: 10000,
            min_low_pulse_ns: null,
          },
        ],
      });
    await run();
    const cells = [...document.querySelectorAll("tbody td")].map((cell) => cell.textContent);
    expect(cells).toEqual(["D1", "8", "26.86 %", "10.00 µs", "–"]);
    await choose("Read from", "analog");
    expect(outdated()).toBe(true);
    expect(hasField("Pins")).toBe(false);
    expect(unavailable()).toBe(true);
    expect(panel()).toContain("Enter the lower and the upper threshold.");
    await type("Lower threshold", "2");
    await type("Upper threshold", "1");
    expect(panel()).toContain("The lower threshold must be below the upper one.");
    await type("Upper threshold", "3");
    await run();
    expect(sent()["params"]).toEqual({ source: "analog", channel: "A", v_low: 2, v_high: 3 });
  });

  it("copies the result as text and the raw JSON whole, cut only in the page", async () => {
    await open();
    const copied: string[] = [];
    Object.defineProperty(navigator, "clipboard", {
      configurable: true,
      value: { writeText: async (value: string) => void copied.push(value) },
    });
    const list = Array.from({ length: 30 }, (_, index) => index);
    page.daemon.routes[ANALYZE] = () => answer({ ...VOLTS, v_min: -1, extra: list });
    await run();
    await press("Copy", '[data-testid="measure-result"]');
    expect(copied[0]).toContain("Voltage (basic_voltage)\nCapture ");
    expect(copied[0]).toContain("cap-1, whole capture\nChannel A");
    expect(copied[0]).toContain("Minimum: -1.000 V");
    expect(text('[data-testid="measure-result"] pre')).toContain("10 more");
    await press("Copy JSON");
    expect(JSON.parse(copied[1] ?? "{}").measurements.extra).toEqual(list);
  });

  it("measures with Enter in a field, and leaves a changed setting alone", async () => {
    await open();
    await measurement("timing_edges");
    await type("Threshold", "1");
    input("Threshold").dispatchEvent(new KeyboardEvent("keydown", { key: "Enter", bubbles: true }));
    await settle();
    expect(page.daemon.count(ANALYZE)).toBe(1);
    expect(page.daemon.count("PUT /api/v1/config")).toBe(0);
  });
});
