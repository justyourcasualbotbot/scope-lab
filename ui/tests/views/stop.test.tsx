// @vitest-environment happy-dom
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { apiError, deferred, previewFrame } from "../contract/fakes";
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

/** Stop while the trigger does not come, or before the first picture. */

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

const waitsForTrigger = (mode: "normal" | "auto" = "normal") => ({
  prepare: ({
    daemon,
  }: Parameters<NonNullable<Parameters<typeof openPage>[0]>["prepare"] & {}>[0]) => {
    const answer = hardwareConfig();
    answer.config.trigger.mode = mode;
    daemon.routes["GET /api/v1/config"] = () => ({ body: answer });
    daemon.routes["POST /api/v1/capture/cancel"] = () => ({
      body: { request_id: "r", accepted: true },
    });
  },
});

describe("Stop before the first picture", () => {
  const noPicture = (): void => {
    expect(text("main")).toContain("No signal yet");
    expect(text("main")).not.toContain("Loading the capture");
    expect(text("body")).not.toContain("last live picture");
    expect(hasButton("Run", '[aria-label="Waveform"]')).toBe(true);
    expect(hasButton("Single", '[aria-label="Waveform"]')).toBe(true);
    expect(status()).toBe("Stopped");
  };

  it("says that the trigger did not happen, and takes no capture", async () => {
    await open(waitsForTrigger());
    await press("Run", "header");
    await wait(5000);
    expect(status()).toBe("Waiting for trigger");
    await press("Stop", "header");
    noPicture();
    expect(text("main")).toContain("the trigger did not happen in time");
    expect(page.daemon.count("POST /api/v1/capture")).toBe(0);
    // Again, and also in the class that has no view bar.
    await press("Run", "header");
    await wait(5000);
    await press("Stop", "header");
    setSize(640, 360);
    await settle();
    noPicture();
    expect(text(".scope-banners")).toBe("");
  });

  it("says that the capture is being taken, not loaded", async () => {
    await open(waitsForTrigger());
    page.daemon.routes["POST /api/v1/capture"] = () => deferred().promise;
    await press("Run", "header");
    await press("Stop", "header");
    expect(text("main")).toContain("Taking the capture");
    expect(text("main")).not.toContain("Loading");
  });

  it("says why a capture gave none, and forgets the picture of the run before", async () => {
    await open(waitsForTrigger());
    await run();
    serveCapture(page, "cap-9");
    page.daemon.routes["POST /api/v1/capture"] = () => ({ body: captureResponse("cap-9") });
    await press("Stop", "header");
    const late = deferred();
    page.daemon.routes["POST /api/v1/capture"] = () => late.promise;
    await press("Run", "header");
    await press("Stop", "header");
    late.resolve(apiError("CaptureTimeout", 504));
    await settle();
    noPicture();
    expect(text("main")).toContain("the trigger did not happen in time");
  });

  it("names a lost connection", async () => {
    await open();
    await press("Run", "header");
    page.sockets.current.drop();
    await settle();
    await press("Stop", "header");
    // Back again, the page says what happened to the last Stop.
    await wait(500);
    page.sockets.current.hello("ws-2");
    await settle();
    expect(status()).toBe("Stopped");
    expect(text("main")).toContain("the connection was lost");
    expect(page.daemon.count("POST /api/v1/capture")).toBe(0);
  });

  it("names someone else in control", async () => {
    await open();
    await press("Run", "header");
    page.sockets.current.event("lease.changed", lease("someone"));
    await settle();
    await press("Stop", "header");
    expect(text("main")).toContain("someone else was in control");
    expect(text("body")).not.toContain("last live picture");
    expect(text("main")).not.toContain("Loading the capture");
  });
});

