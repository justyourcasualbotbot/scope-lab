import { createSignal } from "solid-js";
import { err, ok, type Result } from "ws-error-typescript";
import {
  abortedError,
  clientError,
  createWsClient,
  type HttpClient,
  isUnauthorized,
  isUnreachable,
  type SocketFactory,
  type StreamEvent,
  type Timers,
  type WsStatus,
} from "../client/index";
import type { ApiWire, ClientError, PlotFrame } from "../types/index";

export interface ConnectionState {
  /**
   * `connecting`: no data yet. `live`: snapshot and stream. `stale`: data is
   * shown but no longer updated. `unauthorized`: a token is needed.
   */
  readonly phase: "connecting" | "live" | "stale" | "unauthorized";
  /** Why it is not live, when known. */
  readonly error: ClientError | null;
}

export interface Snapshot {
  readonly status: ApiWire.StatusResponse;
  readonly uiConfig: ApiWire.UiConfigResponse | null;
  readonly capabilities: ApiWire.CapabilitiesResponse | null;
  readonly config: ApiWire.HardwareConfigResponse | null;
  readonly captures: readonly ApiWire.CaptureListItem[] | null;
}

export interface ConnectionHooks {
  applySnapshot(snapshot: Snapshot): void;
  /** State changes of an event. Called again when a snapshot replaces the state. */
  applyEvent(event: StreamEvent): void;
  /** Called once per received event, for the log. */
  recordEvent(event: StreamEvent): void;
  applyUiConfig(config: ApiWire.UiConfigResponse): void;
  onFrame(frame: PlotFrame): void;
  onLive(): void;
}

/**
 * Snapshot, then stream (`docs/api_projection.md` §4.1). The socket opens first and
 * events that arrive while the snapshot loads are applied again on top of it.
 */
