// @vitest-environment happy-dom
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { previewFrame } from "../contract/fakes";
import { button, hasButton, openPage, plot, press, setSize, settle, text, wait } from "./app_page";
import { serveLongCapture, WHOLE } from "./long_capture";

vi.mock("../../src/ui-kit/plot/index", () => import("./plot_stub"));

type Page = Awaited<ReturnType<typeof openPage>>;
let page: Page;
let copied = "";

async function openCapture(options: { size?: [number, number] } = {}): Promise<void> {
  page = await openPage({ path: "/captures/cap-long", prepare: serveLongCapture, ...options });
}

const readings = (): string => text('[aria-label="Readings"]');
const chips = (): string[] =>
  [...document.querySelectorAll('[aria-label="Readings"] li')].map((li) =>
    (li.textContent ?? "").trim(),
  );
const time = () => plot.props.cursors ?? null;
const voltage = () => plot.props.voltageCursors ?? null;

async function copy(): Promise<string[]> {
  copied = "";
  await press("Copy");
  return copied.split("\n");
}

beforeEach(() => {
  vi.useFakeTimers();
  localStorage.clear();
  Object.defineProperty(navigator, "clipboard", {
    configurable: true,
    value: {
      async writeText(value: string): Promise<void> {
        copied = value;
      },
    },
  });
});
afterEach(() => {
  page.dispose();
  vi.useRealTimers();
});

describe("time cursors", () => {
  it("appear at a third and two thirds of what is on screen, and keep their time", async () => {
    await openCapture();
    expect(time()).toBeNull();
    await press("Zoom in");
    const view = plot.props.view as { tStartNs: number; tEndNs: number };
    await press("T1 T2");
    const third = (view.tEndNs - view.tStartNs) / 3;
    expect(time()?.t1Ns).toBeCloseTo(view.tStartNs + third);
    expect(time()?.t2Ns).toBeCloseTo(view.tEndNs - third);
    const placed = time();
    await press("Zoom in");
    await press("Fit");
    expect(time()).toEqual(placed);

    await press("T1 T2");
    expect(time()).toBeNull();
    expect(readings()).not.toContain("Δt");
  });

  it("show the difference and its frequency, in the unit that fits", async () => {
    await openCapture();
    await press("T1 T2");
    plot.props.onCursorMove?.("T1", 0);
    plot.props.onCursorMove?.("T2", 1250);
    expect(chips()).toContain("Δt 1.250 µs");
    expect(chips()).toContain("1/Δt 800.0 kHz");
    plot.props.onCursorMove?.("T2", -40);
    expect(chips()).toContain("Δt −40.00 ns");
    expect(chips()).toContain("1/Δt 25.00 MHz");
    plot.props.onCursorMove?.("T2", 0);
    expect(chips()).toContain("Δt 0 ns");
    expect(chips()).toContain("1/Δt –");
  });

  it("do not touch the channel chips while they are dragged", async () => {
    await openCapture();
    await press("T1 T2");
    await press("V1 V2");
    const channel = [...document.querySelectorAll('[aria-label="Readings"] li')].slice(0, 2);
    const changes = vi.fn();
    const observer = new MutationObserver(changes);
    for (const chip of channel) {
      observer.observe(chip, { subtree: true, childList: true, characterData: true });
    }
    for (let step = 0; step < 20; step += 1) {
      plot.props.onCursorMove?.("T1", step * 100);
      plot.props.onCursorMove?.("V1", step / 10);
    }
    await settle();
    observer.disconnect();
    expect(changes).not.toHaveBeenCalled();
    expect([...document.querySelectorAll('[aria-label="Readings"] li')].slice(0, 2)).toEqual(
      channel,
    );
  });

  it("come back into sight on a picture that they are outside of", async () => {
    await openCapture();
    await press("T1 T2");
    plot.props.onCursorMove?.("T1", 500_000);
    await press("Run", "header");
    // A live picture of 1 µs.
    const buffer = previewFrame(1);
    new DataView(buffer).setBigInt64(24, 0n, true);
    page.sockets.current.binary(buffer);
    page.draw();
    await settle();
    const frame = plot.frame as { tStartNs: number; tEndNs: number };
    expect(time()?.t1Ns).toBeGreaterThanOrEqual(frame.tStartNs);
    expect(time()?.t2Ns).toBeLessThanOrEqual(frame.tEndNs);
    expect(button("T1 T2").getAttribute("aria-pressed")).toBe("true");
  });
});

