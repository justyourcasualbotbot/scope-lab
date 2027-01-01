import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { ok } from "ws-error-typescript";
import { createWsClient, type WsClientOptions, type WsHandlers } from "../../src/client/index";
import { fakeSockets, fakeTimers, fixtureFrame, flush, previewFrame } from "./fakes";

function setup(extra: Partial<WsClientOptions> = {}) {
  const sockets = fakeSockets();
  const handlers = {
    onStatus: vi.fn<WsHandlers["onStatus"]>(),
    onHello: vi.fn<WsHandlers["onHello"]>(),
    onEvent: vi.fn<WsHandlers["onEvent"]>(),
    onFrame: vi.fn<WsHandlers["onFrame"]>(),
  };
  const ws = createWsClient({
    url: "ws://scope.test/ws/stream",
    ticket: async () => ok(null),
    handlers,
    createSocket: sockets.create,
    timers: fakeTimers,
    random: () => 1,
    ...extra,
  });
  return { ws, sockets, handlers };
}

beforeEach(() => vi.useFakeTimers());
afterEach(() => vi.useRealTimers());

describe("stream client", () => {
  it("uses a fresh ticket per connection and restores the preview subscription", async () => {
    let issued = 0;
    const { ws, sockets } = setup({
      ticket: async () => {
        issued += 1;
        return ok(`a b&${issued}`);
      },
    });
    ws.setPreview(true);
    ws.connect();
    ws.connect();
    await flush();
    expect(sockets.all).toHaveLength(1);
    expect(sockets.current.url).toBe("ws://scope.test/ws/stream?ticket=a%20b%261");
    expect(sockets.current.sent).toEqual([]);
    sockets.current.hello();
    expect(sockets.current.sent).toEqual([{ type: "subscribe", preview_enabled: true }]);

    sockets.current.drop();
    await vi.advanceTimersByTimeAsync(500);
    expect(sockets.current.url).toContain("ticket=a%20b%262");
    sockets.current.hello();
    expect(sockets.current.sent).toEqual([{ type: "subscribe", preview_enabled: true }]);
  });

  it("backs off further while connections keep failing, until one proves usable", async () => {
    const { ws, sockets } = setup();
    ws.connect();
    await flush();
    for (const delay of [500, 1000, 2000, 4000, 8000, 10_000, 10_000]) {
      const before = sockets.all.length;
      sockets.current.drop();
      await vi.advanceTimersByTimeAsync(delay - 1);
      expect(sockets.all).toHaveLength(before);
      await vi.advanceTimersByTimeAsync(1);
      expect(sockets.all).toHaveLength(before + 1);
    }
    ws.markStable();
    const before = sockets.all.length;
    sockets.current.drop();
    await vi.advanceTimersByTimeAsync(500);
    expect(sockets.all).toHaveLength(before + 1);
  });

  it("counts and ignores what it does not understand", async () => {
    const { ws, sockets, handlers } = setup();
    ws.connect();
    await flush();
    const socket = sockets.current;
    socket.hello();
    socket.event("math.ready", {});
    socket.event("lease.changed", {});
    socket.onmessage?.({ data: "{broken" });
    socket.binary(new ArrayBuffer(3));
    socket.binary(fixtureFrame()); // kind 2 is not a live frame
    socket.binary(previewFrame());
    socket.event("lease.changed", { lease: { mode: "observe" } });

    expect(ws.stats()).toEqual({ unknownEvents: 1, invalidMessages: 2, invalidFrames: 2 });
    expect(handlers.onEvent).toHaveBeenCalledTimes(1);
    expect(handlers.onFrame).toHaveBeenCalledTimes(1);
    expect(socket.closed).toBe(false);
  });

  it("pings a silent socket and reconnects only when nothing answers", async () => {
    const { ws, sockets, handlers } = setup();
    ws.connect();
    await flush();
    const socket = sockets.current;
    socket.hello();
    socket.answersPings = false;
    const pings = () => socket.sent.filter((m) => (m as { type: string }).type === "ping");
    // Traffic of any kind puts the ping off.
    await vi.advanceTimersByTimeAsync(10_000);
    socket.binary(previewFrame());
    await vi.advanceTimersByTimeAsync(14_999);
    expect(pings()).toHaveLength(0);
    await vi.advanceTimersByTimeAsync(1);
    expect(pings()).toEqual([{ type: "ping", client_ts_ms: expect.any(Number) }]);

    socket.event("pong", { client_ts_ms: 1 });
    await vi.advanceTimersByTimeAsync(5_000);
    expect(socket.closed).toBe(false);
    expect(handlers.onEvent).not.toHaveBeenCalled();

    await vi.advanceTimersByTimeAsync(10_000);
    expect(pings()).toHaveLength(2);
    await vi.advanceTimersByTimeAsync(4_999);
    expect(socket.closed).toBe(false);
    await vi.advanceTimersByTimeAsync(1);
    expect(socket.closed).toBe(true);
    expect(handlers.onStatus).toHaveBeenLastCalledWith("waiting", expect.anything());
  });

  it("gives up on a socket that never says hello", async () => {
    const { ws, sockets } = setup();
    ws.connect();
    await flush();
    await vi.advanceTimersByTimeAsync(10_000);
    expect(sockets.current.closed).toBe(true);
  });

  it("stops for good on close(), also with a ticket still on its way", async () => {
    const { ws, sockets, handlers } = setup();
    ws.connect();
    ws.close();
    await vi.advanceTimersByTimeAsync(60_000);
    expect(sockets.all).toHaveLength(0);
    expect(handlers.onStatus).toHaveBeenLastCalledWith("closed", undefined);
  });
});
