// @vitest-environment happy-dom
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { apiError, deferred, listItem, previewFrame, uiConfig } from "../contract/fakes";
import {
  button,
  captureResponse,
  hardwareConfig,
  hasButton,
  openPage,
  plot,
  press,
  serveCapture,
  setSize,
  settle,
  status,
  text,
  wait,
} from "./app_page";

vi.mock("../../src/ui-kit/plot/index", () => import("./plot_stub"));

type Page = Awaited<ReturnType<typeof openPage>>;
let page: Page;

const open = async (options?: Parameters<typeof openPage>[0]): Promise<Page> => {
  page = await openPage(options);
  return page;
};

/** As `hardwareConfig()` has it: A at 10x and ±20 V, and PORT0. */
const AS_SET = { probe: 10, voltsPerCount: 0.001, clipHigh: 20_000, digitalMask: 0x00ff };

/** One live frame with a swing of `counts` on channel A. */
function sendFrame(counts = 0, scale = AS_SET, mask = 1): void {
  const buffer = previewFrame(mask, 2, scale);
  new DataView(buffer).setInt16(40 + 16 * (mask === 1 ? 1 : 2) + 2, counts, true);
  page.sockets.current.binary(buffer);
  page.draw();
}

async function run(): Promise<void> {
  await press("Run", "header");
  sendFrame();
  await settle();
}

const lease = (holder: string) => ({
  lease: { mode: "manual", holder_id: holder, remaining_s: 240 },
});

beforeEach(() => {
  vi.useFakeTimers();
  localStorage.clear();
});
afterEach(() => {
  page.dispose();
  vi.useRealTimers();
});

describe("live view", () => {
  it("offers Run and Single at first, then shows frames with the lanes of the configuration", async () => {
    await open();
    expect(text("main")).toContain("No signal yet");
    expect(plot.frame).toBeNull();

    await run();
    expect(status()).toBe("Live");
    expect(text("main")).not.toContain("No signal yet");
    expect(plot.frame?.binCount).toBe(2);
    expect(plot.lanes().analog).toEqual([
      { channel: "A", tag: "A 10x ±20 V", minVolts: -20, maxVolts: 20 },
    ]);
    expect(plot.lanes().digital).toHaveLength(8);
    await press("Analog");
    expect(plot.lanes().digital).toHaveLength(0);
  });

  it("shows the time per division that the plot reports", async () => {
    await open();
    const view = (): string => text('[aria-label="View"]');
    expect(view()).not.toContain("/ div");
    plot.setGridStep(50_000);
    expect(view()).toContain("50 µs / div");
    plot.setGridStep(null);
    expect(view()).not.toContain("/ div");
  });

  it("updates the readings about four times per second, not per frame", async () => {
    await open();
    await run();
    await wait(250);
    const chip = (): string => text('[aria-label="Readings"] li');
    const before = chip();
    sendFrame(2500);
    await wait(100);
    expect(plot.frames.length).toBeGreaterThan(1);
    expect(chip()).toBe(before);
    await wait(200);
    expect(chip()).toBe("A 10x: 2.50 Vpp");
  });

  it("says calmly when no picture arrives, and marks the old one", async () => {
    await open();
    await run();
    await wait(3500);
    expect(status()).toBe("No new data");
    expect(text("main")).toContain("Old data");
    sendFrame();
    await wait(500);
    expect(status()).toBe("Live");
    expect(text("main")).not.toContain("Old data");
  });

  it("marks the last picture as old when the USB device is released, not after Stop", async () => {
    await open();
    await run();
    sendFrame();
    await wait(100);
    expect(text("main")).not.toContain("Old data");
    const answer = page.daemon.routes["GET /api/v1/status"] as () => {
      body: Record<string, unknown>;
    };
    page.daemon.routes["GET /api/v1/status"] = () => ({
      body: { ...answer().body, hardware_state: "released" },
    });
    page.sockets.current.event("hardware.released", {});
    await settle();
    expect(status()).toBe("No signal");
    expect(text("main")).toContain("Old data");
    await press("Stop", "header");
    expect(text("main")).not.toContain("Old data");
  });

  it("Stop shows the capture it took", async () => {
    await open();
    serveCapture(page, "cap-9");
    const answer = deferred();
    page.daemon.routes["POST /api/v1/capture"] = () => answer.promise;
    await run();
    plot.frames.length = 1;
    await press("Stop");
    // The last frame stays on screen until the capture is there.
    expect(plot.frames).toHaveLength(1);
    answer.resolve({ body: captureResponse("cap-9") });
    await settle();
    expect(page.daemon.last("POST /api/v1/capture").body?.["persist"]).toBe(false);
    expect(plot.frame?.binCount).toBe(3);
    expect(text("main")).not.toContain("not a capture");
  });

  it("Stop keeps the last frame and says why when someone else is in control", async () => {
    await open();
    await run();
    page.sockets.current.event("lease.changed", lease("someone"));
    await settle();
    expect(button("Single", "header").disabled).toBe(true);
    await press("Stop");
    expect(plot.frame?.binCount).toBe(2);
    expect(page.daemon.count("POST /api/v1/capture")).toBe(0);
    expect(text("main")).toContain(
      "This is the last live picture, not a capture, because someone else was in control.",
    );
  });
});

