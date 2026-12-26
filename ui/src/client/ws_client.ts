import type { Result } from "ws-error-typescript";
import type { ClientError, PlotFrame, WsEventsWire } from "../types/index";
import { decodeEnvelopeFrame } from "./binary_frame_decoder";
import { isUnauthorized, networkError } from "./errors";
import { systemTimers, type Timers } from "./timers";
import { parseServerMessage } from "./ws_events";

/** The part of `WebSocket` that the client uses. */
export interface SocketLike {
  binaryType: string;
  onmessage: ((event: { readonly data: unknown }) => void) | null;
  onclose: (() => void) | null;
  onerror: (() => void) | null;
  send(data: string): void;
  close(): void;
}

export type SocketFactory = (url: string) => SocketLike;

export type WsStatus = "idle" | "connecting" | "open" | "waiting" | "unauthorized" | "closed";

/** What the daemon reports. `hello` and `pong` belong to the connection itself. */
export type StreamEvent = Exclude<
  WsEventsWire.WsServerEvent,
  WsEventsWire.WsHelloEvent | WsEventsWire.WsPongEvent
>;

export interface WsHandlers {
  onStatus(status: WsStatus, error?: ClientError): void;
  /** Sent once per connection, after the preview subscription was restored. */
  onHello(hello: WsEventsWire.WsHelloPayload): void;
  onEvent(event: StreamEvent): void;
  /** Live preview frames, called directly from the socket. */
  onFrame(frame: PlotFrame): void;
}

export interface WsClientOptions {
  /** Full `ws:` or `wss:` URL of `/ws/stream`, without a ticket. */
  readonly url: string;
  /**
   * A fresh single-use ticket, or null when the daemon needs none. `failures` counts the
   * attempts since the last connection that proved usable.
   */
  readonly ticket: (
    signal: AbortSignal,
    failures: number,
  ) => Promise<Result<string | null, ClientError>>;
  readonly handlers: WsHandlers;
  readonly createSocket?: SocketFactory;
  readonly timers?: Timers;
  readonly random?: () => number;
}

export interface WsStats {
  unknownEvents: number;
  invalidMessages: number;
  invalidFrames: number;
}

export const BACKOFF = { baseMs: 500, maxMs: 10_000 } as const;
const HELLO_TIMEOUT_MS = 10_000;
/** How long a ping may stay without any answer. */
const PONG_TIMEOUT_MS = 5_000;
/** Shorter when something says the connection may be gone, for example after sleep. */
const CHECK_TIMEOUT_MS = 2_000;

export type WsClient = ReturnType<typeof createWsClient>;

