// @vitest-environment happy-dom
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { apiError, type Call, deferred } from "../contract/fakes";
import {
  button,
  openPage,
  PLOT_COLUMNS,
  plot,
  press,
  setSize,
  settle,
  text,
  wait,
} from "./app_page";
import { envelopeRoute, serveLongCapture, WHOLE } from "./long_capture";

vi.mock("../../src/ui-kit/plot/index", () => import("./plot_stub"));

type Page = Awaited<ReturnType<typeof openPage>>;
let page: Page;

const ENVELOPE = "GET /api/v1/captures/cap-long/envelope";

async function openCapture(options: { size?: [number, number] } = {}): Promise<Page> {
  page = await openPage({ path: "/captures/cap-long", prepare: serveLongCapture, ...options });
  return page;
}

/** Envelope requests for a window; the first request, for the whole capture, names none. */
const detailCalls = (): Call[] => page.daemon.calls.filter((call) => call.query.has("t_start_ns"));
const lastQuery = (name: string): number => Number(page.daemon.last(ENVELOPE).query.get(name));
const view = () => plot.props.view ?? null;
const span = (): number => (view()?.tEndNs ?? 0) - (view()?.tStartNs ?? 0);

beforeEach(() => {
  vi.useFakeTimers();
  localStorage.clear();
});
afterEach(() => {
  page.dispose();
  vi.useRealTimers();
});