describe("a stopped picture", () => {
  it("keeps its channels and rows through a reconnect, and tells the past", async () => {
    await open();
    await run();
    const before = plot.lanes();
    expect(before.digital).toHaveLength(8);
    const routes = page.daemon.routes;
    const answers = routes["GET /api/v1/status"];
    routes["GET /api/v1/status"] = () => Promise.reject(new TypeError("offline"));
    page.sockets.current.drop();
    await settle();
    await press("Stop", "header");
    const sentence =
      "This is the last live picture, not a capture, because the connection was lost.";
    expect(text("main")).toContain(sentence);

    // The daemon comes back with its start configuration.
    const fresh = hardwareConfig();
    fresh.config.digital_ports = [];
    fresh.config.channels = [];
    routes["GET /api/v1/config"] = () => ({ body: fresh });
    routes["GET /api/v1/status"] = answers as NonNullable<typeof answers>;
    const sockets = page.sockets.all.length;
    await wait(5000);
    expect(page.sockets.all.length).toBeGreaterThan(sockets);
    page.sockets.current.hello("ws-2");
    await settle();
    expect(page.app.device.config()?.config.digital_ports).toEqual([]);
    expect(plot.lanes()).toEqual(before);
    expect(text("main")).toContain(sentence);
  });
});

describe("a picture that is older than the settings", () => {
  /** A at ±10 V now, and B switched on at ±2 V. */
  async function change(): Promise<void> {
    const next = hardwareConfig();
    next.config_revision = 4;
    Object.assign(next.config.channels[0] ?? {}, { range_mv: 1000 });
    Object.assign(next.config.channels[1] ?? {}, { enabled: true });
    next.config.digital_ports = [];
    page.sockets.current.event("hardware.config_applied", next);
    await settle();
    expect(page.app.device.config()?.config_revision).toBe(4);
  }

  const tags = (): string[] => plot.lanes().analog.map((lane) => lane.tag);
  const readings = (): string => text('[aria-label="Readings"]');

  it("keeps its range, rows and readings until a picture of the new settings comes", async () => {
    await open();
    await run();
    await wait(300);
    sendFrame(2500);
    await wait(300);
    const before = plot.lanes();
    await change();
    await wait(500);
    expect(plot.lanes()).toEqual(before);
    expect(readings()).toContain("2.50 Vpp");
    expect(readings()).not.toContain("B");

    // A frame of the old settings that was still on its way.
    sendFrame(2000);
    page.draw();
    await wait(500);
    expect(plot.lanes()).toEqual(before);

    sendFrame(1000, { ...AS_SET, clipHigh: 10_000, digitalMask: 0 }, 3);
    page.draw();
    await wait(100);
    expect(tags()).toEqual(["A 10x ±10 V", "B 10x ±10 V"]);
    expect(plot.lanes().digital).toHaveLength(0);
    expect(readings()).toContain("1.00 Vpp");
    expect(readings()).toContain("B 10x");
  });

  it("follows the settings as long as there is no picture", async () => {
    await open();
    await press("Run", "header");
    await change();
    expect(tags()).toEqual(["A 10x ±10 V", "B 1x ±2 V"]);
  });

  it("is a capture: Run keeps its scale until the first live picture", async () => {
    await open({ path: "/captures/cap-1", prepare: (lab) => serveCapture(lab, "cap-1") });
    await change();
    const before = plot.lanes();
    await press("Run", "header");
    expect(plot.lanes()).toEqual(before);
    expect(tags()).toEqual(["A 10x ±20 V"]);
  });
});