export function createWsClient(options: WsClientOptions) {
  const timers = options.timers ?? systemTimers;
  const random = options.random ?? Math.random;
  const createSocket =
    options.createSocket ?? ((url: string) => new WebSocket(url) as unknown as SocketLike);
  const { handlers } = options;

  let status: WsStatus = "idle";
  let socket: SocketLike | null = null;
  // Grows on every teardown, so that callbacks of an old connection do nothing.
  let generation = 0;
  let attempts = 0;
  let previewWanted = false;
  let lastReceivedAt = 0;
  let received = 0;
  let heartbeatMs = 15_000;
  let retryTimer: unknown;
  let helloTimer: unknown;
  let watchTimer: unknown;
  let ticketAbort: AbortController | null = null;
  const stats: WsStats = { unknownEvents: 0, invalidMessages: 0, invalidFrames: 0 };

  function setStatus(next: WsStatus, error?: ClientError): void {
    status = next;
    handlers.onStatus(next, error);
  }

  function teardown(): void {
    generation += 1;
    ticketAbort?.abort();
    ticketAbort = null;
    timers.clearTimeout(retryTimer);
    timers.clearTimeout(helloTimer);
    timers.clearTimeout(watchTimer);
    retryTimer = undefined;
    const old = socket;
    socket = null;
    if (old !== null) {
      old.onmessage = null;
      old.onclose = null;
      old.onerror = null;
      old.close();
    }
  }

  function retryLater(error: ClientError): void {
    teardown();
    const ceiling = Math.min(BACKOFF.maxMs, BACKOFF.baseMs * 2 ** attempts);
    attempts += 1;
    retryTimer = timers.setTimeout(() => void openSocket(), ceiling * (0.5 + random() / 2));
    setStatus("waiting", error);
  }

  async function openSocket(): Promise<void> {
    teardown();
    const current = generation;
    ticketAbort = new AbortController();
    setStatus("connecting");
    const ticket = await options.ticket(ticketAbort.signal, attempts);
    if (current !== generation) {
      return;
    }
    if (!ticket.ok) {
      if (isUnauthorized(ticket.error)) {
        teardown();
        setStatus("unauthorized", ticket.error);
      } else {
        retryLater(ticket.error);
      }
      return;
    }
    const query = ticket.value === null ? "" : `?ticket=${encodeURIComponent(ticket.value)}`;
    let created: SocketLike;
    try {
      created = createSocket(`${options.url}${query}`);
    } catch {
      retryLater(networkError());
      return;
    }
    socket = created;
    created.binaryType = "arraybuffer";
    created.onmessage = (event) => {
      if (current === generation) {
        receive(event.data);
      }
    };
    const lost = (): void => {
      if (current === generation) {
        retryLater(networkError());
      }
    };
    created.onclose = lost;
    created.onerror = lost;
    helloTimer = timers.setTimeout(lost, HELLO_TIMEOUT_MS);
  }

  function receive(data: unknown): void {
    lastReceivedAt = timers.now();
    received += 1;
    if (data instanceof ArrayBuffer) {
      const decoded = decodeEnvelopeFrame(data);
      if (decoded.ok && decoded.value.kind === "preview") {
        handlers.onFrame(decoded.value.frame);
      } else {
        stats.invalidFrames += 1;
      }
      return;
    }
    const message = typeof data === "string" ? parseServerMessage(data) : null;
    if (message === null || message.kind === "invalid") {
      stats.invalidMessages += 1;
    } else if (message.kind === "unknown") {
      stats.unknownEvents += 1;
    } else if (message.event.type === "hello") {
      timers.clearTimeout(helloTimer);
      heartbeatMs = Math.max(1, message.event.payload.heartbeat_interval_s || 15) * 1000;
      setStatus("open");
      if (previewWanted) {
        sendPreview();
      }
      timers.clearTimeout(watchTimer);
      watch(heartbeatMs);
      handlers.onHello(message.event.payload);
    } else if (message.event.type !== "pong") {
      handlers.onEvent(message.event);
    }
  }

  // Browsers hide protocol pings, so a silent socket is asked for a `pong`.
  function watch(delayMs: number): void {
    watchTimer = timers.setTimeout(() => {
      const silentMs = timers.now() - lastReceivedAt;
      if (silentMs < heartbeatMs) {
        watch(heartbeatMs - silentMs);
      } else {
        ping(PONG_TIMEOUT_MS);
      }
    }, delayMs);
  }

  /** Asks for a sign of life and reconnects when none comes in time. */
  function ping(timeoutMs: number): void {
    timers.clearTimeout(watchTimer);
    const heard = received;
    send({ type: "ping", client_ts_ms: Math.round(timers.now()) });
    watchTimer = timers.setTimeout(() => {
      // Anything that arrived meanwhile proves the connection.
      if (received === heard) {
        retryLater(networkError());
      } else {
        watch(0);
      }
    }, timeoutMs);
  }

  function send(message: Readonly<Record<string, unknown>>): void {
    try {
      socket?.send(JSON.stringify(message));
    } catch {
      // A closing socket reports itself through onclose.
    }
  }

  function sendPreview(): void {
    send({ type: "subscribe", preview_enabled: previewWanted });
  }

  return {
    connect(): void {
      if (status !== "open" && status !== "connecting") {
        void openSocket();
      }
    },
    /**
     * For example when the page becomes visible: skips the backoff delay, or checks that an
     * open connection still answers.
     */
    retryNow(): void {
      if (status === "waiting") {
        void openSocket();
      } else if (status === "open") {
        ping(CHECK_TIMEOUT_MS);
      }
    },
    /** Drops the current connection and tries again after the backoff delay. */
    reconnect(error: ClientError): void {
      if (status !== "closed" && status !== "unauthorized" && status !== "idle") {
        retryLater(error);
      }
    },
    /** Call when the connection proved usable; resets the backoff. */
    markStable(): void {
      attempts = 0;
    },
    /** Stops for good until `connect()`; no retries. */
    close(next: "closed" | "unauthorized" = "closed"): void {
      teardown();
      setStatus(next);
    },
    setPreview(enabled: boolean): void {
      previewWanted = enabled;
      if (status === "open") {
        sendPreview();
      }
    },
    stats: (): Readonly<WsStats> => ({ ...stats }),
  };
}
