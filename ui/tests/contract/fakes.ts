import { readFileSync } from "node:fs";
import { vi } from "vitest";
import type { SocketLike, Timers } from "../../src/client/index";
import { createAppState, type KeyValueStorage, type PageEnv } from "../../src/state/index";

export function fixtureText(name: string): string {
  return readFileSync(new URL(`../../../tests/fixtures/wire/${name}`, import.meta.url), "utf8");
}

export function fixtureJson(name: string): Record<string, unknown> {
  return JSON.parse(fixtureText(name)) as Record<string, unknown>;
}

export function fixtureFrame(): ArrayBuffer {
  const bytes = readFileSync(
    new URL("../../../tests/fixtures/wire/envelope_frame.bin", import.meta.url),
  );
  return new Uint8Array(bytes).buffer;
}

/** What a frame says about itself; without a range, the settings count in the live view. */
export interface PreviewScale {
  readonly probe?: number;
  readonly voltsPerCount?: number;
  readonly clipHigh?: number;
  readonly digitalMask?: number;
}

/** A frame with `binCount` bins on the channels of `analogMask`, all zero. */
export function previewFrame(analogMask = 1, binCount = 2, scale: PreviewScale = {}): ArrayBuffer {
  const channels = [0, 1, 2, 3].filter((index) => (analogMask & (1 << index)) !== 0);
  const { probe = 1, voltsPerCount = 0, clipHigh = 0, digitalMask = 0 } = scale;
  const buffer = new ArrayBuffer(
    40 + channels.length * (16 + 4 * binCount) + (digitalMask === 0 ? 0 : 6 * binCount),
  );
  const view = new DataView(buffer);
  view.setUint32(0, 0x46504353, true);
  view.setUint16(4, 1, true);
  view.setUint8(6, 1);
  view.setUint8(7, analogMask);
  view.setUint16(8, digitalMask, true);
  view.setUint32(12, binCount, true);
  view.setBigInt64(32, 1000n, true);
  for (const [position, index] of channels.entries()) {
    view.setFloat32(40 + 16 * position, voltsPerCount, true);
    view.setInt16(40 + 16 * position + 10, clipHigh, true);
    view.setUint8(40 + 16 * position + 12, index);
    view.setUint8(40 + 16 * position + 13, probe);
  }
  return buffer;
}

/** Timers driven by `vi.useFakeTimers()`. */
export const fakeTimers: Timers = {
  setTimeout: (callback, ms) => setTimeout(callback, ms),
  clearTimeout: (handle) => clearTimeout(handle as ReturnType<typeof setTimeout>),
  now: () => Date.now(),
};

export const flush = () => vi.advanceTimersByTimeAsync(0);

export interface Call {
  readonly method: string;
  readonly path: string;
  readonly query: URLSearchParams;
  readonly headers: Record<string, string>;
  readonly body: Record<string, unknown> | null;
  readonly signal: AbortSignal;
  readonly keepalive: boolean;
}

export interface Reply {
  readonly status?: number;
  readonly body?: unknown;
}

export type Route = (call: Call) => Reply | Promise<Reply>;

export function apiError(code: string, status: number): Reply {
  return {
    status,
    body: { code, message: code, source: "test", correlation_id: "c", severity: "recoverable" },
  };
}

/** A reply that the test releases later. */
export function deferred() {
  let resolve: (reply: Reply) => void = () => {};
  const promise = new Promise<Reply>((done) => {
    resolve = done;
  });
  return { promise, resolve };
}

export const metadata = (captureId: string) => ({
  capture_id: captureId,
  captured_at_ns: 1,
  sample_rate_hz: 1e6,
  sample_interval_ns: 1000,
  num_samples: 100,
  trigger_index: 10,
  t_start_ns: -10,
  t_end_ns: 90,
  resolution_bits: 8,
  trigger_fired: true,
  analog_scales: [{ channel: "A" }],
  enabled_digital_ports: ["PORT0"],
});

export const config = (revision: number) => ({ config_revision: revision, config: { revision } });

export const listItem = (captureId: string, extra: Record<string, unknown> = {}) => ({
  capture_id: captureId,
  captured_at_ns: 1,
  temporary: false,
  persisted: true,
  in_ram: false,
  ...extra,
});

export const uiConfig = () => ({
  schema_version: "0.1.0",
  theme: "dark",
  default_view_mode: "full",
  activity_log_limit: 1000,
  stream_max_fps: 60,
  ruler_units: "auto",
  activity_log_collapsed: false,
  unknown_keys: [] as string[],
  user_preference_whitelist: [
    "theme",
    "default_view_mode",
    "ruler_units",
    "activity_log_collapsed",
  ],
});

