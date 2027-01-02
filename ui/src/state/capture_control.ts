import { createSignal } from "solid-js";
import { err, ok } from "ws-error-typescript";
import { abortedError, clientError, type HttpClient, randomId, TIMEOUT_MS } from "../client/index";
import type { ApiWire } from "../types/index";
import type { LeaseView } from "./lease";
import type { CommandResult, PendingCommands } from "./pending_commands";
import type { ProjectionStore } from "./projection_store";

export interface TakeCaptureOptions {
  /** False: keep in memory only. Daemon default when absent. */
  readonly persist?: boolean;
  /** Trigger wait time. Default: the browser setting, else the daemon's. Null: the daemon's. */
  readonly timeoutMs?: number | null;
  /** Same ID as an earlier try returns that capture instead of a new one. */
  readonly requestId?: string;
  /**
   * The user did not ask to wait for it: it never shows as waiting, and the next capture takes
   * its place.
   */
  readonly background?: boolean;
}

export interface ActiveCapture {
  readonly requestId: string;
  readonly cancelling: boolean;
  readonly background: boolean;
}

const CANCEL_RETRY_MS = 200;

export type CaptureControl = ReturnType<typeof createCaptureControl>;

export function createCaptureControl(options: {
  readonly http: HttpClient;
  readonly pending: PendingCommands;
  readonly projections: ProjectionStore;
  readonly holderId: string;
  readonly defaultTimeoutMs: () => number | null;
  readonly lease: { view(): LeaseView; refresh(): Promise<void> };
  readonly delay: (ms: number) => Promise<void>;
}) {
  const { http, pending, projections, holderId } = options;
  const [active, setActive] = createSignal<ActiveCapture | null>(null);

  /** Settles when the running capture is over, which frees the daemon for the next one. */
  let over: Promise<unknown> = Promise.resolve();
  /** Counts what ends a wait for that: the next capture, a cancel, and Run. */
  let turn = 0;

  const busy = () => err(clientError("api", "CommandBusy", "A capture is already waiting."));

  async function take(request: TakeCaptureOptions = {}): CommandResult<ApiWire.CaptureResponse> {
    turn += 1;
    const mine = turn;
    if (active()?.background) {
      // The one that runs now: a later capture sets a new one.
      const before = over;
      const room = await cancelActive();
      // Unknown to the daemon: the capture is over, and its answer on the way.
      if (room.ok || room.error.code === "CaptureNotFound") {
        await before;
      } else if (mine === turn && active() !== null) {
        return room;
      }
      if (mine !== turn) {
        return err(abortedError());
      }
    }
    if (active() !== null) {
      return busy();
    }
    const requestId = request.requestId ?? randomId("cap-req");
    const wanted = request.timeoutMs === undefined ? options.defaultTimeoutMs() : request.timeoutMs;
    const timeoutMs = wanted ?? undefined;
    const body: ApiWire.CaptureRequest = {
      request_id: requestId,
      holder_id: holderId,
      ...(request.persist === undefined ? {} : { persist: request.persist }),
      ...(timeoutMs === undefined ? {} : { timeout_ms: timeoutMs }),
    };
    const background = request.background ?? false;
    setActive({ requestId, cancelling: false, background });
    const running = pending.run(
      "capture",
      requestId,
      (timeoutMs ?? TIMEOUT_MS.captureDefault) + TIMEOUT_MS.captureMargin,
      (signal) => http.capture(body, { signal, correlationId: requestId }),
    );
    over = running.then(() => setActive(null));
    await over;
    const result = await running;
    if (result.ok) {
      projections.rememberMetadata(result.value.metadata);
      if (options.lease.view().owner === "mine") {
        // The daemon renewed our lease with this write.
        void options.lease.refresh();
      }
    }
    return result;
  }

  async function cancelActive(): CommandResult<void> {
    const current = active();
    if (current === null) {
      return ok();
    }
    const { requestId } = current;
    setActive({ ...current, cancelling: true });
    const send = () => {
      const id = http.nextCorrelationId();
      return pending.run("capture_cancel", id, TIMEOUT_MS.fast, (signal) =>
        http.cancelCapture(
          { request_id: requestId, holder_id: holderId },
          { signal, correlationId: id },
        ),
      );
    };
    let result = await send();
    // The cancel can overtake the capture on its way to the daemon.
    if (!result.ok && result.error.code === "CaptureNotFound") {
      await options.delay(CANCEL_RETRY_MS);
      if (active()?.requestId !== requestId) {
        return ok();
      }
      result = await send();
    }
    if (result.ok) {
      return ok();
    }
    if (active()?.requestId === requestId) {
      setActive({ ...current, cancelling: false });
    }
    return result;
  }

  return {
    active,
    take,
    /** Also ends a `take` that still waits for the capture before it. */
    cancel(): CommandResult<void> {
      turn += 1;
      return cancelActive();
    },
    /** Ends the background capture and whatever waits to take its place; no other one. */
    dropBackground(): void {
      turn += 1;
      if (active()?.background) void cancelActive();
    },
  };
}