describe("Single", () => {
  it("becomes Cancel while it waits, but a double click does not cancel", async () => {
    await open();
    const answer = deferred();
    page.daemon.routes["POST /api/v1/capture"] = () => answer.promise;
    page.daemon.routes["POST /api/v1/capture/cancel"] = () => ({
      body: { request_id: "r", accepted: true },
    });
    await press("Single", "header");
    await press("Single", "header");
    expect(page.daemon.count("POST /api/v1/capture/cancel")).toBe(0);

    // Still the same double press, although the capture really waits.
    await wait(300);
    await press("Single", "header");
    expect(page.daemon.count("POST /api/v1/capture/cancel")).toBe(0);
    await wait(300);
    expect(status()).toBe("Waiting for trigger");
    await press("Cancel", "header");
    expect(page.daemon.last("POST /api/v1/capture/cancel").body?.["request_id"]).toBe(
      page.daemon.last("POST /api/v1/capture").body?.["request_id"],
    );
    answer.resolve(apiError("CaptureAborted", 499));
    await settle();
    expect(hasButton("Single", "header")).toBe(true);
    // The user asked for it, so it is not a problem.
    expect(text(".scope-banners")).toBe("");
    // The second half of a double click on Cancel must not start another one.
    const captures = page.daemon.count("POST /api/v1/capture");
    await press("Single", "header");
    expect(page.daemon.count("POST /api/v1/capture")).toBe(captures);
  });

  it("takes one capture for two presses, also when the first one is already done", async () => {
    await open();
    serveCapture(page, "cap-7");
    page.daemon.routes["POST /api/v1/capture"] = () => ({ body: captureResponse("cap-7") });
    await press("Single", "header");
    await wait(250);
    await press("Single", "header");
    expect(page.daemon.count("POST /api/v1/capture")).toBe(1);
    await wait(300);
    await press("Single", "header");
    expect(page.daemon.count("POST /api/v1/capture")).toBe(2);
  });

  it("opens the capture under its own address", async () => {
    await open();
    serveCapture(page, "cap-7");
    page.daemon.routes["POST /api/v1/capture"] = () => ({ body: captureResponse("cap-7") });
    await press("Single", "header");
    expect(location.pathname).toBe("/captures/cap-7");
    expect(status()).toMatch(/^Capture \d\d:\d\d:\d\d$/);
    expect(plot.frame?.binCount).toBe(3);
    expect(plot.mounts).toBe(1);
  });
});

describe("captures by address", () => {
  it("stops the preview while a capture is open, and Run goes back to the live view", async () => {
    await open();
    serveCapture(page, "cap-7");
    page.daemon.routes["POST /api/v1/capture"] = () => ({ body: captureResponse("cap-7") });
    await run();
    const sent = (): unknown[] => page.sockets.current.sent;
    await press("Single", "header");
    expect(location.pathname).toBe("/captures/cap-7");
    expect(sent().at(-1)).toEqual({ type: "subscribe", preview_enabled: false });
    // Only the capture of Single: pausing takes none.
    expect(page.daemon.count("POST /api/v1/capture")).toBe(1);

    await press("Run", "header");
    expect(location.pathname).toBe("/");
    expect(sent().at(-1)).toEqual({ type: "subscribe", preview_enabled: true });
    sendFrame();
    await settle();
    expect(status()).toBe("Live");
    expect(plot.frame?.binCount).toBe(2);
  });

  it("explains an unknown capture and leads back", async () => {
    const gone = () => apiError("CaptureNotFound", 404);
    await open({
      path: "/captures/cap-gone",
      prepare: ({ daemon }) => {
        daemon.routes["GET /api/v1/captures/cap-gone"] = gone;
        daemon.routes["GET /api/v1/captures/cap-gone/envelope"] = gone;
      },
    });
    expect(text("main")).toContain("Capture not found");
    expect(text("main")).toContain(
      "There is no capture with this address. It may have been deleted, because the oldest captures are removed at the storage limit.",
    );
    await press("Back to live view");
    expect(location.pathname).toBe("/");
    expect(text("main")).toContain("No signal yet");
  });
});

/** What the browser's Back button does. */
async function goTo(path: string): Promise<void> {
  window.history.replaceState(null, "", path);
  window.dispatchEvent(new PopStateEvent("popstate"));
  await settle();
}