/** A scripted daemon. Set `token` to require it; override entries of `routes`. */
export function fakeDaemon() {
  const calls: Call[] = [];
  const daemon = {
    token: null as string | null,
    calls,
    routes: {
      "GET /api/v1/ui-config": () => ({ body: uiConfig() }),
      "GET /api/v1/status": () => ({ body: fixtureJson("status.json") }),
      "GET /api/v1/capabilities": () => ({ body: fixtureJson("capabilities.json") }),
      "GET /api/v1/config": () => ({ body: config(3) }),
      "GET /api/v1/captures": () => ({ body: { captures: [] } }),
      "GET /api/v1/lock": () => ({ body: { mode: "observe" } }),
      "POST /api/v1/auth/ws-ticket": () => ({ body: { ticket: "t i&k" } }),
    } as Record<string, Route>,
    count: (route: string) => calls.filter((c) => `${c.method} ${c.path}` === route).length,
    last(route: string): Call {
      const found = [...calls].reverse().find((c) => `${c.method} ${c.path}` === route);
      if (found === undefined) {
        throw new Error(`no call to ${route}`);
      }
      return found;
    },
    /** Ignores the abort signal on purpose: callers must not depend on fetch. */
    async fetch(url: string, init: RequestInit): Promise<Response> {
      const parsed = new URL(url, "http://scope.test");
      const call: Call = {
        method: init.method ?? "GET",
        path: parsed.pathname,
        query: parsed.searchParams,
        headers: init.headers as Record<string, string>,
        body: typeof init.body === "string" ? JSON.parse(init.body) : null,
        signal: init.signal as AbortSignal,
        keepalive: init.keepalive === true,
      };
      calls.push(call);
      const isPublic = call.path === "/api/v1/ui-config";
      const denied =
        daemon.token !== null &&
        !isPublic &&
        call.headers["Authorization"] !== `Bearer ${daemon.token}`;
      const route = daemon.routes[`${call.method} ${call.path}`];
      const reply = denied
        ? apiError("Unauthorized", 401)
        : ((await route?.(call)) ?? apiError("NotFound", 404));
      const body = typeof reply.body === "string" ? reply.body : JSON.stringify(reply.body);
      return new Response(body, { status: reply.status ?? 200 });
    },
  };
  return daemon;
}

export class FakeSocket implements SocketLike {
  binaryType = "blob";
  onmessage: SocketLike["onmessage"] = null;
  onclose: SocketLike["onclose"] = null;
  onerror: SocketLike["onerror"] = null;
  readonly sent: unknown[] = [];
  closed = false;
  /** False: the connection is dead although nothing closed it. */
  answersPings = true;
  constructor(readonly url: string) {}
  send(data: string): void {
    const message = JSON.parse(data) as { type: string; client_ts_ms?: number };
    this.sent.push(message);
    if (message.type === "ping" && this.answersPings) {
      this.event("pong", { client_ts_ms: message.client_ts_ms });
    }
  }
  close(): void {
    this.closed = true;
  }
  binary(data: ArrayBuffer): void {
    this.onmessage?.({ data });
  }
  event(type: string, payload: Record<string, unknown>, timestampNs = 1): void {
    this.onmessage?.({
      data: JSON.stringify({
        type,
        payload,
        source: "test",
        timestamp_ns: timestampNs,
        correlation_id: "c",
      }),
    });
  }
  hello(clientId = "ws-1"): void {
    this.event("hello", { ws_client_id: clientId, heartbeat_interval_s: 15 });
  }
  drop(): void {
    this.onclose?.();
  }
}

export function fakeSockets() {
  const all: FakeSocket[] = [];
  return {
    all,
    create(url: string): FakeSocket {
      const socket = new FakeSocket(url);
      all.push(socket);
      return socket;
    },
    get current(): FakeSocket {
      const socket = all.at(-1);
      if (socket === undefined) {
        throw new Error("no socket yet");
      }
      return socket;
    },
  };
}

export function memoryStorage(initial: Record<string, string> = {}) {
  const values = new Map(Object.entries(initial));
  const writes: string[] = [];
  const storage: KeyValueStorage = {
    getItem: (key) => values.get(key) ?? null,
    setItem(key, value) {
      writes.push(`${key}=${value}`);
      values.set(key, value);
    },
    removeItem: (key) => {
      values.delete(key);
    },
  };
  return { storage, values, writes };
}

export function fakePage() {
  const size = { width: 1600, height: 900 };
  const activity = new Set<() => void>();
  const resize = new Set<() => void>();
  const wake = new Set<() => void>();
  const leave = new Set<(sure: boolean) => void>();
  const back = new Set<() => void>();
  const fire = (set: Set<() => void>) => () => {
    for (const callback of set) {
      callback();
    }
  };
  const subscribe =
    <Args extends unknown[]>(set: Set<(...args: Args) => void>) =>
    (callback: (...args: Args) => void) => {
      set.add(callback);
      return () => set.delete(callback);
    };
  const env: PageEnv = {
    viewport: () => ({ ...size }),
    onResize: subscribe(resize),
    onActivity: subscribe(activity),
    onWake: subscribe(wake),
    onLeave: subscribe(leave),
    onReturn: subscribe(back),
  };
  return {
    env,
    act: fire(activity),
    /** The page became visible, or the network came back. */
    wake: fire(wake),
    /** The page is closed or reloaded, or (not `sure`) the browser may still ask; `back`: it is shown again from the cache. */
    leave(sure = true) {
      for (const callback of leave) {
        callback(sure);
      }
    },
    back: fire(back),
    resize(width: number, height: number) {
      Object.assign(size, { width, height });
      for (const callback of resize) {
        callback();
      }
    },
  };
}

/** App state on a fake daemon. Frames are delivered when `draw()` is called. */
export function harness(options: { storage?: Record<string, string> } = {}) {
  const daemon = fakeDaemon();
  const sockets = fakeSockets();
  const storage = memoryStorage(options.storage);
  const page = fakePage();
  const scheduled: (() => void)[] = [];
  const logs: string[] = [];
  const app = createAppState({
    baseUrl: "http://scope.test",
    fetch: daemon.fetch,
    createSocket: sockets.create,
    timers: fakeTimers,
    random: () => 1,
    storage: storage.storage,
    page: page.env,
    scheduleFrame: (callback) => {
      scheduled.push(callback);
      return () => {};
    },
    log: (message) => logs.push(message),
  });
  return {
    app,
    daemon,
    sockets,
    storage,
    page,
    logs,
    draw: () => {
      for (const callback of scheduled.splice(0)) {
        callback();
      }
    },
    /** Starts and completes the first snapshot. */
    async live(): Promise<void> {
      app.start();
      await flush();
      sockets.current.hello();
      await flush();
    },
  };
}
