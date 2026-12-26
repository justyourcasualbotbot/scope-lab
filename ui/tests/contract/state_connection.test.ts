import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import {
  apiError,
  config,
  deferred,
  fixtureJson,
  flush,
  harness,
  listItem,
  metadata,
  uiConfig,
} from "./fakes";

beforeEach(() => vi.useFakeTimers());
afterEach(() => vi.useRealTimers());

describe("snapshot, then stream", () => {
  it("keeps events that arrive while an older snapshot is still loading", async () => {
    const h = harness();
    const slowConfig = deferred();
    h.daemon.routes["GET /api/v1/config"] = () => slowConfig.promise;
    await h.live();
    expect(h.app.connection.state().phase).toBe("connecting");

    const socket = h.sockets.current;
    socket.event("config.requires_restart", { fields: ["driver"] });
    socket.event("hardware.config_applied", config(5));
    socket.event("hardware.status_changed", { hardware_state: "capturing", config_revision: 5 });
    socket.event("lease.changed", { lease: { mode: "manual", holder_id: "x", remaining_s: 50 } });
    socket.event("capture.ready", {
      capture_id: "new",
      metadata: metadata("new"),
      source: "agent",
    });
    slowConfig.resolve({ body: config(4) });
    await flush();

    expect(h.app.connection.state().phase).toBe("live");
    expect(h.app.device.config()?.config_revision).toBe(5);
    expect(h.app.device.status()?.hardware_state).toBe("capturing");
    expect(h.app.control.lease().owner).toBe("other");
    expect(h.app.captures.all().map((item) => item.capture_id)).toEqual(["new"]);
    // Applied twice, logged once.
    expect(h.app.agentLog.entries()).toHaveLength(1);
    expect(h.app.device.notices()).toHaveLength(1);
    // An older revision never comes back.
    socket.event("hardware.config_applied", config(2));
    expect(h.app.device.config()?.config_revision).toBe(5);
  });

  it("marks data stale on a drop and replaces it after reconnecting", async () => {
    const h = harness();
    await h.live();
    expect(h.app.device.config()?.config_revision).toBe(3);

    h.sockets.current.drop();
    expect(h.app.connection.state().phase).toBe("stale");
    expect(h.app.device.config()?.config_revision).toBe(3);

    // A restarted daemon starts counting again.
    h.daemon.routes["GET /api/v1/config"] = () => ({ body: config(1) });
    await vi.advanceTimersByTimeAsync(500);
    h.sockets.current.hello("ws-2");
    await flush();
    expect(h.app.connection.state().phase).toBe("live");
    expect(h.app.device.config()?.config_revision).toBe(1);
  });

  it("discards a snapshot whose connection is gone", async () => {
    const h = harness();
    const slow = deferred();
    h.daemon.routes["GET /api/v1/config"] = () => slow.promise;
    await h.live();
    h.sockets.current.drop();
    slow.resolve({ body: config(9) });
    await flush();
    expect(h.app.device.config()).toBeNull();
    expect(h.app.connection.state().phase).toBe("connecting");
  });

  it("retries when the snapshot fails", async () => {
    const h = harness();
    const status = h.daemon.routes["GET /api/v1/status"] as NonNullable<
      (typeof h.daemon.routes)[string]
    >;
    let calls = 0;
    // The first status read is the pre-connect check; fail the snapshot's.
    h.daemon.routes["GET /api/v1/status"] = (call) => {
      calls += 1;
      if (calls === 2) {
        throw new TypeError("offline");
      }
      return status(call);
    };
    await h.live();
    expect(h.app.connection.state()).toMatchObject({
      phase: "connecting",
      error: { kind: "network" },
    });
    await vi.advanceTimersByTimeAsync(500);
    h.sockets.current.hello();
    await flush();
    expect(h.app.connection.state().phase).toBe("live");
  });
});