describe("from one capture to another", () => {
  it("shows nothing of the first one, and can go back to it", async () => {
    await open({
      path: "/captures/cap-7",
      prepare: (prepared) => {
        serveCapture(prepared, "cap-7");
      },
    });
    const readings = (): string => text('[aria-label="Readings"]');
    expect(status()).toMatch(/^Capture \d/);
    expect(readings()).toContain("Vpp");
    const slow = deferred();
    page.daemon.routes["GET /api/v1/captures/cap-gone"] = () => slow.promise;
    page.daemon.routes["GET /api/v1/captures/cap-gone/envelope"] = () => slow.promise;
    document.querySelector<HTMLElement>('[data-tab="json"]')?.click();
    await goTo("/captures/cap-gone");
    const nothingOfTheFirst = (): void => {
      expect(readings()).not.toContain("Vpp");
      expect(text(".scope-inspector")).not.toContain("cap-7");
      expect(plot.frame).toBeNull();
    };
    expect(status()).toBe("Loading");
    nothingOfTheFirst();
    slow.resolve(apiError("CaptureNotFound", 404));
    await settle();
    expect(status()).toBe("No capture");
    nothingOfTheFirst();

    await goTo("/captures/cap-7");
    expect(status()).toMatch(/^Capture \d/);
    expect(text("main")).not.toContain("Capture not found");
    expect(plot.frame?.binCount).toBe(3);
  });

  it("asks for the details of a capture once", async () => {
    await open({
      path: "/captures/cap-7",
      prepare: (prepared) => {
        serveCapture(prepared, "cap-7");
      },
    });
    expect(page.daemon.count("GET /api/v1/captures/cap-7")).toBe(1);
    expect(plot.frame?.binCount).toBe(3);
  });
});

describe("Back", () => {
  /** Like Open in the Captures tab, whose virtual list has no rows in the test DOM. */
  const openFromList = async (): Promise<void> => {
    serveCapture(page, "cap-1");
    await goTo("/captures/cap-1");
  };
  const subscribed = (): unknown => page.sockets.current.sent.at(-1);

  it("runs the live view again if a capture was opened from it", async () => {
    await open();
    await run();
    await openFromList();
    expect(subscribed()).toEqual({ type: "subscribe", preview_enabled: false });
    await goTo("/");
    expect(subscribed()).toEqual({ type: "subscribe", preview_enabled: true });
    expect(status()).toBe("Live");
  });

  it("stays stopped after Stop", async () => {
    await open();
    serveCapture(page, "cap-9");
    page.daemon.routes["POST /api/v1/capture"] = () => ({ body: captureResponse("cap-9") });
    await run();
    await press("Stop");
    await openFromList();
    await goTo("/");
    expect(status()).toBe("Stopped");
  });

  it("runs the live view again after Single was pressed in it", async () => {
    await open();
    await run();
    serveCapture(page, "cap-7");
    page.daemon.routes["POST /api/v1/capture"] = () => ({ body: captureResponse("cap-7") });
    await press("Single", "header");
    await goTo("/");
    expect(subscribed()).toEqual({ type: "subscribe", preview_enabled: true });
    expect(status()).toBe("Live");
  });

  it("does not run after Single from a stopped view, nor claim there was no signal", async () => {
    await open();
    expect(text("main")).toContain("No signal yet");
    serveCapture(page, "cap-7");
    page.daemon.routes["POST /api/v1/capture"] = () => ({ body: captureResponse("cap-7") });
    await press("Single", "header");
    await goTo("/");
    expect(status()).toBe("Stopped");
    expect(subscribed()).not.toEqual({ type: "subscribe", preview_enabled: true });
    expect(text("main")).not.toContain("No signal yet");
    expect(text("main")).toContain("No picture");
  });

  it("stays stopped after Single, also when a capture was open before", async () => {
    await open();
    serveCapture(page, "cap-7");
    page.daemon.routes["POST /api/v1/capture"] = () => ({ body: captureResponse("cap-7") });
    await run();
    await openFromList();
    await press("Single", "header");
    expect(location.pathname).toBe("/captures/cap-7");
    await goTo("/");
    expect(status()).toBe("Stopped");
  });
});

describe("the ... menu", () => {
  it("keeps the focus while the lease counts down and while entries change", async () => {
    await open({ size: [360, 800] });
    page.sockets.current.event("lease.changed", lease(page.app.control.holderId));
    await settle();
    await press("More", "header");
    const entry = (name: string): HTMLButtonElement => button(name, '[role="menu"]');
    const theme = entry("Light or dark theme");
    theme.focus();
    await wait(2500);
    expect(document.activeElement).toBe(theme);
    page.sockets.current.event("hardware.released", {});
    await settle();
    expect(entry("Acquire USB").disabled).toBe(false);
    expect(document.activeElement).toBe(theme);
  });
});

