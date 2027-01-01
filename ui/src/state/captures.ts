import { createSignal } from "solid-js";
import { err, ok, type Result } from "ws-error-typescript";
import {
  abortedError,
  type EnvelopeQuery,
  envelopeToPlotFrame,
  type HttpClient,
  isUnauthorized,
  type StreamEvent,
  TIMEOUT_MS,
  type Timers,
} from "../client/index";
import type { ApiWire, ClientError, PlotFrame } from "../types/index";
import type { CommandResult, PendingCommands } from "./pending_commands";
import { MAX_CAPTURES, type ProjectionStore } from "./projection_store";

/** Loading of the list, which is not part of the connection snapshot. */
export interface CaptureListState {
  readonly loading: boolean;
  /** A list arrived at least once. */
  readonly loaded: boolean;
  /** Why the last try failed; another one follows by itself. */
  readonly error: ClientError | null;
}

const RETRY_MS = { first: 2000, max: 30_000 } as const;
/** Several saved captures in a row are read back with one request. */
const SOON_MS = 1000;

export interface EnvelopeRequest extends EnvelopeQuery {
  readonly captureId: string;
  /** A new request aborts the older one of the same slot. Default `main`. */
  readonly slot?: string;
}

export interface EnvelopeData {
  readonly captureId: string;
  readonly frame: PlotFrame;
  /** Filled when `transitions` was asked for. */
  readonly transitions: readonly ApiWire.DigitalRleTransition[];
  /** True: `transitions` covers only the start of the window. */
  readonly transitionsTruncated: boolean;
}

export interface AnalysisRequest {
  readonly captureId: string;
  readonly plugin: string;
  readonly params?: Readonly<Record<string, unknown>>;
  readonly tStartNs?: number;
  readonly tEndNs?: number;
}