describe("zoom", () => {
  const OFF = "Zoom works on a capture. Press Single or Stop.";

  it("is off in the live view, with the reason for a mouse, a finger, and a keyboard", async () => {
    page = await openPage();
    const view = (): string => text('[aria-label="View"]');
    for (const name of ["Zoom in", "Zoom out", "Fit", "Agent view"]) {
      const control = button(name, '[aria-label="View"]');
      // Off, but it can be reached and pressed, which says why.
      expect(control.getAttribute("aria-disabled"), name).toBe("true");
      expect(control.disabled, name).toBe(false);
    }
    expect(button("Zoom in").title).toBe(OFF);
    expect(plot.props.zoomEnabled).toBe(false);
    expect(view()).not.toContain(OFF);
    await press("Zoom in");
    expect(view()).toContain(OFF);
    expect(plot.props.view ?? null).toBeNull();
    await press("Agent view");
    expect(view()).toContain("The Agent view works on a capture.");
    expect(button("Full").getAttribute("aria-pressed")).toBe("true");
    await wait(6000);
    expect(view()).not.toContain("works on a capture");
  });

  it("starts with the whole capture and limits the view to it", async () => {
    await openCapture();
    expect(view()).toBeNull();
    expect(plot.props.zoomEnabled).toBe(true);
    expect(plot.props.viewLimits).toEqual({ bounds: WHOLE, minSpanNs: 100 });
    await press("Zoom out");
    expect(view()).toBeNull();
    for (let step = 0; step < 30; step += 1) {
      await press("Zoom in");
    }
    expect(span()).toBeCloseTo(100);
    // A wheel step of the plot that leaves the capture is brought back inside.
    plot.props.onViewChange?.({ tStartNs: WHOLE.tEndNs - 100, tEndNs: WHOLE.tEndNs + 900 });
    expect(view()).toEqual({ tStartNs: WHOLE.tEndNs - 1000, tEndNs: WHOLE.tEndNs });
    await press("Fit");
    expect(view()).toBeNull();
  });

  it("asks once for the window it settled on, a little wider, at the plot's width", async () => {
    await openCapture();
    for (let step = 0; step < 3; step += 1) {
      await press("Zoom in");
      await wait(60);
    }
    expect(detailCalls()).toHaveLength(0);
    await wait(60);
    expect(detailCalls()).toHaveLength(1);
    const visible = view() as NonNullable<ReturnType<typeof view>>;
    expect(lastQuery("t_start_ns")).toBe(Math.floor(visible.tStartNs - span() / 4));
    expect(lastQuery("t_end_ns")).toBe(Math.ceil(visible.tEndNs + span() / 4));
    expect(lastQuery("bins")).toBe(PLOT_COLUMNS * 1.5);
    expect(plot.detail?.binCount).toBe(1500);

    // A small pan stays inside what was loaded.
    const panned = {
      tStartNs: visible.tStartNs + span() / 10,
      tEndNs: visible.tEndNs + span() / 10,
    };
    plot.props.onViewChange?.(panned);
    await wait(200);
    expect(detailCalls()).toHaveLength(1);
  });

  it("aborts an older request and never shows its answer", async () => {
    await openCapture();
    const answers = [deferred(), deferred()];
    let asked = 0;
    page.daemon.routes[ENVELOPE] = () => answers[asked++]?.promise as Promise<never>;
    await press("Zoom in");
    await wait(100);
    await press("Zoom in");
    await press("Zoom in");
    expect(detailCalls()[0]?.signal.aborted).toBe(true);
    await wait(100);
    const [first, second] = detailCalls();
    answers[1]?.resolve(envelopeRoute(second as Call));
    await settle();
    const shown = plot.detail;
    expect(shown).not.toBeNull();
    answers[0]?.resolve(envelopeRoute(first as Call));
    await settle();
    expect(plot.detail).toBe(shown);
  });

  it("keeps the older picture until the new one is there, and drops it when zoomed out", async () => {
    await openCapture();
    await press("Zoom in");
    await wait(100);
    const first = plot.detail;
    const whole = plot.frame;
    page.daemon.routes[ENVELOPE] = () => deferred().promise as Promise<never>;
    await press("Zoom in");
    await press("Zoom in");
    await wait(100);
    expect(plot.detail).toBe(first);
    expect(plot.frame).toBe(whole);
    await press("Fit");
    expect(plot.detail).toBeNull();
    expect(plot.frame).toBe(whole);
    expect(detailCalls().at(-1)?.signal.aborted).toBe(true);
  });

  it("says that the detail did not load, keeps the picture, and tries again", async () => {
    await openCapture();
    const answer = page.daemon.routes[ENVELOPE] as (call: Call) => never;
    page.daemon.routes[ENVELOPE] = () => apiError("CaptureNotFound", 404);
    await press("Zoom in");
    await wait(100);
    expect(text("main")).toContain("Coarse picture: details did not load.");
    expect(text("main")).not.toContain("Back to live view");
    expect(plot.frame).not.toBeNull();
    page.daemon.routes[ENVELOPE] = answer;
    await press("Zoom in");
    await wait(100);
    expect(text("main")).not.toContain("did not load");
    expect(plot.detail).not.toBeNull();
  });

  it("describes the whole capture in the readings while zoomed", async () => {
    await openCapture();
    const chip = (): string => text('[aria-label="Readings"] li');
    const before = chip();
    await press("Zoom in");
    await wait(100);
    expect(chip()).toBe(before);
  });

  it("starts unzoomed on another capture and in the live view", async () => {
    await openCapture();
    await press("Zoom in");
    await wait(100);
    await press("Run", "header");
    expect(view()).toBeNull();
    expect(plot.detail).toBeNull();
    expect(plot.props.zoomEnabled).toBe(false);
  });
});

describe("a short capture, with one bin per sample", () => {
  it("is drawn with each sample in the middle of its bin, as the detail is", async () => {
    page = await openPage({
      path: "/captures/cap-long",
      prepare: (prepared) => {
        serveLongCapture(prepared);
        const routes = prepared.daemon.routes;
        const details = routes["GET /api/v1/captures/cap-long"] as () => {
          body: { metadata: Record<string, number> };
        };
        routes["GET /api/v1/captures/cap-long"] = () => {
          const reply = details();
          Object.assign(reply.body.metadata, { num_samples: 1000, t_start_ns: 0, t_end_ns: 9990 });
          return reply;
        };
        routes[ENVELOPE] = (call) => {
          call.query.set("t_start_ns", "0");
          call.query.set("t_end_ns", "9990");
          return envelopeRoute(call);
        };
      },
    });
    expect(plot.frame?.binCount).toBe(1000);
    expect([plot.frame?.tStartNs, plot.frame?.tEndNs]).toEqual([-5, 9995]);
  });
});