describe("a button in the middle of the plot goes away", () => {
  const plotElement = (): Element | null => document.querySelector("[data-plot]");

  it("leaves the focus on the plot after Run", async () => {
    await open();
    const run = button("Run", "main");
    run.focus();
    run.click();
    await settle();
    expect(run.isConnected).toBe(false);
    expect(document.activeElement).toBe(plotElement());
  });

  it("moves the focus on to Cancel, and back to Single", async () => {
    const capture = deferred();
    await open({
      prepare: ({ daemon }) => {
        const answer = hardwareConfig();
        answer.config.trigger.mode = "normal";
        daemon.routes["GET /api/v1/config"] = () => ({ body: answer });
        daemon.routes["POST /api/v1/capture"] = () => capture.promise as Promise<never>;
      },
    });
    for (const [name, next] of [
      ["Single", "Cancel"],
      ["Cancel", "Single"],
    ] as const) {
      const control = button(name, "main");
      control.focus();
      control.click();
      await wait(1000);
      expect(control.isConnected, name).toBe(false);
      expect(document.activeElement, name).toBe(button(next, "main"));
      if (name === "Single") {
        page.daemon.routes["POST /api/v1/capture/cancel"] = () => {
          capture.resolve(apiError("CaptureAborted", 409));
          return { body: { cancelled: true } };
        };
      }
    }
  });

  it("does not take the focus from elsewhere", async () => {
    await open();
    const theme = document.querySelector<HTMLButtonElement>("header button");
    theme?.focus();
    button("Run", "main").click();
    await settle();
    expect(document.activeElement).toBe(theme);
  });
});

describe("inspector", () => {
  it("grows to half of an enlarged window, and keeps nothing per resize step", async () => {
    await open({ size: [1700, 900] });
    page.page.resize(1700, 900);
    await settle();
    setSize(2400, 900);
    page.page.resize(2400, 900);
    await settle();
    const seam = document.querySelector<HTMLElement>('[role="separator"]');
    expect(seam?.getAttribute("aria-valuemax")).toBe("1200");
    // Solid warns about a computation that nothing will ever dispose.
    const warn = vi.spyOn(console, "warn").mockImplementation(() => {});
    seam?.dispatchEvent(new KeyboardEvent("keydown", { key: "End", bubbles: true }));
    await settle();
    expect(seam?.getAttribute("aria-valuenow")).toBe("1200");
    expect(warn).not.toHaveBeenCalled();
    warn.mockRestore();
  });

  it("has the Close button of the drawer before the tab content", async () => {
    await open({ size: [1000, 700] });
    await press("Inspector", "header");
    const close = button("Close inspector");
    const panel = document.querySelector('[role="tabpanel"]') as HTMLElement;
    expect(panel.contains(close)).toBe(false);
    expect(close.compareDocumentPosition(panel) & Node.DOCUMENT_POSITION_FOLLOWING).not.toBe(0);
  });
});

describe("captures tab", () => {
  const row = '[aria-label="Captures"] [role="listitem"]';
  // The test DOM has no layout, and the list renders the rows that fit its height.
  beforeEach(() => vi.spyOn(HTMLElement.prototype, "clientHeight", "get").mockReturnValue(300));
  afterEach(() => vi.restoreAllMocks());

  it("reads the list again when it opens, and marks what is not saved", async () => {
    await open();
    page.daemon.routes["GET /api/v1/captures"] = () => ({
      body: {
        captures: [listItem("cap-2", { num_samples: 100, temporary: true, persisted: false })],
      },
    });
    await press("Captures");
    expect(text(row)).toContain("cap-2");
    expect(text(row)).toContain("NOT SAVED");
  });

  it("lists unsaved captures of agents and failed saves, not pictures of Stop", async () => {
    const unsaved = (id: string, extra: Record<string, unknown>) =>
      listItem(id, { num_samples: 100, temporary: true, persisted: false, ...extra });
    await open({
      prepare: ({ daemon }) => {
        daemon.routes["GET /api/v1/captures"] = () => ({
          body: {
            captures: [
              unsaved("cap-stop", { source: "ui" }),
              unsaved("cap-agent", { source: "agent" }),
              unsaved("cap-failed", { source: "ui", save_failed: true }),
            ],
          },
        });
      },
    });
    await press("Captures");
    const rows = [...document.querySelectorAll(row)].map((item) => item.textContent ?? "");
    expect(rows).toHaveLength(2);
    expect(rows.join()).not.toContain("cap-stop");
    for (const line of rows) {
      expect(line).toContain("NOT SAVED");
    }
  });

  it("dates a capture that is not from today, also in the names of its buttons", async () => {
    vi.setSystemTime(new Date(2026, 11, 30, 9, 0, 0));
    const taken = (id: string, ...when: [number, number, number]) =>
      listItem(id, {
        num_samples: 4096,
        captured_at_ns: new Date(...when, 14, 3, 22).getTime() * 1e6,
      });
    await open({
      prepare: ({ daemon }) => {
        daemon.routes["GET /api/v1/captures"] = () => ({
          body: {
            captures: [
              taken("cap-today", 2026, 11, 30),
              taken("cap-yesterday", 2026, 11, 29),
              taken("cap-last-year", 2025, 0, 5),
            ],
          },
        });
      },
    });
    await press("Captures");
    for (const when of ["14:03:22", "29 Dec 14:03:22", "5 Jan 2025 14:03:22"]) {
      expect(hasButton(`Open the capture of ${when}`, "aside")).toBe(true);
    }
    const line = [...document.querySelectorAll(row)].find((item) =>
      item.textContent?.includes("cap-yesterday"),
    );
    expect(line?.textContent).toContain("29 Dec 14:03:22 · 4,096 samples");
    expect(line?.querySelector('[title="cap-yesterday"]')).not.toBeNull();
  });

  it("says that the list did not arrive, and offers another try", async () => {
    let fine = false;
    await open({
      prepare: ({ daemon }) => {
        daemon.routes["GET /api/v1/captures"] = () =>
          fine
            ? { body: { captures: [listItem("cap-1", { num_samples: 100 })] } }
            : apiError("QueueFull", 503);
      },
    });
    await press("Captures");
    expect(text("aside")).toContain("No capture list");
    expect(status()).toBe("Stopped");
    fine = true;
    await press("Try again", "aside");
    expect(text(row)).toContain("cap-1");
  });
});