describe("outdated answers", () => {
  it("does not replay old events over the snapshot that replaced theirs", async () => {
    const h = harness();
    const slow = deferred();
    h.daemon.routes["GET /api/v1/config"] = () => slow.promise;
    await h.live();
    h.sockets.current.event("lease.changed", {
      lease: { mode: "manual", holder_id: "x", remaining_s: 50 },
    });
    h.daemon.routes["GET /api/v1/config"] = () => ({ body: config(7) });
    h.sockets.current.event("config.changed", { target: "system", diffs: [] });
    await flush();
    expect(h.app.control.lease().owner).toBe("none");

    slow.resolve({ body: config(4) });
    await flush();
    expect(h.app.control.lease().owner).toBe("none");
    expect(h.app.device.config()?.config_revision).toBe(7);
  });

  it("keeps the newest ui-config when an older one arrives late", async () => {
    const h = harness();
    await h.live();
    const slow = deferred();
    h.daemon.routes["GET /api/v1/ui-config"] = () => slow.promise;
    h.sockets.current.event("config.changed", { target: "ui" });
    h.daemon.routes["GET /api/v1/ui-config"] = () => ({ body: uiConfig() });
    h.sockets.current.event("config.changed", { target: "ui" });
    await flush();
    slow.resolve({ body: { ...uiConfig(), theme: "light" } });
    await flush();
    expect(h.app.ui.config().theme).toBe("dark");
  });
});

describe("list refresh", () => {
  it("keeps a capture announced while an older list is loading", async () => {
    const h = harness();
    await h.live();
    const slow = deferred();
    h.daemon.routes["GET /api/v1/captures"] = () => slow.promise;
    const refresh = h.app.captures.refresh();
    h.sockets.current.event("capture.ready", { capture_id: "new", metadata: metadata("new") });
    slow.resolve({ body: { captures: [listItem("old", { captured_at_ns: 0 })] } });
    await expect(refresh).resolves.toMatchObject({ ok: true });
    expect(h.app.captures.all().map((item) => item.capture_id)).toEqual(["new", "old"]);
  });

  it("does not repeat other events, which would turn the lease countdown back", async () => {
    const h = harness();
    await h.live();
    const slow = deferred();
    h.daemon.routes["GET /api/v1/captures"] = () => slow.promise;
    const refresh = h.app.captures.refresh();
    h.sockets.current.event("lease.changed", {
      lease: { mode: "manual", holder_id: "x", remaining_s: 100 },
    });
    await vi.advanceTimersByTimeAsync(3000);
    slow.resolve({ body: { captures: [] } });
    await refresh;
    expect(h.app.control.lease().remainingS).toBe(97);
  });
});

describe("sign-in", () => {
  it("asks for a token on 401, then connects with a ticket and stores nothing", async () => {
    const h = harness();
    h.daemon.token = "good-token";
    h.app.start();
    await flush();
    expect(h.app.connection.state().phase).toBe("unauthorized");
    await vi.advanceTimersByTimeAsync(60_000);
    expect(h.sockets.all).toHaveLength(0);

    const wrong = await h.app.connection.submitToken("bad-token");
    expect(wrong).toMatchObject({ ok: false, error: { code: "Unauthorized" } });
    expect(h.app.connection.state().phase).toBe("unauthorized");

    expect((await h.app.connection.submitToken("good-token")).ok).toBe(true);
    await flush();
    expect(h.sockets.current.url).toBe("ws://scope.test/ws/stream?ticket=t%20i%26k");
    h.sockets.current.hello();
    await flush();
    expect(h.app.connection.state().phase).toBe("live");

    h.app.ui.setPreference("theme", "light");
    h.app.ui.updateView({ inspectorWidthPx: 500 });
    expect(h.storage.writes).toHaveLength(2);
    expect(h.storage.writes.join()).not.toContain("good-token");
  });

  /** The check of the token `old` waits until the test answers it. */
  async function slowCheck() {
    const h = harness();
    await h.live();
    const slow = deferred();
    const status = h.daemon.routes["GET /api/v1/status"] as NonNullable<
      (typeof h.daemon.routes)[string]
    >;
    h.daemon.routes["GET /api/v1/status"] = (call) =>
      call.headers["Authorization"] === "Bearer old" ? slow.promise : status(call);
    const first = h.app.connection.submitToken("old");
    return { h, slow, first };
  }

  it("ignores the answer for a token that a newer one replaced", async () => {
    const { h, slow, first } = await slowCheck();
    expect((await h.app.connection.submitToken("new")).ok).toBe(true);
    slow.resolve(apiError("Unauthorized", 401));
    await expect(first).resolves.toMatchObject({ ok: false, error: { kind: "aborted" } });
    await h.app.captures.refresh();
    expect(h.daemon.last("GET /api/v1/captures").headers["Authorization"]).toBe("Bearer new");
  });

  it("does not connect again for an answer after dispose", async () => {
    const { h, slow, first } = await slowCheck();
    h.app.dispose();
    const sockets = h.sockets.all.length;
    slow.resolve({ body: fixtureJson("status.json") });
    await first;
    await flush();
    expect(h.sockets.all).toHaveLength(sockets);
  });

  it("asks for a token when there is none", async () => {
    const h = harness();
    await expect(h.app.connection.submitToken("  ")).resolves.toMatchObject({
      ok: false,
      error: { message: "Enter the token." },
    });
  });

  it("goes back to the token prompt when the daemon stops accepting it", async () => {
    const h = harness();
    await h.live();
    h.daemon.token = "rotated";
    await h.app.captures.refresh();
    expect(h.app.connection.state()).toMatchObject({
      phase: "unauthorized",
      error: { code: "Unauthorized" },
    });
    expect(h.sockets.current.closed).toBe(true);
    expect(h.app.device.status()).not.toBeNull();
  });
});