describe("Agent view", () => {
  it("loads exactly what an agent gets for the window, and Full goes back to the detail", async () => {
    await openCapture();
    await press("Agent view");
    expect(plot.props.displayMode).toBe("agent");
    await wait(100);
    expect(lastQuery("bins")).toBe(50);
    expect(lastQuery("t_start_ns")).toBe(WHOLE.tStartNs);
    expect(lastQuery("t_end_ns")).toBe(WHOLE.tEndNs);
    expect(page.daemon.last(ENVELOPE).query.get("source")).toBe("ui");

    await press("Zoom in");
    await wait(100);
    expect(lastQuery("bins")).toBe(50);
    expect(lastQuery("t_start_ns")).toBe(Math.floor(view()?.tStartNs ?? 0));
    expect(plot.detail?.binCount).toBe(50);

    await press("Full");
    expect(plot.props.displayMode).toBe("full");
    // The coarse bins must not be taken for the detailed picture.
    expect(plot.detail).toBeNull();
    await wait(100);
    // The whole capture at 1200 bins is sharp enough for a plot this narrow.
    await press("Zoom in");
    await wait(100);
    expect(lastQuery("bins")).toBe(1500);
  });

  it("says that the picture is not the agent's when its bins do not load", async () => {
    await openCapture();
    page.daemon.routes[ENVELOPE] = () => apiError("InternalError", 500);
    await press("Agent view");
    await wait(100);
    expect(text("main")).toContain("This is not what the agent got");
    expect(text("main")).not.toContain("Coarse picture");
    await press("Full");
    expect(text("main")).not.toContain("not what the agent got");
  });

  it("drops the agent's request when Full is chosen while offline", async () => {
    await openCapture();
    const answer = deferred();
    page.daemon.routes[ENVELOPE] = () => answer.promise as Promise<never>;
    // Zoomed, so that Full still wants something of its own.
    await press("Zoom in");
    await press("Agent view");
    await wait(100);
    const asked = detailCalls().at(-1) as Call;
    page.sockets.current.drop();
    await settle();
    await press("Full");
    expect(asked.signal.aborted).toBe(true);
    answer.resolve(envelopeRoute(asked));
    await settle();
    expect(plot.detail).toBeNull();
  });

  it("asks for nothing new when the plot is only resized", async () => {
    await openCapture();
    await press("Agent view");
    await press("Zoom in");
    await wait(100);
    const asked = detailCalls().length;
    plot.props.onColumnsChange?.(PLOT_COLUMNS * 2);
    await wait(200);
    expect(detailCalls()).toHaveLength(asked);
  });

  it("is full in the live view", async () => {
    await openCapture();
    await press("Agent view");
    await press("Run", "header");
    expect(plot.props.displayMode).toBe("full");
    expect(button("Full").getAttribute("aria-pressed")).toBe("true");
  });

  it("starts in the Agent view when ui.json says so", async () => {
    page = await openPage({
      path: "/captures/cap-long",
      prepare: (prepared) => {
        serveLongCapture(prepared);
        const config = prepared.daemon.routes["GET /api/v1/ui-config"] as () => {
          body: Record<string, unknown>;
        };
        prepared.daemon.routes["GET /api/v1/ui-config"] = () => ({
          body: { ...config().body, default_view_mode: "agent" },
        });
      },
    });
    await wait(200);
    expect(plot.props.displayMode).toBe("agent");
    expect(plot.detail?.binCount).toBe(50);
  });
});

