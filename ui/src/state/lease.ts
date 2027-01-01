import { createSignal } from "solid-js";
import { ok } from "ws-error-typescript";
import { type HttpClient, TIMEOUT_MS, type Timers } from "../client/index";
import type { ApiWire, CommonWire } from "../types/index";
import type { CommandResult, PendingCommands } from "./pending_commands";

export interface LeaseView {
  /** `none`: Observe mode. `mine`: this tab holds Manual. */
  readonly owner: "none" | "mine" | "other";
  readonly holderId: string | null;
  /** Seconds until the lease expires, counted down locally. */
  readonly remainingS: number;
}

const TICK_MS = 1000;
/** An active user renews after this share of the idle timeout. */
const RENEW_AFTER = 0.25;

/**
 * Manual control. The daemon resets the idle deadline only for acquire, renew, and
 * writes with our `holder_id`, so this renews while the tab is in use and stops
 * when the user is idle, which lets the lease expire.
 */
export function createLease(options: {
  readonly http: HttpClient;
  readonly pending: PendingCommands;
  readonly timers: Timers;
  readonly holderId: string;
  readonly wsClientId: () => string | null;
  /** False while disconnected. */
  readonly online: () => boolean;
}) {
  const { http, pending, timers, holderId } = options;
  const [entry, setEntry] = createSignal<{ lease: CommonWire.LeaseStatus; at: number } | null>(
    null,
  );
  const [now, setNow] = createSignal(timers.now());
  let ticker: unknown;
  let activeAt = Number.NEGATIVE_INFINITY;
  let renewedAt = Number.NEGATIVE_INFINITY;
  let fullMs = 0;
  let renewing = false;
  let disposed = false;
  let asksFirst = false;
  // Changes whenever the lease is learned from elsewhere than a renew answer.
  let epoch = 0;

  const isMine = (lease: CommonWire.LeaseStatus): boolean =>
    lease.mode === "manual" && lease.holder_id === holderId;

  function store(lease: CommonWire.LeaseStatus): void {
    // A late answer must not start the countdown again.
    if (disposed) {
      return;
    }
    const at = timers.now();
    setEntry({ lease, at });
    setNow(at);
    timers.clearTimeout(ticker);
    if (lease.mode === "manual") {
      tick();
    }
    if (isMine(lease)) {
      fullMs = Math.max(fullMs, (lease.remaining_s ?? 0) * 1000);
    }
  }

  function tick(): void {
    ticker = timers.setTimeout(() => {
      setNow(timers.now());
      void maybeRenew();
      tick();
    }, TICK_MS);
  }

  function apply(lease: CommonWire.LeaseStatus): void {
    epoch += 1;
    store(lease);
  }

  async function refresh(): Promise<void> {
    const before = epoch;
    const result = await http.getLock();
    if (result.ok && epoch === before) {
      store(result.value);
    }
  }

  /** `acquire` and `release`. */
  async function change(
    action: "acquire" | "release",
    kind: "control_acquire" | "control_release",
  ): CommandResult<void> {
    const before = epoch;
    const result = await send(action, kind);
    if (!result.ok) {
      if (result.error.kind === "api") {
        await refresh();
      }
      return result;
    }
    const { lease } = result.value;
    const current = entry()?.lease;
    if (epoch === before) {
      if (action === "acquire") {
        // A new lease; the daemon's idle timeout may have changed.
        fullMs = 0;
      }
      apply(lease);
    } else if (current?.mode !== lease.mode || current?.holder_id !== lease.holder_id) {
      // Something newer arrived meanwhile and disagrees: the daemon knows which one holds.
      await refresh();
    }
    return ok();
  }

  async function send(
    action: ApiWire.LockAction,
    kind: "control_acquire" | "control_release" | "control_renew",
  ): CommandResult<ApiWire.LockResponse> {
    const id = http.nextCorrelationId();
    const wsClientId = options.wsClientId();
    return pending.run(kind, id, TIMEOUT_MS.fast, (signal) =>
      http.postLock(
        {
          action,
          holder_id: holderId,
          ...(wsClientId === null ? {} : { ws_client_id: wsClientId }),
        },
        { signal, correlationId: id },
      ),
    );
  }

  async function renew(): Promise<void> {
    if (renewing) {
      return;
    }
    renewing = true;
    renewedAt = timers.now();
    const before = epoch;
    const result = await send("renew", "control_renew");
    renewing = false;
    if (result.ok) {
      if (epoch === before) {
        store(result.value.lease);
      }
    } else if (result.error.kind === "api") {
      await refresh();
    }
  }

  async function maybeRenew(): Promise<void> {
    const current = entry();
    if (current === null || !isMine(current.lease) || !options.online()) {
      return;
    }
    if (activeAt > renewedAt && timers.now() - renewedAt >= fullMs * RENEW_AFTER) {
      await renew();
    }
  }

  return {
    view(): LeaseView {
      const current = entry();
      if (current === null || current.lease.mode !== "manual") {
        return { owner: "none", holderId: null, remainingS: 0 };
      }
      const elapsedS = Math.max(0, now() - current.at) / 1000;
      return {
        owner: isMine(current.lease) ? "mine" : "other",
        holderId: current.lease.holder_id ?? null,
        remainingS: Math.max(0, (current.lease.remaining_s ?? 0) - elapsedS),
      };
    },
    apply,
    refresh,
    acquire(): CommandResult<void> {
      // The click that asks for control is no reason to renew it.
      renewedAt = timers.now();
      return change("acquire", "control_acquire");
    },
    release: (): CommandResult<void> => change("release", "control_release"),
    /**
     * A reload or a closed window gives control back. Nobody waits for the answer: if the request
     * gets lost, the daemon's timeout for a dropped socket still ends the lease.
     */
    releaseOnLeave(sure: boolean): void {
      const current = entry();
      if (!sure && asksFirst) {
        return;
      }
      if (current !== null && isMine(current.lease)) {
        void http.postLock({ action: "release", holder_id: holderId }, { keepalive: true });
      }
    },
    /** While the browser asks before it leaves the page, the user may still stay. */
    setAsksBeforeLeaving(asks: boolean): void {
      asksFirst = asks;
    },
    noteActivity(): void {
      activeAt = timers.now();
      void maybeRenew();
    },
    /** The daemon shortens the lease when our socket drops; bind it to the new one. */
    afterReconnect(): void {
      const current = entry();
      // A user who walked away keeps the short deadline and loses the lease.
      if (
        current !== null &&
        isMine(current.lease) &&
        current.lease.ws_client_id !== options.wsClientId() &&
        timers.now() - activeAt < fullMs
      ) {
        void renew();
      }
    },
    dispose(): void {
      disposed = true;
      timers.clearTimeout(ticker);
    },
  };
}