describe("voltage cursors", () => {
  it("start on the first channel shown, and can move to another", async () => {
    await openCapture();
    await press("V1 V2");
    expect(voltage()?.channel).toBe("A");
    expect(voltage()?.v1Volts).toBeCloseTo(-20 / 3);
    expect(voltage()?.v2Volts).toBeCloseTo(20 / 3);
    expect(chips()).toContain("ΔV A 13.33 V");
    plot.props.onCursorMove?.("V1", 1);
    plot.props.onCursorMove?.("V2", 1.25);
    expect(chips()).toContain("ΔV A 250.0 mV");

    const choice = document.querySelector('[aria-label="View"] select') as HTMLSelectElement;
    choice.value = "B";
    choice.dispatchEvent(new Event("change", { bubbles: true }));
    await settle();
    // The values fit the range of B, so they stay.
    expect(voltage()).toEqual({ channel: "B", v1Volts: 1, v2Volts: 1.25 });
  });

  it("need an analog channel on screen", async () => {
    await openCapture();
    await press("V1 V2");
    await press("Digital");
    expect(voltage()).toBeNull();
    expect(button("V1 V2").getAttribute("aria-disabled")).toBe("true");
    expect(button("V1 V2").title).toBe("V1 and V2 need an analog channel on screen.");
    expect(readings()).not.toContain("ΔV");
    await press("MSO");
    expect(voltage()?.channel).toBe("A");
  });

  it("go to the first channel when theirs disappears, placed anew if they do not fit", async () => {
    await openCapture();
    await press("V1 V2");
    const choice = document.querySelector('[aria-label="View"] select') as HTMLSelectElement;
    choice.value = "B";
    choice.dispatchEvent(new Event("change", { bubbles: true }));
    plot.props.onCursorMove?.("V1", 19);
    // The live configuration has only A on. The capture stays until the first live picture.
    await press("Run", "header");
    await wait(100);
    expect(voltage()?.channel).toBe("B");
    page.sockets.current.binary(previewFrame(1));
    page.draw();
    await wait(100);
    expect(voltage()).toEqual({ channel: "A", v1Volts: 19, v2Volts: expect.any(Number) });
    expect(document.querySelector('[aria-label="View"] select')).toBeNull();
  });
});

describe("voltage cursors from one capture to another", () => {
  it("keep their channel while the next one is still loading", async () => {
    await openCapture();
    serveLongCapture(page, "cap-next");
    await press("V1 V2");
    const choice = document.querySelector('[aria-label="View"] select') as HTMLSelectElement;
    choice.value = "B";
    choice.dispatchEvent(new Event("change", { bubbles: true }));
    window.history.replaceState(null, "", "/captures/cap-next");
    window.dispatchEvent(new PopStateEvent("popstate"));
    await settle();
    expect(voltage()?.channel).toBe("B");
  });
});

