import { createSignal } from "solid-js";
import { err, ok } from "ws-error-typescript";
import { clientError, type HttpClient, randomId, TIMEOUT_MS } from "../client/index";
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
}

export interface ActiveCapture {
  readonly requestId: string;
  readonly cancelling: boolean;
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

  async function take(request: TakeCaptureOptions = {}): CommandResult<ApiWire.CaptureResponse> {
    if (active() !== null) {
      return err(clientError("api", "CommandBusy", "A capture is already waiting."));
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
    setActive({ requestId, cancelling: false });
    // Only Stop takes a capture that is not to be kept.
    const discarded = request.persist === false;
    if (discarded) {
      projections.beginStopCapture();
    }
    const result = await pending.run(
      "capture",
      requestId,
      (timeoutMs ?? TIMEOUT_MS.captureDefault) + TIMEOUT_MS.captureMargin,
      (signal) => http.capture(body, { signal, correlationId: requestId }),
    );
    if (discarded) {
      projections.endStopCapture(result.ok ? result.value.capture_id : null);
    }
    setActive(null);
    if (result.ok) {
      projections.rememberMetadata(result.value.metadata);
      if (options.lease.view().owner === "mine") {
        // The daemon renewed our lease with this write.
        void options.lease.refresh();
      }
    }
    return result;
  }

  async function cancel(): CommandResult<void> {
    const current = active();
    if (current === null) {
      return ok();
    }
    const { requestId } = current;
    setActive({ requestId, cancelling: true });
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
      setActive({ requestId, cancelling: false });
    }
    return result;
  }

  return { active, take, cancel };
}
