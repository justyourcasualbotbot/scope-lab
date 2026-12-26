import { err, ok, type Result } from "ws-error-typescript";
import {
  abortedError,
  type EnvelopeQuery,
  envelopeToPlotFrame,
  type HttpClient,
  type StreamEvent,
  TIMEOUT_MS,
} from "../client/index";
import type { ApiWire, ClientError, PlotFrame } from "../types/index";
import type { CommandResult, PendingCommands } from "./pending_commands";
import type { ProjectionStore } from "./projection_store";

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
  /** Applies a loaded value without losing events that arrive while it loads. */
  readonly replayed: <T>(
    load: () => Promise<T>,
    apply: (value: T) => boolean,
    repeats: (event: StreamEvent) => boolean,
  ) => Promise<T>;
}) {
  const { http, pending, projections } = options;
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
    async refresh(): CommandResult<void> {
      const result = await options.replayed(
        () => http.listCaptures(),
        (loaded) => {
          if (loaded.ok) {
            projections.replaceCaptures(loaded.value.captures ?? []);
          }
          return loaded.ok;
        },
        // Old events of other kinds, such as a lease, must not come back.
        (event) => event.type === "capture.ready" || event.type === "capture.persisted",
      );
      return result.ok ? ok() : result;
    },
    loadMetadata,
    loadEnvelope,
    cancelEnvelope(slot = "main"): void {
      slots.get(slot)?.abort();
      slots.delete(slot);
    },
    analyze(request: AnalysisRequest): CommandResult<ApiWire.AnalyzeResponse> {
      const id = http.nextCorrelationId();
      const body: ApiWire.AnalyzeRequest = {
        capture_id: request.captureId,
        plugin: request.plugin,
        ...(request.params === undefined ? {} : { params: { ...request.params } }),
        ...(request.tStartNs === undefined ? {} : { t_start_ns: Math.floor(request.tStartNs) }),
        ...(request.tEndNs === undefined ? {} : { t_end_ns: Math.ceil(request.tEndNs) }),
      };
      return pending.run("analyze", id, TIMEOUT_MS.query, (signal) =>
        http.analyze(body, { signal, correlationId: id }),
      );
    },
    /** The raw `.bin` as a Blob, which works with a token. */
    fetchRaw: (captureId: string, signal?: AbortSignal) => http.getRawBin(captureId, { signal }),
    fetchSidecar: (captureId: string, signal?: AbortSignal) =>
      http.getRawSidecar(captureId, { signal }),
    dispose(): void {
      for (const controller of slots.values()) {
        controller.abort();
      }
      slots.clear();
    },
  };
}
