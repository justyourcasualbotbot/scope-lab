import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { ok, type Result } from "ws-error-typescript";
import { createPendingCommands } from "../../src/state/pending_commands";
import type { ClientError } from "../../src/types/index";
import {
  apiError,
  config,
  deferred,
  fakeTimers,
  flush,
  harness,
  metadata,
  previewFrame,
} from "./fakes";

beforeEach(() => vi.useFakeTimers());
afterEach(() => vi.useRealTimers());

const captured = (id: string) => () => ({
  body: { capture_id: id, metadata: metadata(id) },
});

describe("pending commands", () => {
  it("ends a command at its timeout and drops the late answer", async () => {
    const log = vi.fn();
    const pending = createPendingCommands({ timers: fakeTimers, log });
    let answer: (result: Result<number, ClientError>) => void = () => {};
    const results: unknown[] = [];
    void pending
      .run<number>("analyze", "id-1", 100, () => {
        return new Promise((resolve) => {
          answer = resolve;
        });
      })
      .then((result) => results.push(result));

    expect(pending.isPending("analyze")).toBe(true);
    await vi.advanceTimersByTimeAsync(100);
    expect(results).toMatchObject([{ ok: false, error: { kind: "timeout" } }]);
    expect(pending.list()).toEqual([]);
    answer(ok(1));
    await flush();
    expect(results).toHaveLength(1);
    expect(log).toHaveBeenCalledWith(expect.stringContaining("dropped late response"));
  });
});

describe("run and stop", () => {
  it("stops with one capture that is not saved", async () => {
    const h = harness();
    h.daemon.routes["POST /api/v1/capture"] = captured("stop-1");
    await h.live();
    h.app.live.run();
    const outcome = await h.app.live.stop();

    expect(outcome).toEqual({ kind: "captured", captureId: "stop-1" });
    expect(h.sockets.current.sent).toEqual([
      { type: "subscribe", preview_enabled: true },
      { type: "subscribe", preview_enabled: false },
    ]);
    expect(h.daemon.last("POST /api/v1/capture").body).toMatchObject({
      persist: false,
      holder_id: h.app.control.holderId,
    });
    expect(h.app.live.state()).toMatchObject({ mode: "stopped", captureId: "stop-1" });
  });

  it("only freezes the last frame when the capture fails, and says why", async () => {
    const h = harness();
    h.daemon.routes["POST /api/v1/capture"] = () => apiError("CaptureTimeout", 504);
    await h.live();
    h.app.live.run();
    h.sockets.current.binary(previewFrame(1));
    const frozen = h.app.live.frames.latest();
    const outcome = await h.app.live.stop();
    h.sockets.current.binary(previewFrame(3));

    expect(outcome).toMatchObject({ kind: "frozen", reason: { code: "CaptureTimeout" } });
    expect(h.app.live.state().reason?.code).toBe("CaptureTimeout");
    expect(h.app.live.frames.latest()).toBe(frozen);
  });

  it("does not try to capture while someone else holds the lock", async () => {
    const h = harness();
    await h.live();
    h.app.live.run();
    h.sockets.current.event("lease.changed", {
      lease: { mode: "manual", holder_id: "other", remaining_s: 100 },
    });
    const outcome = await h.app.live.stop();
    expect(outcome).toMatchObject({ kind: "frozen", reason: { code: "ManualLockActive" } });
    expect(h.daemon.count("POST /api/v1/capture")).toBe(0);
  });

  it("waits for the trigger as long as the daemon does, not as long as Single", async () => {
    const h = harness();
    h.daemon.routes["POST /api/v1/capture"] = captured("stop-1");
    await h.live();
    h.app.ui.updateView({ singleTimeoutMs: 60_000 });
    h.app.live.run();
    await h.app.live.stop();
    expect(h.daemon.last("POST /api/v1/capture").body).not.toHaveProperty("timeout_ms");
    await h.app.capture.take();
    expect(h.daemon.last("POST /api/v1/capture").body?.["timeout_ms"]).toBe(60_000);
  });

  it("cancels the stop capture when another picture is opened", async () => {
    const h = harness();
    const slow = deferred();
    h.daemon.routes["POST /api/v1/capture"] = () => slow.promise;
    h.daemon.routes["POST /api/v1/capture/cancel"] = () => ({ body: {} });
    await h.live();
    h.app.live.run();
    const stopping = h.app.live.stop();
    await flush();
    h.app.live.pause();
    await flush();
    const requestId = h.daemon.last("POST /api/v1/capture").body?.["request_id"];
    expect(h.daemon.last("POST /api/v1/capture/cancel").body?.["request_id"]).toBe(requestId);

    slow.resolve({ body: { capture_id: "late", metadata: metadata("late") } });
    await expect(stopping).resolves.toEqual({ kind: "superseded" });
    expect(h.app.live.state()).toEqual({
      mode: "stopped",
      captureId: null,
      reason: null,
      pictured: false,
    });
  });

  it("cancels the stop capture when Run is pressed again", async () => {
    const h = harness();
    const slow = deferred();
    h.daemon.routes["POST /api/v1/capture"] = () => slow.promise;
    h.daemon.routes["POST /api/v1/capture/cancel"] = () => ({ body: {} });
    await h.live();
    h.app.live.run();
    const stopping = h.app.live.stop();
    await flush();
    h.app.live.run();
    await flush();
    const requestId = h.daemon.last("POST /api/v1/capture").body?.["request_id"];
    expect(h.daemon.last("POST /api/v1/capture/cancel").body?.["request_id"]).toBe(requestId);

    slow.resolve(apiError("CaptureAborted", 499));
    await expect(stopping).resolves.toEqual({ kind: "superseded" });
    expect(h.app.live.state()).toMatchObject({ mode: "running", reason: null });
    expect(h.app.capture.active()).toBeNull();
  });
});