describe("captures and agent log", () => {
  it("lists temporary captures only when an agent made them", async () => {
    const h = harness();
    const older = listItem("old-daemon", { captured_at_ns: 0 }) as Record<string, unknown>;
    delete older["temporary"];
    h.daemon.routes["GET /api/v1/captures"] = () => ({
      body: {
        captures: [
          older,
          listItem("mine", { temporary: true, source: "ui", captured_at_ns: 3 }),
          listItem("agent", { temporary: true, source: "agent", captured_at_ns: 2 }),
        ],
      },
    });
    await h.live();
    expect(h.app.captures.all()).toHaveLength(3);
    expect(h.app.captures.visible().map((item) => item.capture_id)).toEqual([
      "agent",
      "old-daemon",
    ]);
  });

  it("logs agent activity only, newest first, within the configured bound", async () => {
    const h = harness();
    h.daemon.routes["GET /api/v1/ui-config"] = () => ({
      body: { ...uiConfig(), activity_log_limit: 3 },
    });
    await h.live();
    const socket = h.sockets.current;
    socket.event("capture.ready", { capture_id: "u", metadata: metadata("u"), source: "ui" });
    socket.event("analysis.completed", { capture_id: "u", plugin: "p", source: "ui" });
    expect(h.app.agentLog.entries()).toEqual([]);

    socket.event("capture.ready", { capture_id: "c1", metadata: metadata("c1") });
    socket.event("analysis.completed", { capture_id: "c2", plugin: "basic", source: "agent" });
    const inspection = {
      capture_id: "c3",
      t_start_ns: 5,
      t_end_ns: 6,
      channels: ["A"],
      source_tool: "scope-cli slice",
    };
    socket.event("agent.inspection_recorded", inspection);
    const first = h.app.agentLog.entries();
    expect(first.map((entry) => [entry.kind, entry.captureId, entry.tool])).toEqual([
      ["inspection", "c3", "scope-cli slice"],
      ["analysis", "c2", "basic"],
      ["capture", "c1", null],
    ]);
    expect(first[0]?.window).toEqual({ tStartNs: 5, tEndNs: 6 });
    expect(first[2]?.channels).toEqual(["A", "PORT0"]);

    socket.event("agent.inspection_recorded", inspection);
    const next = h.app.agentLog.entries();
    expect(next).toHaveLength(3);
    expect(next[1]).toBe(first[0]);
    expect(next[0]?.id).not.toBe(first[0]?.id);
  });
});
