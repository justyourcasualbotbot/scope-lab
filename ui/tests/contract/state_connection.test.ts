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
  previewFrame,
  type Route,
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

  it("forgets a token that was refused or could not be checked", async () => {
    const h = harness();
    h.daemon.token = "first";
    h.app.start();
    await flush();
    const sent = async (): Promise<string | undefined> => {
      await h.app.captures.refresh();
      return h.daemon.last("GET /api/v1/captures").headers["Authorization"];
    };
    await h.app.connection.submitToken("first");
    expect(await sent()).toBe("Bearer first");
    h.daemon.token = "rotated";
    expect(await sent()).toBe("Bearer first");
    expect(await sent()).toBeUndefined();

    h.daemon.routes["GET /api/v1/status"] = () => apiError("Overloaded", 503);
    expect((await h.app.connection.submitToken("mistyped")).ok).toBe(false);
    expect(await sent()).toBeUndefined();
  });
});

describe("captures and agent log", () => {
  it("lists unsaved captures of the UI only when saving them failed", async () => {
    const h = harness();
    const older = listItem("old-daemon", { captured_at_ns: 0 }) as Record<string, unknown>;
    delete older["temporary"];
    const unsaved = (id: string, at: number, extra: Record<string, unknown>) =>
      listItem(id, { temporary: true, persisted: false, captured_at_ns: at, ...extra });
    h.daemon.routes["GET /api/v1/captures"] = () => ({
      body: {
        captures: [
          older,
          // Stop, in this tab before a reload or in another browser.
          unsaved("stop", 1, { source: "ui" }),
          unsaved("failed", 2, { source: "ui", save_failed: true }),
          unsaved("agent", 3, { source: "agent" }),
        ],
      },
    });
    await h.live();
    const visible = () => h.app.captures.visible().map((item) => item.capture_id);
    expect(visible()).toEqual(["agent", "failed", "old-daemon"]);

    h.sockets.current.event("capture.ready", {
      capture_id: "stop-2",
      metadata: metadata("stop-2"),
      source: "ui",
      temporary: true,
    });
    expect(visible()).toEqual(["agent", "failed", "old-daemon"]);
    expect(h.app.captures.all()).toHaveLength(5);
  });

  const failed = (h: ReturnType<typeof harness>, payload: Record<string, unknown>, code: string) =>
    h.sockets.current.event("capture.failed", {
      ...payload,
      error: { code, message: code, source: "test", severity: "degraded", correlation_id: "c" },
    });
  const ready = (h: ReturnType<typeof harness>, id: string) =>
    h.sockets.current.event("capture.ready", {
      capture_id: id,
      metadata: { ...metadata(id), captured_at_ns: 5 },
      source: "ui",
    });

  it("marks a capture that could not be saved, and says so once", async () => {
    const h = harness();
    await h.live();
    for (const id of ["c1", "c2"]) {
      ready(h, id);
      failed(h, { capture_id: id }, "PersistenceFailed");
    }
    failed(h, { request_id: "r" }, "CaptureTimeout");

    expect(
      h.app.captures.visible().map((item) => [item.temporary, item.persisted, item.save_failed]),
    ).toEqual([
      [true, false, true],
      [true, false, true],
    ]);
    expect(h.app.device.notices()).toMatchObject([
      { kind: "not_saved", capturedAtNs: 5, error: { code: "PersistenceFailed" } },
    ]);

    ready(h, "c3");
    h.sockets.current.event("capture.persisted", { capture_id: "c3" });
    expect(h.app.device.notices()).toEqual([]);
  });

  it("keeps what the list says about a save when the older capture.ready arrives", async () => {
    const h = harness();
    h.daemon.routes["GET /api/v1/captures"] = () => ({
      body: {
        captures: [
          listItem("saved", { persisted: true }),
          listItem("failed", { persisted: false, temporary: true, save_failed: true }),
        ],
      },
    });
    await h.live();
    ready(h, "saved");
    ready(h, "failed");
    const saves = () =>
      Object.fromEntries(
        h.app.captures
          .all()
          .map((item) => [item.capture_id, [item.persisted, item.save_failed ?? false]]),
      );
    expect(saves()).toEqual({ saved: [true, false], failed: [false, true] });
  });

  it("does not replay capture events over a list that is newer", async () => {
    const h = harness();
    await h.live();
    const slow = deferred();
    h.daemon.routes["GET /api/v1/config"] = () => slow.promise;
    h.sockets.current.event("config.changed", { target: "system", diffs: [] });
    ready(h, "c1");
    h.sockets.current.event("capture.persisted", { capture_id: "c1" });
    // The storage limit deleted its files, and no event says that.
    h.daemon.routes["GET /api/v1/captures"] = () => ({
      body: { captures: [listItem("c1", { temporary: true, save_failed: true })] },
    });
    await h.app.captures.refresh();
    slow.resolve({ body: config(3) });
    await flush();
    expect(h.app.captures.all()[0]?.save_failed).toBe(true);
  });

  it("logs agent activity only, newest first, within the configured bound", async () => {
    const h = harness();
    h.daemon.routes["GET /api/v1/ui-config"] = () => ({
      body: { ...uiConfig(), activity_log_limit: 100 },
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
    expect(first[0]?.window).toMatchObject({ tStartNs: 5, tEndNs: 6 });
    expect(first[2]?.channels).toEqual(["A", "PORT0"]);

    for (let i = 0; i < 98; i += 1) {
      socket.event("agent.inspection_recorded", inspection);
    }
    const next = h.app.agentLog.entries();
    // The oldest of 101 is gone.
    expect(next).toHaveLength(100);
    expect(next.at(-1)).toBe(first[1]);
    expect(next[0]?.id).not.toBe(first[0]?.id);
  });
});

describe("rejected settings files", () => {
  it("keeps one notice per file, until the daemon says the file was accepted", async () => {
    const h = harness();
    await h.live();
    const socket = () => h.sockets.current;
    const rejected = (target: string, field_path: string) =>
      socket().event("config.rejected", { target, field_path, reason: "bad" });
    const ids = () => h.app.device.notices().map((notice) => notice.id);

    rejected("ui", "ui.stream_max_fps");
    rejected("system", "user");
    rejected("system", "config.watch_poll_ms");
    rejected("ui", "ui");
    expect(ids()).toEqual(["config:ui", "config:config", "config:user"]);
    expect(h.app.ui.problems()).toEqual([]);

    socket().event("config.changed", { target: "ui", diffs: [] });
    expect(ids()).toEqual(["config:config", "config:user"]);
    socket().event("config.changed", { target: "system", diffs: [{ system: "config" }] });
    expect(ids()).toEqual(["config:user"]);
    // What happened meanwhile is unknown after a reconnect.
    socket().drop();
    await vi.advanceTimersByTimeAsync(1000);
    socket().hello("ws-2");
    await flush();
    expect(ids()).toEqual([]);
  });
});

describe("capture list", () => {
  it("never holds up the connection, and retries on its own", async () => {
    const h = harness();
    const fine = h.daemon.routes["GET /api/v1/captures"] as Route;
    h.daemon.routes["GET /api/v1/captures"] = () => deferred().promise;
    await h.live();
    expect(h.app.connection.state().phase).toBe("live");
    expect(h.app.captures.list()).toEqual({ loading: true, loaded: false, error: null });
    expect(h.daemon.last("GET /api/v1/captures").query.get("limit")).toBe("2000");

    await vi.advanceTimersByTimeAsync(30_000);
    expect(h.app.captures.list()).toMatchObject({ loading: false, error: { kind: "timeout" } });
    expect(h.app.connection.state()).toMatchObject({ phase: "live", error: null });
    expect(h.sockets.all).toHaveLength(1);

    h.daemon.routes["GET /api/v1/captures"] = fine;
    await vi.advanceTimersByTimeAsync(2000);
    expect(h.app.captures.list()).toEqual({ loading: false, loaded: true, error: null });
    expect(h.daemon.count("GET /api/v1/captures")).toBe(2);
  });

  it("is read again after captures were saved, once for a burst", async () => {
    const h = harness();
    await h.live();
    for (const id of ["a", "b", "c"]) {
      h.sockets.current.event("capture.persisted", { capture_id: id });
    }
    await vi.advanceTimersByTimeAsync(1000);
    // The daemon deletes the oldest at its storage limit without saying so.
    expect(h.daemon.count("GET /api/v1/captures")).toBe(2);
  });
});

describe("a resource the daemon refused", () => {
  it("is asked for again, a few times", async () => {
    const h = harness();
    let asked = 0;
    h.daemon.routes["GET /api/v1/config"] = () => {
      asked += 1;
      return asked === 1 ? apiError("QueueFull", 503) : { body: config(3) };
    };
    h.daemon.routes["GET /api/v1/capabilities"] = () => apiError("QueueFull", 503);
    await h.live();
    expect(h.app.device.config()).toBeNull();

    await vi.advanceTimersByTimeAsync(1000);
    expect(h.app.device.config()?.config_revision).toBe(3);
    await vi.advanceTimersByTimeAsync(60_000);
    expect(h.daemon.count("GET /api/v1/config")).toBe(2);
    expect(h.daemon.count("GET /api/v1/capabilities")).toBe(4);
    expect(h.app.connection.state()).toMatchObject({ phase: "live", error: { code: "QueueFull" } });
  });
});

describe("a socket that cannot be opened", () => {
  /** HTTP works, the socket is refused: two attempts fail. */
  async function failTwice(ticket: Route) {
    const h = harness();
    h.daemon.routes["POST /api/v1/auth/ws-ticket"] = ticket;
    h.app.start();
    await flush();
    h.sockets.current.drop();
    await vi.advanceTimersByTimeAsync(500);
    h.sockets.current.drop();
    await vi.advanceTimersByTimeAsync(1000);
    return h;
  }

  it("names a refused page address, and recovers when it is allowed", async () => {
    let allowed = false;
    const h = await failTwice(() =>
      allowed ? { body: { ticket: "t" } } : apiError("ForbiddenOrigin", 403),
    );
    expect(h.app.connection.state()).toMatchObject({
      phase: "connecting",
      error: { code: "ForbiddenOrigin" },
    });
    await vi.advanceTimersByTimeAsync(2000);
    expect(h.sockets.all).toHaveLength(2);

    allowed = true;
    await vi.advanceTimersByTimeAsync(4000);
    expect(h.sockets.current.url).toContain("ticket=t");
  });

  it("asks for one ticket only when the address is not the reason", async () => {
    const h = await failTwice(() => ({ body: { ticket: "t" } }));
    for (const delay of [2000, 4000, 8000]) {
      h.sockets.current.drop();
      await vi.advanceTimersByTimeAsync(delay);
    }
    expect(h.sockets.all).toHaveLength(6);
    expect(h.daemon.count("POST /api/v1/auth/ws-ticket")).toBe(1);
  });
});

describe("waking up", () => {
  it("checks an open socket with a short wait, and reconnects without the backoff", async () => {
    const h = harness();
    await h.live();
    const socket = h.sockets.current;
    socket.answersPings = false;
    h.page.wake();
    expect(socket.sent.at(-1)).toMatchObject({ type: "ping" });
    await vi.advanceTimersByTimeAsync(1999);
    expect(socket.closed).toBe(false);
    await vi.advanceTimersByTimeAsync(1);
    expect(socket.closed).toBe(true);
    expect(h.app.connection.state().phase).toBe("stale");

    h.page.wake();
    await flush();
    expect(h.sockets.all).toHaveLength(2);
  });

  it("keeps a socket that answers", async () => {
    const h = harness();
    await h.live();
    h.page.wake();
    await vi.advanceTimersByTimeAsync(5000);
    expect(h.sockets.current.closed).toBe(false);
    expect(h.sockets.all).toHaveLength(1);
  });
});

describe("a preview without pictures", () => {
  /** Running, with one picture. */
  async function running(trigger: Record<string, unknown> = {}) {
    const h = harness();
    h.daemon.routes["GET /api/v1/config"] = () => ({
      body: {
        config_revision: 3,
        config: {
          sample_rate_hz: 1e6,
          num_samples: 1000,
          trigger: { mode: "auto", source: "A", auto_trigger_ms: 100, ...trigger },
        },
      },
    });
    await h.live();
    h.app.live.run();
    h.sockets.current.binary(previewFrame());
    const pings = () =>
      h.sockets.current.sent.filter((m) => (m as { type: string }).type === "ping").length;
    return { h, pings };
  }

  it("is reported after two seconds, checks the connection, and recovers", async () => {
    const { h, pings } = await running();
    await vi.advanceTimersByTimeAsync(2000);
    expect(h.app.live.quiet()).toBeNull();
    await vi.advanceTimersByTimeAsync(1000);
    expect(h.app.live.quiet()).toBe("no_data");
    expect(pings()).toBe(1);

    h.sockets.current.binary(previewFrame());
    await vi.advanceTimersByTimeAsync(500);
    expect(h.app.live.quiet()).toBeNull();
  });

  // With 0 the automatic trigger never comes, and from 5 s on the daemon gives up before it.
  it.each([
    { mode: "normal" },
    { mode: "single" },
    { mode: "auto", auto_trigger_ms: 0 },
    { mode: "auto", auto_trigger_ms: 5000 },
  ])("is normal while the trigger is awaited: %o", async (trigger) => {
    const { h } = await running(trigger);
    await vi.advanceTimersByTimeAsync(3000);
    expect(h.app.live.quiet()).toBe("trigger");
  });

  it("gives new settings their own time after a wait for the trigger", async () => {
    const { h, pings } = await running({ mode: "normal" });
    await vi.advanceTimersByTimeAsync(3000);
    expect([h.app.live.quiet(), pings()]).toEqual(["trigger", 1]);

    const answer = structuredClone(h.app.device.config()) as { config: { trigger: object } };
    Object.assign(answer.config.trigger, { mode: "auto", auto_trigger_ms: 1000 });
    h.sockets.current.event("hardware.config_applied", { ...answer, config_revision: 4 });
    await vi.advanceTimersByTimeAsync(2500);
    expect([h.app.live.quiet(), pings()]).toEqual([null, 1]);
    await vi.advanceTimersByTimeAsync(2000);
    expect([h.app.live.quiet(), pings()]).toEqual(["no_data", 2]);
  });

  it("still awaits the trigger after a capture that did not get one either", async () => {
    const { h } = await running({ mode: "normal" });
    await vi.advanceTimersByTimeAsync(3000);
    h.daemon.routes["POST /api/v1/capture"] = () => apiError("CaptureTimeout", 504);
    void h.app.capture.take();
    await vi.advanceTimersByTimeAsync(1000);
    expect(h.app.live.quiet()).toBe("trigger");

    h.sockets.current.binary(previewFrame());
    await vi.advanceTimersByTimeAsync(500);
    expect(h.app.live.quiet()).toBeNull();
  });

  it("is normal while a picture takes that long, during a capture, and when stopped", async () => {
    const slow = await running({ auto_trigger_ms: 4000 });
    await vi.advanceTimersByTimeAsync(5500);
    expect(slow.h.app.live.quiet()).toBeNull();

    const { h } = await running();
    h.sockets.current.event("hardware.status_changed", { hardware_state: "capturing" });
    await vi.advanceTimersByTimeAsync(5000);
    expect(h.app.live.quiet()).toBeNull();
    h.sockets.current.event("hardware.status_changed", { hardware_state: "idle" });
    h.daemon.routes["POST /api/v1/capture"] = () => deferred().promise;
    void h.app.capture.take();
    await vi.advanceTimersByTimeAsync(4000);
    expect(h.app.live.quiet()).toBeNull();
    h.app.live.pause();
    await vi.advanceTimersByTimeAsync(20_000);
    expect(h.app.live.quiet()).toBeNull();
  });
});