describe("live frames", () => {
  it("delivers only the newest frame and changes the layout signal rarely", async () => {
    const h = harness();
    await h.live();
    h.app.live.run();
    const seen: number[] = [];
    h.app.live.frames.subscribe((frame) => seen.push(frame.binCount));

    h.sockets.current.binary(previewFrame(1, 2));
    const layout = h.app.live.layout();
    h.sockets.current.binary(previewFrame(1, 3));
    h.sockets.current.binary(previewFrame(1, 4));
    h.draw();

    expect(seen).toEqual([4]);
    expect(h.app.live.frames.stats()).toEqual({ received: 3, delivered: 1, dropped: 2 });
    expect(h.app.live.layout()).toBe(layout);
    h.sockets.current.binary(previewFrame(3));
    expect(h.app.live.layout()?.analog.map((row) => row.channel)).toEqual(["A", "B"]);
  });
});

describe("envelopes", () => {
  const envelope = () => ({
    body: {
      capture_id: "c",
      t_start_ns: 0,
      t_end_ns: 10,
      bin_count: 1,
      analog: [],
    },
  });

  it("aborts the superseded request of the same slot only", async () => {
    const h = harness();
    const slow = deferred();
    h.daemon.routes["GET /api/v1/captures/c"] = () => ({ body: { metadata: metadata("c") } });
    h.daemon.routes["GET /api/v1/captures/c/envelope"] = () => slow.promise;
    await h.live();
    const first = h.app.captures.loadEnvelope({ captureId: "c" });
    await flush();
    const firstSignal = h.daemon.last("GET /api/v1/captures/c/envelope").signal;
    const ghost = h.app.captures.loadEnvelope({ captureId: "c", slot: "agent" });
    const second = h.app.captures.loadEnvelope({ captureId: "c" });
    await expect(first).resolves.toMatchObject({ ok: false, error: { kind: "aborted" } });
    expect(firstSignal.aborted).toBe(true);

    slow.resolve(envelope());
    await expect(second).resolves.toMatchObject({ value: { frame: { triggerFired: true } } });
    await expect(ghost).resolves.toMatchObject({ ok: true });
  });
});

