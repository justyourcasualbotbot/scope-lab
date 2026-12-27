// @vitest-environment happy-dom
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { apiError, deferred, type Reply } from "../contract/fakes";
import { openPage, press, settle, text, wait } from "./app_page";
import { tab, withMeasurements } from "./measure_page";

vi.mock("../../src/ui-kit/plot/index", () => import("./plot_stub"));

type Page = Awaited<ReturnType<typeof openPage>>;
let page: Page;

const RAW = "GET /api/v1/captures/cap-1/raw";
/** More digits than a number in the browser can hold. */
const SIDECAR = '{"capture_id":"cap-1","captured_at_ns":1789000000123456789}';
const BIN = "0123456789";

let saved: { name: string; blob: Blob }[] = [];
let revoked: string[] = [];
const blobs = new Map<string, Blob>();

const files = (part: string | null): Reply => ({ body: part === "json" ? SIDECAR : BIN });
const calls = () => page.daemon.calls.filter((call) => call.path.endsWith("/raw"));
const statuses = (): string => text('[data-testid="download"]');

async function open(path = "/captures/cap-1"): Promise<Page> {
  page = await openPage({ path, prepare: withMeasurements(["cap-1", "cap-2"]) });
  page.daemon.routes[RAW] = (call) => files(call.query.get("part"));
  await tab("JSON");
  return page;
}

/** The answers that the test gives later. */
function hold(): (reply: Reply) => Promise<void> {
  const later = deferred();
  page.daemon.routes[RAW] = () => later.promise;
  return async (reply) => {
    later.resolve(reply);
    await settle();
  };
}

async function contents(): Promise<[string, string][]> {
  return Promise.all(saved.map(async ({ name, blob }) => [name, await blob.text()] as const)).then(
    (all) => all.map(([name, content]) => [name, content]),
  );
}

beforeEach(() => {
  vi.useFakeTimers();
  localStorage.clear();
  saved = [];
  revoked = [];
  let count = 0;
  vi.spyOn(URL, "createObjectURL").mockImplementation((blob) => {
    const url = `blob:${++count}`;
    blobs.set(url, blob as Blob);
    return url;
  });
  vi.spyOn(URL, "revokeObjectURL").mockImplementation((url) => void revoked.push(url));
  vi.spyOn(HTMLAnchorElement.prototype, "click").mockImplementation(function (
    this: HTMLAnchorElement,
  ) {
    const blob = blobs.get(this.href);
    if (this.download !== "" && blob) saved.push({ name: this.download, blob });
  });
});
afterEach(() => {
  page.dispose();
  vi.useRealTimers();
  vi.restoreAllMocks();
});

describe("download", () => {
  it("saves both files under the capture's name, byte for byte, and frees the URLs", async () => {
    await open();
    await press("Data (.bin)");
    await press("Description (.json)");
    await wait(2000);
    expect(await contents()).toEqual([
      ["cap-1.bin", BIN],
      ["cap-1.json", SIDECAR],
    ]);
    expect(revoked).toEqual(["blob:1", "blob:2"]);
    expect(statuses()).not.toContain("downloading");
    expect(statuses()).toContain("scope-cli export");
  });

  it("works with a token", async () => {
    page = await openPage({
      path: "/captures/cap-1",
      prepare: (next) => {
        withMeasurements()(next);
        next.daemon.token = "secret";
      },
    });
    page.daemon.routes[RAW] = (call) => files(call.query.get("part"));
    await page.app.connection.submitToken("secret");
    await settle();
    page.sockets.current.hello();
    await settle();
    await tab("JSON");
    await press("Data (.bin)");
    expect(calls()[0]?.headers["Authorization"]).toBe("Bearer secret");
    expect(saved).toHaveLength(1);
  });

  it("shows that it runs, asks once, and can be cancelled", async () => {
    await open();
    const give = hold();
    await press("Data (.bin)");
    await press("Data (.bin)");
    expect(calls()).toHaveLength(1);
    expect(statuses()).toContain("cap-1.bin: downloading");
    await press("Cancel", '[data-testid="download"]');
    expect(calls()[0]?.signal.aborted).toBe(true);
    await give(files("bin"));
    expect(saved).toHaveLength(0);
    expect(statuses()).not.toContain("cap-1.bin");
  });

  it("finishes under its own name after another capture was chosen, also from another tab", async () => {
    await open();
    const give = hold();
    await press("Data (.bin)");
    window.history.pushState(null, "", "/captures/cap-2");
    window.dispatchEvent(new PopStateEvent("popstate"));
    await tab("Captures");
    await tab("JSON");
    expect(statuses()).toContain("cap-1.bin: downloading");
    await give(files("bin"));
    expect(saved.map((file) => file.name)).toEqual(["cap-1.bin"]);
  });

  it("says inline why it failed, also in the live view, until it is dismissed or retried", async () => {
    await open();
    page.daemon.routes[RAW] = () => apiError("CaptureNotFound", 404);
    await press("Data (.bin)");
    expect(statuses()).toContain("cap-1.bin: Capture not found.");
    expect(document.querySelector(".scope-toast")).toBeNull();
    page.daemon.routes[RAW] = () => files("bin");
    await press("Data (.bin)");
    expect(statuses()).not.toContain("Capture not found");
    page.daemon.routes[RAW] = () => apiError("IoError", 500);
    await press("Description (.json)");
    await press("Dismiss", '[data-testid="download"]');
    expect(statuses()).not.toContain("cap-1.json");
  });

  it("is offered only for a capture on screen", async () => {
    await open("/");
    expect(document.querySelector('[data-testid="download"]')).toBeNull();
  });
});
