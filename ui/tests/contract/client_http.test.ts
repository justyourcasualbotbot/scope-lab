import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { createHttpClient } from "../../src/client/index";
import { deferred, fakeDaemon, fakeTimers, fixtureText, flush } from "./fakes";

function setup() {
  const daemon = fakeDaemon();
  const onUnauthorized = vi.fn();
  const http = createHttpClient({
    baseUrl: "http://scope.test",
    fetch: daemon.fetch,
    timers: fakeTimers,
    onUnauthorized,
  });
  return { daemon, http, onUnauthorized };
}

beforeEach(() => vi.useFakeTimers());
afterEach(() => vi.useRealTimers());

describe("http client", () => {
  it("sends the token only as a header and marks its requests as the UI's", async () => {
    const { daemon, http } = setup();
    daemon.token = "secret";
    daemon.routes["POST /api/v1/capture"] = () => ({ body: {} });
    daemon.routes["POST /api/v1/analyze"] = () => ({ body: {} });
    daemon.routes["GET /api/v1/captures/a%20b%2Fc/envelope"] = () => ({ body: {} });
    http.setToken(" secret ");

    await http.capture({ persist: false, source: "agent" });
    await http.analyze({ capture_id: "x", plugin: "p" });
    await http.getEnvelope("a b/c", { tStartNs: -1.5, tEndNs: 2.2, channels: ["A", "PORT0"] });

    expect(daemon.last("POST /api/v1/capture").body?.["source"]).toBe("ui");
    expect(daemon.last("POST /api/v1/analyze").body?.["source"]).toBe("ui");
    const envelope = daemon.last("GET /api/v1/captures/a%20b%2Fc/envelope");
    expect(Object.fromEntries(envelope.query)).toEqual({
      t_start_ns: "-2",
      t_end_ns: "3",
      channels: "A,PORT0",
      source: "ui",
    });
    for (const call of daemon.calls) {
      expect(call.headers["Authorization"]).toBe("Bearer secret");
      expect(`${call.path}?${call.query}`).not.toContain("secret");
    }
  });

  it("refuses IDs that would change the path, without a request", async () => {
    const { daemon, http } = setup();
    const result = await http.getCapture("..");
    expect(result.ok ? "" : result.error.code).toBe("InvalidCaptureId");
    expect(daemon.calls).toHaveLength(0);
  });

  it("keeps API errors, unreadable errors, and network failures apart", async () => {
    const { daemon, http } = setup();
    daemon.routes["GET /api/v1/status"] = () => ({
      status: 409,
      body: fixtureText("error_lock.json"),
    });
    daemon.routes["GET /api/v1/config"] = () => ({ status: 502, body: "<html>Bad gateway" });
    daemon.routes["GET /api/v1/lock"] = () => {
      throw new TypeError("fetch failed");
    };
    daemon.routes["GET /api/v1/captures"] = () => ({ body: "[]" });

    await expect(http.getStatus()).resolves.toMatchObject({
      ok: false,
      error: {
        kind: "api",
        code: "ManualLockActive",
        status: 409,
        severity: "recoverable",
        correlationId: "corr-fixture-lock",
      },
    });
    await expect(http.getConfig()).resolves.toMatchObject({
      error: { kind: "api", code: "InvalidResponse", status: 502 },
    });
    await expect(http.getLock()).resolves.toMatchObject({
      error: { kind: "network", severity: "degraded" },
    });
    await expect(http.listCaptures()).resolves.toMatchObject({
      error: { kind: "invalid_response" },
    });
  });

  it("times out per route, also when fetch ignores the abort signal", async () => {
    const { daemon, http } = setup();
    const never = deferred();
    daemon.routes["GET /api/v1/status"] = () => never.promise;
    daemon.routes["POST /api/v1/capture"] = () => never.promise;
    let status: unknown;
    let capture: unknown;
    void http.getStatus().then((result) => {
      status = result;
    });
    void http.capture({ timeout_ms: 2000 }).then((result) => {
      capture = result;
    });

    await vi.advanceTimersByTimeAsync(4999);
    expect(status).toBeUndefined();
    await vi.advanceTimersByTimeAsync(1);
    expect(status).toMatchObject({ error: { kind: "timeout" } });
    // Capture: trigger wait time plus 10 s.
    await vi.advanceTimersByTimeAsync(6999);
    expect(capture).toBeUndefined();
    await vi.advanceTimersByTimeAsync(1);
    expect(capture).toMatchObject({ error: { kind: "timeout" } });
    expect(daemon.last("POST /api/v1/capture").signal.aborted).toBe(true);
  });

  it("reports a caller's abort as its own kind", async () => {
    const { daemon, http } = setup();
    daemon.routes["GET /api/v1/status"] = () => deferred().promise;
    const controller = new AbortController();
    const result = http.getStatus({ signal: controller.signal });
    controller.abort();
    await expect(result).resolves.toMatchObject({ error: { kind: "aborted" } });
  });

  it("ignores a late 401 that belongs to an older token", async () => {
    const { daemon, http, onUnauthorized } = setup();
    const slow = deferred();
    daemon.routes["GET /api/v1/status"] = () => slow.promise;
    const result = http.getStatus();
    http.setToken("new-token");
    slow.resolve({ status: 401, body: "" });
    await flush();
    await expect(result).resolves.toMatchObject({ error: { code: "Unauthorized" } });
    expect(onUnauthorized).not.toHaveBeenCalled();

    await http.getStatus();
    expect(onUnauthorized).toHaveBeenCalledTimes(1);
  });
});