describe("Manual control", () => {
  function lockRoutes(h: ReturnType<typeof harness>) {
    const actions: string[] = [];
    h.daemon.routes["POST /api/v1/lock"] = (call) => {
      actions.push(`${call.body?.["action"]}:${call.body?.["ws_client_id"]}`);
      return {
        body: {
          lease: { mode: "manual", holder_id: call.body?.["holder_id"], remaining_s: 100 },
        },
      };
    };
    return actions;
  }

  it("renews while the tab is used, not while it is idle, and counts down", async () => {
    const h = harness();
    const actions = lockRoutes(h);
    await h.live();
    await h.app.control.acquire();
    expect(h.app.control.lease()).toMatchObject({ owner: "mine", remainingS: 100 });

    await vi.advanceTimersByTimeAsync(60_000);
    expect(actions).toEqual(["acquire:ws-1"]);
    expect(h.app.control.lease().remainingS).toBe(40);

    h.page.act();
    await flush();
    expect(actions).toEqual(["acquire:ws-1", "renew:ws-1"]);
    expect(h.app.control.lease().remainingS).toBe(100);
    // Not again for every further key press.
    h.page.act();
    await flush();
    expect(actions).toHaveLength(2);
  });

  it("gives control back when the page goes away, and only its own", async () => {
    const h = harness();
    lockRoutes(h);
    const sent = () =>
      h.daemon.calls
        .filter((call) => call.path === "/api/v1/lock" && call.method === "POST")
        .filter((call) => call.body?.["action"] === "release");
    await h.live();
    h.page.leave();
    h.sockets.current.event("lease.changed", {
      lease: { mode: "manual", holder_id: "other", remaining_s: 100 },
    });
    h.page.leave();
    await flush();
    expect(sent()).toEqual([]);

    h.sockets.current.event("lease.changed", { lease: { mode: "observe" } });
    await h.app.control.acquire();
    h.daemon.token = "secret";
    await h.app.connection.submitToken("secret");
    h.app.control.setAsksBeforeLeaving(true);
    h.page.leave(false);
    expect(sent()).toEqual([]);
    h.app.control.setAsksBeforeLeaving(false);
    h.page.leave(false);
    expect(sent()).toMatchObject([
      {
        keepalive: true,
        body: { holder_id: h.app.control.holderId },
        headers: { Authorization: "Bearer secret" },
      },
    ]);
  });

  it("asks for the real state when the page comes back from the cache", async () => {
    const h = harness();
    lockRoutes(h);
    h.daemon.routes["GET /api/v1/lock"] = () => ({ body: { mode: "observe" } });
    await h.live();
    await h.app.control.acquire();
    h.page.back();
    await flush();
    expect(h.app.control.lease().owner).toBe("none");
  });

  /** The next acquire waits until the test answers it. */
  async function slowAcquire() {
    const h = harness();
    const actions = lockRoutes(h);
    const answer = h.daemon.routes["POST /api/v1/lock"] as NonNullable<
      (typeof h.daemon.routes)[string]
    >;
    const slow = deferred();
    h.daemon.routes["POST /api/v1/lock"] = async (call) => {
      const reply = await answer(call);
      return call.body?.["action"] === "acquire" ? slow.promise : reply;
    };
    await h.live();
    const acquire = h.app.control.acquire();
    const mine = { mode: "manual", holder_id: h.app.control.holderId, remaining_s: 100 };
    return { h, actions, acquire, mine, reply: () => slow.resolve({ body: { lease: mine } }) };
  }

  it("does not let an older answer undo a release", async () => {
    const { h, acquire, reply } = await slowAcquire();
    h.daemon.routes["POST /api/v1/lock"] = () => ({ body: { lease: { mode: "observe" } } });
    await h.app.control.release();
    reply();
    await acquire;
    expect(h.app.control.lease().owner).toBe("none");
  });

  it("asks the daemon when the lease changed while an answer was on the way", async () => {
    const { h, acquire, reply } = await slowAcquire();
    const taken = { mode: "manual", holder_id: "other", remaining_s: 100 };
    h.daemon.routes["GET /api/v1/lock"] = () => ({ body: taken });
    h.sockets.current.event("lease.changed", { lease: taken });
    reply();
    await acquire;
    expect(h.app.control.lease().owner).toBe("other");
  });

  it("does not renew for the click that is still acquiring", async () => {
    const { h, actions, acquire, mine, reply } = await slowAcquire();
    h.page.act();
    h.sockets.current.event("lease.changed", { lease: mine });
    await vi.advanceTimersByTimeAsync(1000);
    reply();
    await acquire;
    expect(actions).toEqual(["acquire:ws-1"]);
    expect(h.app.control.lease().owner).toBe("mine");
  });

  it("starts no timer for an answer after dispose", async () => {
    const h = harness();
    lockRoutes(h);
    h.daemon.routes["PUT /api/v1/config"] = () => ({ body: config(4) });
    await h.live();
    await h.app.control.acquire();
    const slow = deferred();
    h.daemon.routes["GET /api/v1/lock"] = () => slow.promise;
    await h.app.device.applyConfig(config(3).config as never, 3);
    h.app.dispose();
    slow.resolve({ body: { mode: "manual", holder_id: "other", remaining_s: 100 } });
    await flush();
    expect(vi.getTimerCount()).toBe(0);
  });

  it("rebinds an active user's lease to the new socket after a reconnect", async () => {
    const h = harness();
    const actions = lockRoutes(h);
    await h.live();
    await h.app.control.acquire();
    h.page.act();
    // A reload of the same connection has nothing to rebind.
    const mine = {
      mode: "manual",
      holder_id: h.app.control.holderId,
      ws_client_id: "ws-1",
      remaining_s: 15,
    };
    const status = h.daemon.routes["GET /api/v1/status"] as NonNullable<
      (typeof h.daemon.routes)[string]
    >;
    h.daemon.routes["GET /api/v1/status"] = async (call) => {
      const reply = await status(call);
      return { body: { ...(reply.body as object), lease: mine } };
    };
    h.sockets.current.event("config.changed", { target: "system", diffs: [] });
    await flush();
    expect(actions).toEqual(["acquire:ws-1"]);
    h.sockets.current.drop();
    await vi.advanceTimersByTimeAsync(500);
    h.sockets.current.hello("ws-2");
    await flush();
    expect(actions.at(-1)).toBe("renew:ws-2");
  });
});