describe("Copy", () => {
  it("copies every reading and the places of the cursors", async () => {
    await openCapture();
    await press("T1 T2");
    await press("V1 V2");
    plot.props.onCursorMove?.("T1", 1000);
    plot.props.onCursorMove?.("T2", 3000);
    plot.props.onCursorMove?.("V1", -1);
    plot.props.onCursorMove?.("V2", 1);
    expect(await copy()).toEqual([
      "A 10x: 2.00 Vpp",
      "B 10x: 2.00 Vpp",
      "T1: 1.000 µs",
      "T2: 3.000 µs",
      // With a plain minus, which spreadsheets read as a number.
      "V1 A: -1.000 V",
      "V2 A: 1.000 V",
      "Δt: 2.000 µs",
      "1/Δt: 500.0 kHz",
      "ΔV A: 2.000 V",
    ]);
  });

  it("keeps room for the longest value in a chosen unit, so that nothing moves", async () => {
    for (const units of ["ns", "us", "ms", "s"]) {
      await openCapture();
      const config = page.daemon.routes["GET /api/v1/ui-config"] as () => {
        body: Record<string, unknown>;
      };
      page.daemon.routes["GET /api/v1/ui-config"] = () => ({
        body: { ...config().body, ruler_units: units },
      });
      page.sockets.current.event("config.changed", { target: "ui" });
      await wait(1000);
      await press("T1 T2");
      const value = (): HTMLElement =>
        [...document.querySelectorAll<HTMLElement>('[aria-label="Readings"] li')]
          .find((chip) => chip.textContent?.startsWith("Δt"))
          ?.querySelector("span") as HTMLElement;
      // From a few samples to the whole capture, both ways.
      for (const delta of [-40, 40, 1250, -999_990]) {
        plot.props.onCursorMove?.("T1", 0);
        plot.props.onCursorMove?.("T2", delta);
        const room = Number.parseInt(value().style.minWidth, 10);
        expect(value().textContent?.length, `${units} ${delta}`).toBeLessThanOrEqual(room);
      }
      page.dispose();
    }
    await openCapture();
  });

  it("uses the time unit of the ruler_units setting", async () => {
    await openCapture();
    const config = page.daemon.routes["GET /api/v1/ui-config"] as () => {
      body: Record<string, unknown>;
    };
    page.daemon.routes["GET /api/v1/ui-config"] = () => ({
      body: { ...config().body, ruler_units: "ms" },
    });
    page.sockets.current.event("config.changed", { target: "ui" });
    await wait(1000);
    await press("T1 T2");
    plot.props.onCursorMove?.("T1", 0);
    plot.props.onCursorMove?.("T2", 2000);
    expect(chips()).toContain("Δt 0.002000 ms");
  });
});

describe("in each display class", () => {
  const bar = '[aria-label="View"]';
  const menu = async (): Promise<string[]> => {
    await press("More");
    return [...document.querySelectorAll('[role="menu"] button')].map(
      (item) => item.textContent ?? "",
    );
  };

  it.each([
    [1600, 900],
    [1280, 720],
    [1024, 768],
    [700, 900],
  ])("has the view bar and Copy at %i x %i", async (width, height) => {
    await openCapture({ size: [width, height] });
    for (const name of ["Full", "Agent view", "T1 T2", "V1 V2", "Zoom out", "Zoom in", "Fit"]) {
      expect(hasButton(name, bar), name).toBe(true);
    }
    expect(hasButton("Copy", '[aria-label="Readings"]')).toBe(true);
  });

  it("moves Copy into the menu on a phone", async () => {
    await openCapture({ size: [390, 800] });
    expect(hasButton("Zoom in", bar)).toBe(true);
    expect(hasButton("Fill the screen with the waveform", bar)).toBe(true);
    expect(hasButton("Copy")).toBe(false);
    expect(await menu()).toContain("Copy readings");
  });

  it("has no bar on a phone held sideways: the menu does it all", async () => {
    await openCapture({ size: [800, 480] });
    expect(document.querySelector(bar)).toBeNull();
    const items = await menu();
    for (const name of ["Zoom in", "Zoom out", "Fit the whole capture", "Agent view"]) {
      expect(items).toContain(name);
    }
    await press("Cursors T1 T2");
    expect(time()).not.toBeNull();
    await press("More");
    await press("Cursors V1 V2");
    await press("More");
    await press("V1 V2 on channel B");
    expect(voltage()?.channel).toBe("B");
    await press("More");
    await press("Zoom in");
    expect(plot.props.view).not.toBeNull();
    await press("More");
    await press("Fit the whole capture");
    expect(plot.props.view).toBeNull();
    expect(plot.props.viewLimits?.bounds).toEqual(WHOLE);
  });

  it.each([
    ["Fit", 800, 480],
    ["Copy", 390, 800],
  ])("hands the focus of %s to the menu when it goes there", async (name, width, height) => {
    await openCapture();
    button(name).focus();
    setSize(width, height);
    await settle();
    expect(document.activeElement).toBe(button("More"));
  });

  it("says in the menu why zoom is off", async () => {
    page = await openPage({ size: [800, 480] });
    await press("More");
    expect(button("Zoom in").disabled).toBe(true);
    expect(text('[role="menu"]')).toContain("Zoom works on a capture. Press Single or Stop.");
  });

  it("marks T1 T2 as on in the menu before there is a picture to place them on", async () => {
    page = await openPage({ size: [800, 480] });
    await press("More");
    await press("Cursors T1 T2");
    await press("More");
    expect(button("Cursors T1 T2").getAttribute("aria-checked")).toBe("true");
  });
});