describe("Release USB", () => {
  it("asks first", async () => {
    await open();
    page.daemon.routes["POST /api/v1/hardware/release"] = () => ({
      body: { hardware_state: "released", released: true, message: "" },
    });
    const sent = (): number => page.daemon.count("POST /api/v1/hardware/release");
    await press("Release USB", "header");
    await press("Cancel", "dialog");
    expect(sent()).toBe(0);

    await press("Release USB", "header");
    await press("Release USB", "dialog");
    expect(sent()).toBe(1);
    expect(text(".scope-banners")).toContain("USB released.");
    expect(hasButton("Acquire USB", ".scope-banners")).toBe(true);
  });

  it("offers Acquire USB to nobody while someone else is in control", async () => {
    await open();
    page.daemon.routes["POST /api/v1/hardware/release"] = () => ({
      body: { hardware_state: "released", released: true, message: "" },
    });
    await press("Release USB", "header");
    await press("Release USB", "dialog");
    const banner = (): HTMLButtonElement => button("Acquire USB", ".scope-banners");
    expect(banner().disabled).toBe(false);

    page.sockets.current.event("lease.changed", lease("someone"));
    await settle();
    const top = button("Acquire USB", "header");
    expect(banner().disabled).toBe(true);
    expect(top.disabled).toBe(true);
    expect(banner().title).toBe("Someone else is in control");
    expect(banner().title).toBe(top.title);

    page.sockets.current.event("lease.changed", { lease: { mode: "observe" } });
    await settle();
    expect(banner().disabled).toBe(false);
  });
});

describe("waiting for the trigger", () => {
  it("says so on the plot while the live view has no picture yet", async () => {
    await open({
      prepare: ({ daemon }) => {
        const answer = hardwareConfig();
        answer.config.trigger.mode = "normal";
        daemon.routes["GET /api/v1/config"] = () => ({ body: answer });
      },
    });
    await press("Run", "header");
    expect(text("main")).toContain("Waiting for the signal");
    await wait(5000);
    expect(status()).toBe("Waiting for trigger");
    expect(text("main")).toContain("A picture appears as soon as the trigger happens.");
    expect(text("main")).not.toContain("Waiting for the signal");
    expect(text(".scope-banners")).toBe("");

    sendFrame();
    await wait(1000);
    expect(status()).toBe("Live");
    expect(text("main")).not.toContain("A picture appears");
  });
});

describe("USB when the lock changes hands", () => {
  it("says who is in the way when the release arrives too late", async () => {
    await open();
    page.daemon.routes["POST /api/v1/hardware/release"] = () => apiError("ManualLockActive", 409);
    await press("Release USB", "header");
    // The page has not heard of the new holder: it has to ask after the refusal.
    const held = lease("someone").lease;
    page.daemon.routes["GET /api/v1/lock"] = () => ({ body: held });
    const status = page.daemon.routes["GET /api/v1/status"];
    page.daemon.routes["GET /api/v1/status"] = (call) => {
      const answer = status?.(call) as { body: Record<string, unknown> };
      return { ...answer, body: { ...answer.body, lease: held } };
    };
    await press("Release USB", "dialog");
    await wait(100);
    expect(text(".scope-banners")).toContain("Someone else is in control.");
    expect(text(".scope-banners")).toContain("Captures, settings and USB are locked.");
    expect(text(".scope-banners")).not.toContain("USB released.");
    expect(button("Release USB", "header").disabled).toBe(true);
  });
});