export function createCaptures(options: {
  readonly http: HttpClient;
  readonly pending: PendingCommands;
  readonly projections: ProjectionStore;
  readonly timers: Timers;
  /** Applies a loaded value without losing events that arrive while it loads. */
  readonly replayed: <T>(
    load: () => Promise<T>,
    apply: (value: T) => boolean,
    repeats: (event: StreamEvent) => boolean,
  ) => Promise<T>;
}) {
  const { http, pending, projections, timers } = options;
  const [list, setList] = createSignal<CaptureListState>({
    loading: false,
    loaded: false,
    error: null,
  });
  const listAbort = new AbortController();
  let listRequest: Promise<Result<void, ClientError>> | null = null;
  let listAgain = false;
  let listFailures = 0;
  let retryTimer: unknown;
  let soonTimer: unknown;
  const slots = new Map<string, AbortController>();
  /** Metadata requests on the way, so that a picture and its envelope share one. */
  const metadataRequests = new Map<string, CommandResult<ApiWire.CaptureMetadataResponse>>();

  /** Drops a capture that the daemon no longer has from the list. */
  function noteMissing(captureId: string, error: ClientError): void {
    if (error.code === "CaptureNotFound") {
      projections.removeCapture(captureId);
    }
  }

  async function requestMetadata(
    captureId: string,
  ): CommandResult<ApiWire.CaptureMetadataResponse> {
    const result = await http.getCapture(captureId);
    metadataRequests.delete(captureId);
    if (!result.ok) {
      noteMissing(captureId, result.error);
      return result;
    }
    projections.rememberMetadata(result.value.metadata);
    return ok({ ...result.value, temporary: result.value.temporary ?? false });
  }

  function loadMetadata(captureId: string): CommandResult<ApiWire.CaptureMetadataResponse> {
    let request = metadataRequests.get(captureId);
    if (request === undefined) {
      request = requestMetadata(captureId);
      metadataRequests.set(captureId, request);
    }
    return request;
  }

  async function readList(): Promise<Result<void, ClientError>> {
    const result = await options.replayed(
      () => http.listCaptures({ limit: MAX_CAPTURES, signal: listAbort.signal }),
      (loaded) => {
        if (loaded.ok) {
          projections.replaceCaptures(loaded.value.captures ?? []);
        }
        return loaded.ok;
      },
      // Old events of other kinds, such as a lease, must not come back.
      (event) => event.type.startsWith("capture."),
    );
    return result.ok ? ok() : result;
  }

  async function loadList(): Promise<Result<void, ClientError>> {
    setList((current) => ({ ...current, loading: true }));
    let result: Result<void, ClientError>;
    do {
      listAgain = false;
      result = await readList();
    } while (listAgain && result.ok);
    listRequest = null;
    if (listAbort.signal.aborted) {
      return result;
    }
    if (result.ok) {
      listFailures = 0;
      setList({ loading: false, loaded: true, error: null });
    } else {
      const { error } = result;
      setList((current) => ({ ...current, loading: false, error }));
      if (!isUnauthorized(error)) {
        const delay = Math.min(RETRY_MS.max, RETRY_MS.first * 2 ** listFailures);
        listFailures += 1;
        retryTimer = timers.setTimeout(() => void refresh(), delay);
      }
    }
    return result;
  }

  /** Never two requests at once: a call during one asks for another one after it. */
  function refresh(): Promise<Result<void, ClientError>> {
    timers.clearTimeout(retryTimer);
    if (listRequest === null) {
      listRequest = loadList();
    } else {
      listAgain = true;
    }
    return listRequest;
  }

  async function loadEnvelope(
    request: EnvelopeRequest,
  ): Promise<Result<EnvelopeData, ClientError>> {
    const { captureId, slot = "main", ...query } = request;
    slots.get(slot)?.abort();
    const controller = new AbortController();
    slots.set(slot, controller);
    const { signal } = controller;
    // The envelope does not say whether the trigger fired.
    const known = projections.metadataFor(captureId);
    const [envelope, metadata] = await Promise.all([
      http.getEnvelope(captureId, query, { signal }),
      known === undefined ? loadMetadata(captureId) : null,
    ]);
    if (signal.aborted) {
      return err(abortedError());
    }
    slots.delete(slot);
    if (!envelope.ok) {
      noteMissing(captureId, envelope.error);
      return envelope;
    }
    const sample = known ?? (metadata?.ok ? metadata.value.metadata : undefined);
    const frame = envelopeToPlotFrame(envelope.value, {
      triggerFired: sample?.trigger_fired ?? false,
    });
    if (!frame.ok) {
      return frame;
    }
    return ok({
      captureId,
      frame: frame.value,
      transitions: envelope.value.digital_rle ?? [],
      transitionsTruncated: envelope.value.digital_rle_truncated ?? false,
    });
  }

  return {
    list,
    refresh,
    refreshSoon(): void {
      soonTimer ??= timers.setTimeout(() => {
        soonTimer = undefined;
        void refresh();
      }, SOON_MS);
    },
    loadMetadata,
    loadEnvelope,
    cancelEnvelope(slot = "main"): void {
      slots.get(slot)?.abort();
      slots.delete(slot);
    },
    analyze(
      request: AnalysisRequest,
      cancel?: AbortSignal,
    ): CommandResult<ApiWire.AnalyzeResponse> {
      const id = http.nextCorrelationId();
      const body: ApiWire.AnalyzeRequest = {
        capture_id: request.captureId,
        plugin: request.plugin,
        ...(request.params === undefined ? {} : { params: { ...request.params } }),
        ...(request.tStartNs === undefined ? {} : { t_start_ns: Math.floor(request.tStartNs) }),
        ...(request.tEndNs === undefined ? {} : { t_end_ns: Math.ceil(request.tEndNs) }),
      };
      return pending.run("analyze", id, TIMEOUT_MS.query, (signal) =>
        http.analyze(body, {
          signal: cancel === undefined ? signal : AbortSignal.any([signal, cancel]),
          correlationId: id,
        }),
      );
    },
    /** The files of a capture as Blobs, which works with a token. */
    fetchRaw: (captureId: string, signal?: AbortSignal) => http.getRawBin(captureId, { signal }),
    fetchSidecar: (captureId: string, signal?: AbortSignal) =>
      http.getRawSidecar(captureId, { signal }),
    dispose(): void {
      listAbort.abort();
      timers.clearTimeout(retryTimer);
      timers.clearTimeout(soonTimer);
      for (const controller of slots.values()) {
        controller.abort();
      }
      slots.clear();
    },
  };
}