describe("Show in the agent log", () => {
  async function inspect(t_start_ns: number, t_end_ns: number): Promise<void> {
    page.sockets.current.event("agent.inspection_recorded", {
      capture_id: "cap-long",
      t_start_ns,
      t_end_ns,
      channels: ["A"],
      bins: 50,
      source_tool: "scope-cli slice",
    });
    await settle();
    document.querySelector<HTMLElement>('[data-tab="log"]')?.click();
    await settle();
  }

  async function show(): Promise<void> {
    document.querySelector<HTMLElement>('[aria-label^="Show the part of"]')?.click();
    await settle();
  }

  async function openWithLog(t_start_ns: number, t_end_ns: number): Promise<void> {
    page = await openPage({ prepare: serveLongCapture });
    await inspect(t_start_ns, t_end_ns);
    await show();
  }

  // The test DOM has no layout, and the list renders the rows that fit its height.
  beforeEach(() => vi.spyOn(HTMLElement.prototype, "clientHeight", "get").mockReturnValue(300));
  afterEach(() => vi.restoreAllMocks());

  const removeButton = (): HTMLButtonElement | null =>
    document.querySelector('[aria-label="Remove the agent mark"]');

  it("opens the capture, fills about 60 % with the window, and marks it", async () => {
    await openWithLog(1000, 7000);
    expect(location.pathname).toBe("/captures/cap-long");
    expect(view()).toEqual({ tStartNs: -1000, tEndNs: 9000 });
    expect(plot.props.agentWindow).toEqual({
      tStartNs: 1000,
      tEndNs: 7000,
      label: "AGENT scope-cli slice",
    });
    await press("Fit");
    expect(plot.props.agentWindow).not.toBeNull();
    removeButton()?.click();
    await settle();
    expect(plot.props.agentWindow).toBeNull();
    expect(removeButton()).toBeNull();
  });

  it("draws in the Agent view what the agent got: its window, steps and channels", async () => {
    await openWithLog(1000, 7000);
    await press("Agent view");
    await wait(100);
    const asked = (): (string | null)[] =>
      ["t_start_ns", "t_end_ns", "bins", "channels"].map((name) =>
        page.daemon.last(ENVELOPE).query.get(name),
      );
    expect(asked()).toEqual(["1000", "7000", "50", "A"]);
    expect(plot.detail?.standsAlone).toBe(true);
    expect(plot.detail?.binCount).toBe(50);

    // Zooming and moving only move the view.
    const count = detailCalls().length;
    await press("Zoom in");
    await press("Fit");
    plot.props.onViewChange?.({ tStartNs: 100_000, tEndNs: 200_000 });
    await wait(200);
    expect(detailCalls()).toHaveLength(count);
    expect(plot.detail?.standsAlone).toBe(true);

    // Without the mark: 50 steps of what is on screen, all channels, the rest around it.
    removeButton()?.click();
    await settle();
    expect(plot.detail).toBeNull();
    await wait(100);
    expect(asked()).toEqual(["100000", "200000", "50", null]);
    expect(plot.detail?.standsAlone).toBeUndefined();
  });

  it("shows nothing of one inspection under the mark of another", async () => {
    await openWithLog(1000, 7000);
    await press("Agent view");
    await wait(100);
    expect(plot.detail?.standsAlone).toBe(true);
    await inspect(60_000, 80_000);
    await show();
    expect(plot.detail).toBeNull();
    await wait(100);
    expect(plot.detail?.tStartNs).toBe(60_000);
  });

  it("shows the single sample that an agent got at the edge of a capture", async () => {
    await openWithLog(WHOLE.tEndNs, WHOLE.tEndNs);
    page.daemon.routes["GET /api/v1/captures/cap-long/envelope"] = (call) => {
      const answer = envelopeRoute(call);
      Object.assign(answer.body, { t_start_ns: WHOLE.tEndNs, bin_count: 1 });
      answer.body.t_end_ns = WHOLE.tEndNs;
      answer.body.analog = answer.body.analog.map((one) => ({ ...one, min_v: [-1], max_v: [1] }));
      return answer;
    };
    await press("Agent view");
    await wait(100);
    const { query } = page.daemon.last(ENVELOPE);
    expect(Number(query.get("t_end_ns"))).toBeGreaterThan(Number(query.get("t_start_ns")));
    expect(plot.detail).toMatchObject({
      tStartNs: WHOLE.tEndNs - 5,
      tEndNs: WHOLE.tEndNs + 5,
      standsAlone: true,
    });
  });

  it("shows nothing of an inspection once Full is chosen", async () => {
    await openWithLog(1000, 7000);
    await press("Agent view");
    await wait(100);
    await press("Full");
    expect(plot.detail?.standsAlone).toBeUndefined();
  });

  it("gives every sample its own place when the agent got one step per sample", async () => {
    page = await openPage({ prepare: serveLongCapture });
    page.sockets.current.event("agent.inspection_recorded", {
      capture_id: "cap-long",
      t_start_ns: 1000,
      t_end_ns: 1090,
      channels: ["A"],
      bins: 10,
      source_tool: "scope-cli slice",
    });
    await settle();
    document.querySelector<HTMLElement>('[data-tab="log"]')?.click();
    await settle();
    await show();
    await press("Agent view");
    await wait(100);
    expect([plot.detail?.tStartNs, plot.detail?.tEndNs]).toEqual([995, 1095]);
  });

  it("removes the mark from the menu on a phone, whose view bar has no room for it", async () => {
    await openWithLog(1000, 7000);
    setSize(390, 800);
    await settle();
    expect(removeButton()).toBeNull();
    await press("More");
    await press("Remove the agent mark");
    expect(plot.props.agentWindow).toBeNull();
  });

  it("gives the focus to Fit when the mark's button goes", async () => {
    await openWithLog(1000, 7000);
    removeButton()?.focus();
    removeButton()?.click();
    await settle();
    expect(document.activeElement).toBe(button("Fit"));
  });

  it("is for what an agent looked at or measured; a capture that it took gets Open", async () => {
    page = await openPage({ prepare: serveLongCapture });
    page.sockets.current.event("capture.ready", {
      capture_id: "cap-long",
      source: "agent",
      metadata: { t_start_ns: WHOLE.tStartNs, t_end_ns: WHOLE.tEndNs },
    });
    await settle();
    document.querySelector<HTMLElement>('[data-tab="log"]')?.click();
    await settle();
    expect(text(".scope-inspector")).toContain("Took a capture");
    expect(document.querySelector('[aria-label^="Show the part of"]')).toBeNull();
    document.querySelector<HTMLElement>('[aria-label^="Open the capture of"]')?.click();
    await settle();
    expect(location.pathname).toBe("/captures/cap-long");
    expect(plot.props.agentWindow).toBeNull();
  });

  it("marks again on the capture already shown, and forgets with the live view", async () => {
    await openWithLog(1000, 7000);
    await press("Fit");
    await show();
    expect(view()).toEqual({ tStartNs: -1000, tEndNs: 9000 });
    await press("Run", "header");
    expect(plot.props.agentWindow).toBeNull();
  });

  it("copes with a window that is the whole capture", async () => {
    await openWithLog(WHOLE.tStartNs, WHOLE.tEndNs);
    expect(view()).toBeNull();
    expect(plot.props.agentWindow).toMatchObject(WHOLE);
  });

  it("copes with a window outside the capture", async () => {
    await openWithLog(5_000_000, 6_000_000);
    expect(location.pathname).toBe("/captures/cap-long");
    expect(view()).toBeNull();
    expect(plot.props.agentWindow).toBeNull();
    expect(plot.frame).not.toBeNull();
  });
});

describe("state", () => {
  it("survives every display class", async () => {
    await openCapture();
    await press("Zoom in");
    await press("T1 T2");
    await press("V1 V2");
    await press("Agent view");
    const before = [view(), plot.props.cursors, plot.props.voltageCursors];
    for (const [width, height] of [
      [1280, 720],
      [1024, 768],
      [700, 900],
      [390, 800],
      [800, 480],
    ] as const) {
      setSize(width, height);
      await settle();
      expect([view(), plot.props.cursors, plot.props.voltageCursors]).toEqual(before);
      expect(plot.props.displayMode).toBe("agent");
    }
    expect(plot.mounts).toBe(1);
  });
});