describe("cancel", () => {
  it("retries once when it overtakes the capture", async () => {
    const h = harness();
    const slow = deferred();
    let cancels = 0;
    h.daemon.routes["POST /api/v1/capture"] = () => slow.promise;
    h.daemon.routes["POST /api/v1/capture/cancel"] = () => {
      cancels += 1;
      return cancels === 1 ? apiError("CaptureNotFound", 404) : { body: {} };
    };
    await h.live();
    void h.app.capture.take();
    const cancel = h.app.capture.cancel();
    await vi.advanceTimersByTimeAsync(200);
    await expect(cancel).resolves.toMatchObject({ ok: true });
    expect(cancels).toBe(2);
    expect(h.app.capture.active()?.cancelling).toBe(true);
  });
});

describe("configuration", () => {
  it("applies with the form's revision and reloads after a conflict", async () => {
    const h = harness();
    h.daemon.routes["PUT /api/v1/config"] = () => apiError("ConfigRevisionMismatch", 409);
    await h.live();
    h.daemon.routes["GET /api/v1/config"] = () => ({ body: config(8) });
    const result = await h.app.device.applyConfig(config(2).config as never, 2);
    await flush();

    expect(result).toMatchObject({ error: { code: "ConfigRevisionMismatch" } });
    expect(h.daemon.last("PUT /api/v1/config").body).toMatchObject({
      expected_config_revision: 2,
      holder_id: h.app.control.holderId,
    });
    expect(h.app.device.config()?.config_revision).toBe(8);
  });
});

describe("USB commands", () => {
  it.each([
    ["ManualLockActive", 409],
    ["RequestTimeout", 504],
  ])("read the truth again after %s", async (code, status) => {
    const h = harness();
    h.daemon.routes["POST /api/v1/hardware/release"] = () => apiError(code, status);
    await h.live();
    const before = h.daemon.count("GET /api/v1/status");
    await h.app.device.releaseUsb();
    await flush();
    expect(h.daemon.count("GET /api/v1/status")).toBe(before + 1);
  });

  it("say who is asking, so the lock holder may release and take back", async () => {
    const h = harness();
    for (const action of ["release", "acquire"]) {
      h.daemon.routes[`POST /api/v1/hardware/${action}`] = () => ({
        body: { hardware_state: "idle", released: action === "release", message: "" },
      });
    }
    await h.live();
    await h.app.device.releaseUsb("bench work");
    await h.app.device.acquireUsb();

    const holder_id = h.app.control.holderId;
    expect(h.daemon.last("POST /api/v1/hardware/release").body).toEqual({
      holder_id,
      reason: "bench work",
    });
    expect(h.daemon.last("POST /api/v1/hardware/acquire").body).toEqual({ holder_id });
  });
});