describe("resizing", () => {
  it("keeps the plot, the open tab, and the focus through every display class", async () => {
    await open();
    await run();
    const tab = (): HTMLElement | null => document.querySelector('[data-tab="captures"]');
    tab()?.click();
    tab()?.focus();
    const seen: (string | undefined)[] = [];
    for (const [width, height] of [
      [1300, 800],
      [1000, 700],
      [700, 900],
      [360, 800],
      [800, 400],
      [1600, 900],
    ] as const) {
      setSize(width, height);
      await settle();
      const workspace = document.querySelector<HTMLElement>(".scope-workspace");
      seen.push(workspace?.dataset["class"]);
      expect(document.querySelector<HTMLElement>(".scope-inspector")?.hidden).toBe(false);
      expect(document.activeElement).toBe(tab());
      expect(tab()?.getAttribute("aria-selected")).toBe("true");
    }
    expect(seen).toEqual(["2", "3a", "3b", "4", "5", "1"]);
    expect(plot.mounts).toBe(1);
  });
});

describe("problems", () => {
  it("shows an error code that this build does not know, with what a bug report needs", async () => {
    await open();
    page.daemon.routes["POST /api/v1/capture"] = () => apiError("BrandNewError", 500);
    await press("Single", "header");
    expect(text(".scope-banners")).toContain("Something went wrong.");
    expect(text(".scope-banners details")).toContain("Code: BrandNewError");
    expect(text(".scope-banners details")).toContain("Correlation ID: c");
    await press("Dismiss");
    expect(text(".scope-banners")).toBe("");
  });

  it("marks the picture as old while reconnecting", async () => {
    await open();
    await run();
    page.daemon.routes["GET /api/v1/status"] = () => Promise.reject(new TypeError("offline"));
    page.sockets.current.drop();
    await settle();
    expect(text(".scope-banners")).toContain("Stale data — reconnecting...");
    expect(text("main")).toContain("Old data");
    expect(plot.frame?.binCount).toBe(2);
  });

  it("names a refused page address, also after the page was live", async () => {
    await open();
    page.daemon.routes["POST /api/v1/auth/ws-ticket"] = () => apiError("ForbiddenOrigin", 403);
    for (const delay of [500, 1000, 2000]) {
      page.sockets.current.drop();
      await wait(delay);
      await settle();
    }
    expect(text(".scope-banners")).toContain("Page address not allowed.");
    expect(text(".scope-banners")).toContain("allowed_origins");
    expect(text(".scope-banners")).not.toContain("does not answer");
  });

  it("says when display settings were not usable", async () => {
    await open({
      prepare: ({ daemon }) => {
        daemon.routes["GET /api/v1/ui-config"] = () => ({
          body: { ...uiConfig(), theme: "purple" },
        });
      },
    });
    expect(text(".scope-banners")).toContain("Some display settings were not used.");
    expect(document.documentElement.dataset["theme"]).toBe("dark");
  });

  it("names unknown ui.json keys and follows a live edit of the file", async () => {
    let unknown = ["colour"];
    await open({
      prepare: ({ daemon }) => {
        daemon.routes["GET /api/v1/ui-config"] = () => ({
          body: { ...uiConfig(), unknown_keys: unknown },
        });
      },
    });
    const banner = "config/ui.json has settings that scoped does not know: colour.";
    const edit = async (keys: string[]): Promise<void> => {
      unknown = keys;
      page.sockets.current.event("config.changed", { target: "ui" });
      await settle();
    };
    expect(text(".scope-banners")).toContain(banner);
    await edit([]);
    expect(text(".scope-banners")).toBe("");
    await edit(["colour"]);
    await press("Dismiss");
    expect(text(".scope-banners")).toBe("");
    // Gone and back again is news again.
    await edit([]);
    await edit(["colour"]);
    expect(text(".scope-banners")).toContain(banner);
  });

  const banners = (): number => document.querySelectorAll(".scope-banners [data-list] > *").length;
  const reject = async (field_path: string, target = "ui"): Promise<void> => {
    page.sockets.current.event("config.rejected", { target, field_path, reason: "bad value" });
    await settle();
  };

  it("says once what is wrong with ui.json, until the file is accepted", async () => {
    let unknown: string[] = ["colour"];
    await open({
      prepare: ({ daemon }) => {
        daemon.routes["GET /api/v1/ui-config"] = () => ({
          body: { ...uiConfig(), unknown_keys: unknown },
        });
      },
    });
    await reject("ui.stream_max_fps");
    // What the old file got wrong does not matter while the new one is refused.
    expect(banners()).toBe(1);
    expect(text(".scope-banners")).toContain(
      'scoped did not accept "stream_max_fps" in config/ui.json. It keeps the settings it had before.',
    );
    expect(text(".scope-banners")).not.toContain("default values");

    await reject("ui");
    expect(banners()).toBe(1);
    expect(text(".scope-banners")).toContain("scoped could not use config/ui.json.");

    // The old problem does not flash up while the new settings are on their way.
    unknown = [];
    const slow = deferred();
    page.daemon.routes["GET /api/v1/ui-config"] = () => slow.promise;
    page.sockets.current.event("config.changed", { target: "ui", diffs: [] });
    await settle();
    expect(banners()).toBe(0);
    slow.resolve({ body: { ...uiConfig(), unknown_keys: ["zoom"] } });
    await settle();
    expect(text(".scope-banners")).toContain("zoom");
  });

  it("names the other settings files and settings", async () => {
    await open();
    await reject("user", "system");
    expect(text(".scope-banners")).toContain("scoped could not use config/user.config.json.");
    await press("Dismiss");
    await reject("config.watch_poll_ms", "system");
    expect(text(".scope-banners")).toContain(
      'scoped did not accept the config setting "watch_poll_ms". It keeps the settings it had before.',
    );
  });

  it("names the capture that was not saved, until a later one is saved", async () => {
    await open();
    const at = new Date(2026, 0, 1, 14, 2, 18).getTime() * 1e6;
    page.sockets.current.event("capture.ready", {
      capture_id: "c1",
      metadata: { ...captureResponse("c1").metadata, captured_at_ns: at },
      source: "ui",
    });
    page.sockets.current.event("capture.failed", {
      capture_id: "c1",
      error: {
        code: "PersistenceFailed",
        message: "denied",
        source: "test",
        severity: "degraded",
        correlation_id: "c",
      },
    });
    await settle();
    expect(text(".scope-banners")).toContain(
      "The capture of 14:02:18 is in memory but was not written to disk. Check the disk space and the folder permissions.",
    );
    page.sockets.current.event("capture.persisted", { capture_id: "c2" });
    await settle();
    expect(banners()).toBe(0);
  });

  it("says why there is no digital row", async () => {
    await open({
      prepare: ({ daemon }) => {
        const off = hardwareConfig();
        off.config.digital_ports = [];
        daemon.routes["GET /api/v1/config"] = () => ({ body: off });
      },
    });
    await press("Run", "header");
    sendFrame(0, { ...AS_SET, digitalMask: 0 });
    await settle();
    await press("Digital");
    expect(text("main")).toContain("No digital row to show");
    expect(text("main")).toContain("No digital port is on; switch one on under HW Config.");
  });

  it("shows a page with a way out when a view crashes", async () => {
    const log = vi.spyOn(console, "error").mockImplementation(() => {});
    await open({
      prepare: (prepared) => {
        // A configuration that no daemon would send.
        prepared.daemon.routes["GET /api/v1/config"] = () => ({
          body: { config_revision: 1, config: { channels: 5 } },
        });
      },
    });
    expect(text()).toContain("This page stopped working");
    expect(hasButton("Reload")).toBe(true);
    log.mockRestore();
  });
});

describe("token dialog", () => {
  async function submit(token: string): Promise<void> {
    const input = document.querySelector<HTMLInputElement>("dialog input");
    if (input === null) {
      throw new Error("no token dialog");
    }
    input.value = token;
    input.form?.dispatchEvent(new Event("submit", { bubbles: true, cancelable: true }));
    await settle();
  }

  it("asks again after a wrong token, and never stores or shows it", async () => {
    const store = vi.spyOn(Storage.prototype, "setItem");
    await open({
      prepare: ({ daemon }) => {
        daemon.token = "s3cret-token";
      },
    });
    expect(document.querySelector("dialog input")?.getAttribute("type")).toBe("password");
    await submit("wrong-token");
    expect(text("dialog [role=alert]")).toContain("This token is wrong.");

    await submit("s3cret-token");
    page.sockets.current.hello();
    await settle();
    expect(document.querySelector("dialog")).toBeNull();
    expect(status()).toBe("Stopped");
    const written = JSON.stringify([store.mock.calls, page.storage.writes, { ...sessionStorage }]);
    expect(written).not.toMatch(/(s3cret|wrong)-token/);
    expect(location.href + document.body.innerHTML).not.toContain("s3cret-token");
    store.mockRestore();
  });
});