export function createConnection(options: {
  readonly http: HttpClient;
  readonly hooks: ConnectionHooks;
  readonly wsUrl: string;
  readonly timers: Timers;
  readonly createSocket?: SocketFactory | undefined;
  readonly random?: (() => number) | undefined;
}) {
  const { http, hooks } = options;
  const [state, setState] = createSignal<ConnectionState>({ phase: "connecting", error: null });
  const [wsClientId, setWsClientId] = createSignal<string | null>(null);
  let hasData = false;
  // Changes with every socket change; a snapshot of an older one is discarded.
  let epoch = 0;
  const journals = new Set<StreamEvent[]>();
  let snapshotSequence = 0;
  // Orders the answers that carry a `ui-config`, so that an older one never wins.
  let uiSequence = 0;
  let uiApplied = 0;
  let tokenSequence = 0;
  let disposed = false;

  const waiting = (error: ClientError | null): void => {
    setState({ phase: hasData ? "stale" : "connecting", error });
  };

  function onStatus(status: WsStatus, error?: ClientError): void {
    if (status === "open") {
      return;
    }
    epoch += 1;
    setWsClientId(null);
    if (status === "unauthorized") {
      setState({ phase: "unauthorized", error: error ?? null });
    } else if (status === "waiting") {
      waiting(error ?? null);
    } else if (status === "connecting" && state().phase !== "connecting") {
      // Keeps the last error visible while the next attempt runs.
      waiting(state().error);
    }
  }

  const ws = createWsClient({
    url: options.wsUrl,
    timers: options.timers,
    ...(options.createSocket === undefined ? {} : { createSocket: options.createSocket }),
    ...(options.random === undefined ? {} : { random: options.random }),
    async ticket(signal) {
      if (http.hasToken()) {
        const ticket = await http.createWsTicket({ signal });
        return ticket.ok ? ok(ticket.value.ticket) : ticket;
      }
      // The browser cannot see why an upgrade failed, so ask over HTTP first.
      const status = await http.getStatus({ signal });
      return status.ok ? ok(null) : status;
    },
    handlers: {
      onStatus,
      onHello(hello) {
        epoch += 1;
        setWsClientId(hello.ws_client_id);
        void loadSnapshot();
      },
      onEvent(event) {
        for (const journal of journals) {
          journal.push(event);
        }
        hooks.recordEvent(event);
        hooks.applyEvent(event);
        if (event.type === "config.changed") {
          void (event.payload.target === "ui" ? loadUiConfig() : loadSnapshot());
        }
      },
      onFrame: hooks.onFrame,
    },
  });

  /** Call when a `ui-config` is asked for; the result says once whether its answer still counts. */
  function orderUiConfig(): () => boolean {
    uiSequence += 1;
    const order = uiSequence;
    return () => {
      if (disposed || order < uiApplied) {
        return false;
      }
      uiApplied = order;
      return true;
    };
  }

  async function loadUiConfig(): Promise<void> {
    const isCurrent = orderUiConfig();
    const result = await http.getUiConfig();
    if (result.ok && isCurrent()) {
      hooks.applyUiConfig(result.value);
    }
  }

  async function loadSnapshot(): Promise<void> {
    const startEpoch = epoch;
    snapshotSequence += 1;
    const sequence = snapshotSequence;
    const isCurrentUiConfig = orderUiConfig();
    await replayed(
      () =>
        Promise.all([
          http.getUiConfig(),
          http.getStatus(),
          http.getCapabilities(),
          http.getConfig(),
          http.listCaptures(),
        ]),
      ([uiConfig, status, capabilities, config, captures]) => {
        // A newer snapshot or socket owns the state now.
        if (startEpoch !== epoch || sequence !== snapshotSequence) {
          return false;
        }
        const failed = [status, capabilities, config, captures].flatMap((result) =>
          result.ok ? [] : [result.error],
        );
        if (failed.some(isUnauthorized)) {
          markUnauthorized();
          return false;
        }
        const lost = failed.find(isUnreachable) ?? (status.ok ? undefined : status.error);
        if (lost !== undefined || !status.ok) {
          ws.reconnect(lost ?? clientError("api", "InvalidResponse", "No status from the daemon."));
          return false;
        }
        hooks.applySnapshot({
          status: status.value,
          uiConfig: uiConfig.ok && isCurrentUiConfig() ? uiConfig.value : null,
          capabilities: capabilities.ok ? capabilities.value : null,
          config: config.ok ? config.value : null,
          captures: captures.ok ? (captures.value.captures ?? []) : null,
        });
        hasData = true;
        ws.markStable();
        // A single resource the daemon refused stays empty; its reason is kept here.
        setState({ phase: "live", error: failed[0] ?? null });
        return true;
      },
    );
    if (startEpoch === epoch && sequence === snapshotSequence && state().phase === "live") {
      hooks.onLive();
    }
  }

  function markUnauthorized(): void {
    if (state().phase !== "unauthorized") {
      ws.close("unauthorized");
      const error = clientError("api", "Unauthorized", "The daemon needs a token.", {
        status: 401,
      });
      setState({ phase: "unauthorized", error });
    }
  }

  /**
   * Loads a value while keeping the events that arrive, and applies them again on top of it.
   * Nothing is repeated if `apply` rejects the value: what it would have replaced is newer.
   * `repeats` limits the events to those that the value can undo.
   */
  async function replayed<T>(
    load: () => Promise<T>,
    apply: (value: T) => boolean,
    repeats: (event: StreamEvent) => boolean = () => true,
  ): Promise<T> {
    const journal: StreamEvent[] = [];
    journals.add(journal);
    const value = await load();
    journals.delete(journal);
    if (apply(value)) {
      for (const event of journal.filter(repeats)) {
        hooks.applyEvent(event);
      }
    }
    return value;
  }

  return {
    state,
    replayed,
    wsClientId,
    stats: ws.stats,
    setPreview: ws.setPreview,
    retryNow: ws.retryNow,
    markUnauthorized,
    start(): void {
      // Public route: the theme applies even before sign-in.
      void loadUiConfig();
      ws.connect();
    },
    /** Reloads the snapshot, for example after a change with an unknown outcome. */
    resync(): void {
      if (state().phase === "live") {
        void loadSnapshot();
      }
    },
    /** Keeps the token in memory, checks it, and connects. */
    async submitToken(token: string): Promise<Result<void, ClientError>> {
      if (token.trim() === "") {
        return err(clientError("api", "Unauthorized", "Enter the token."));
      }
      if (!http.setToken(token)) {
        return err(
          clientError("api", "Unauthorized", "This token has characters that cannot be sent."),
        );
      }
      tokenSequence += 1;
      const sequence = tokenSequence;
      const status = await http.getStatus();
      // A newer token decides now, or there is nothing left to connect.
      if (disposed || sequence !== tokenSequence) {
        return err(abortedError());
      }
      if (!status.ok) {
        if (isUnauthorized(status.error)) {
          http.setToken(null);
          setState({ phase: "unauthorized", error: status.error });
        }
        return status;
      }
      waiting(null);
      ws.close();
      ws.connect();
      return ok();
    },
    dispose(): void {
      disposed = true;
      ws.close();
    },
  };
}
