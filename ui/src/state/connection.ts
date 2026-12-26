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
}

/** What a snapshot can lack when the daemon refused it. */
export type Resources = Pick<Snapshot, "capabilities" | "config">;

/** A refused resource is asked for again after these delays. */
const RESOURCE_RETRY_MS = [1000, 3000, 9000] as const;

export interface ConnectionHooks {
  applySnapshot(snapshot: Snapshot): void;
  /** Resources that arrived after their snapshot. */
  applyResources(resources: Resources): void;
  /** State changes of an event. Called again when a snapshot replaces the state. */
  applyEvent(event: StreamEvent): void;
  /** Called once per received event, for the log. */
  recordEvent(event: StreamEvent): void;
  applyUiConfig(config: ApiWire.UiConfigResponse): void;
  onFrame(frame: PlotFrame): void;
  /** A new socket is up; for what loads beside the snapshot. */
  onConnected(): void;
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
  const { http, hooks, timers } = options;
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
  let resourceTimer: unknown;
  // The daemon answered a request with an `Origin` header, so that is not why the socket fails.
  let originAccepted = false;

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
    timers,
    ...(options.createSocket === undefined ? {} : { createSocket: options.createSocket }),
    ...(options.random === undefined ? {} : { random: options.random }),
    async ticket(signal, failures) {
      if (http.hasToken()) {
        const ticket = await http.createWsTicket({ signal });
        return ticket.ok ? ok(ticket.value.ticket) : ticket;
      }
      // The browser cannot see why an upgrade failed, so ask over HTTP first.
      const status = await http.getStatus({ signal });
      if (!status.ok) {
        return status;
      }
      // That GET carries no `Origin`, the socket does. After two failures, a POST finds out
      // whether the daemon refuses the address. A ticket that it gets is used.
      if (failures >= 2 && !originAccepted) {
        const ticket = await http.createWsTicket({ signal });
        if (ticket.ok) {
          originAccepted = true;
          return ok(ticket.value.ticket);
        }
        if (ticket.error.code === "ForbiddenOrigin") {
          return ticket;
        }
      }
      return ok(null);
    },
    handlers: {
      onStatus,
      onHello(hello) {
        epoch += 1;
        originAccepted = false;
        setWsClientId(hello.ws_client_id);
        void loadSnapshot();
        hooks.onConnected();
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
    timers.clearTimeout(resourceTimer);
    await replayed(
      () =>
        Promise.all([
          http.getUiConfig(),
          http.getStatus(),
          http.getCapabilities(),
          http.getConfig(),
        ]),
      ([uiConfig, status, capabilities, config]) => {
        // A newer snapshot or socket owns the state now.
        if (startEpoch !== epoch || sequence !== snapshotSequence) {
          return false;
        }
        const failed = [status, capabilities, config].flatMap((result) =>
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
        });
        hasData = true;
        ws.markStable();
        // A single resource the daemon refused stays empty; its reason is kept here.
        setState({ phase: "live", error: failed[0] ?? null });
        if (failed.length > 0) {
          retryResources(sequence, { capabilities: !capabilities.ok, config: !config.ok }, 0);
        }
        return true;
      },
      // A snapshot has no captures, and their list may be newer than these events.
      (event) => !event.type.startsWith("capture."),
    );
    if (startEpoch === epoch && sequence === snapshotSequence && state().phase === "live") {
      hooks.onLive();
    }
  }

  function retryResources(
    sequence: number,
    missing: { readonly capabilities: boolean; readonly config: boolean },
    tries: number,
  ): void {
    const delay = RESOURCE_RETRY_MS[tries];
    if (delay === undefined) {
      return;
    }
    const startEpoch = epoch;
    const isOutdated = (): boolean => startEpoch !== epoch || sequence !== snapshotSequence;
    resourceTimer = timers.setTimeout(() => {
      void replayed(
        () =>
          Promise.all([
            missing.capabilities ? http.getCapabilities() : null,
            missing.config ? http.getConfig() : null,
          ]),
        ([capabilities, config]) => {
          if (isOutdated() || state().phase !== "live") {
            return false;
          }
          hooks.applyResources({
            capabilities: capabilities?.ok ? capabilities.value : null,
            config: config?.ok ? config.value : null,
          });
          const failed = [capabilities, config].flatMap((result) =>
            result === null || result.ok ? [] : [result.error],
          );
          setState({ phase: "live", error: failed[0] ?? null });
          if (failed.length > 0) {
            const still = {
              capabilities: capabilities?.ok === false,
              config: config?.ok === false,
            };
            retryResources(sequence, still, tries + 1);
          }
          return true;
        },
        (event) => event.type === "hardware.config_applied",
      );
    }, delay);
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
        // Nobody confirmed this token, so it is not kept.
        http.setToken(null);
        if (isUnauthorized(status.error)) {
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
      timers.clearTimeout(resourceTimer);
      ws.close();
    },
  };
}