describe("Stop while the trigger does not come", () => {
  it("keeps an earlier picture and freezes it at once", async () => {
    await open(waitsForTrigger());
    await run();
    await wait(5000);
    expect(status()).toBe("Waiting for trigger");
    await press("Stop", "header");
    await wait(1000);
    expect(status()).toBe("Stopped");
    expect(page.daemon.count("POST /api/v1/capture")).toBe(0);
    expect(text("main")).toContain(
      "This is the last live picture, not a capture, because the trigger did not happen in time.",
    );
  });

  /**
   * Stop takes its capture because the page has not noticed the wait yet. With
   * `aborted` the daemon ends it, some time after the cancel.
   */
  async function stopDuringCapture(cancelled?: Page["daemon"]["routes"][string]) {
    await open(waitsForTrigger());
    const first = deferred();
    let captures = 0;
    serveCapture(page, "cap-2");
    page.daemon.routes["POST /api/v1/capture"] = () => {
      captures += 1;
      return captures === 1 ? first.promise : { body: captureResponse("cap-2") };
    };
    if (cancelled) page.daemon.routes["POST /api/v1/capture/cancel"] = cancelled;
    await run();
    await press("Stop", "header");
    await wait(1000);
    expect(status()).toBe("Stopped");
    expect(hasButton("Cancel")).toBe(false);
    expect(button("Single", "header").getAttribute("aria-busy")).toBeNull();
    return {
      aborted: async (): Promise<void> => {
        first.resolve(apiError("CaptureAborted", 499));
        await settle();
      },
    };
  }
  const captures = (): number => page.daemon.count("POST /api/v1/capture");

  it("never looks like waiting, and Single takes over", async () => {
    const { aborted } = await stopDuringCapture();
    await press("Single", "header");
    expect(captures()).toBe(1);
    await aborted();
    expect(captures()).toBe(2);
    expect(page.daemon.count("POST /api/v1/capture/cancel")).toBe(1);
    expect(location.pathname).toBe("/captures/cap-2");
    expect(text(".scope-banners")).toBe("");
  });

  it("says what became of its picture when Single fails as well", async () => {
    const { aborted } = await stopDuringCapture();
    page.daemon.routes["POST /api/v1/capture"] = () => apiError("CaptureTimeout", 504);
    await press("Single", "header");
    await aborted();
    expect(text("main")).toContain(
      "the last live picture, not a capture, because Single was pressed.",
    );
  });

  it("says at once when Single cannot take over", async () => {
    await stopDuringCapture(() => apiError("Internal", 500));
    await press("Single", "header");
    await wait(300);
    expect(text(".scope-banners")).not.toBe("");
    expect(captures()).toBe(1);
  });

  it("takes no capture that Run has overtaken", async () => {
    const { aborted } = await stopDuringCapture();
    for (const name of ["Run", "Stop", "Run"]) await press(name, "header");
    await aborted();
    sendFrame();
    await settle();
    expect(captures()).toBe(1);
    expect(status()).toBe("Live");
  });

  it("lets Run win over a Single that had no capture yet", async () => {
    const { aborted } = await stopDuringCapture();
    for (const name of ["Single", "Run"]) await press(name, "header");
    await aborted();
    sendFrame();
    await settle();
    expect(captures()).toBe(1);
    expect(status()).toBe("Live");
    expect(location.pathname).toBe("/");
  });

  it("ends the capture of Stop with Run, also after Single could not", async () => {
    let refuse = true;
    await stopDuringCapture(() => {
      if (refuse) return apiError("Internal", 500);
      return { body: { request_id: "r", accepted: true } };
    });
    await press("Single", "header");
    refuse = false;
    await press("Run", "header");
    expect(page.daemon.count("POST /api/v1/capture/cancel")).toBe(2);
  });

  it("lets Single win over a second Stop", async () => {
    const { aborted } = await stopDuringCapture();
    for (const name of ["Run", "Stop", "Single"]) await press(name, "header");
    await aborted();
    expect(captures()).toBe(2);
    expect(location.pathname).toBe("/captures/cap-2");
  });

  it("gives way to Run, and Stop again takes a new capture", async () => {
    const { aborted } = await stopDuringCapture();
    await press("Run", "header");
    await aborted();
    sendFrame();
    await settle();
    expect(status()).toBe("Live");
    await press("Stop", "header");
    expect(location.pathname).toBe("/");
    expect(plot.frame?.binCount).toBe(3);
    expect(text(".scope-banners")).toBe("");
  });
});
