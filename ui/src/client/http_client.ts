import { err, type Result } from "ws-error-typescript";
import type { ApiWire, ClientError } from "../types/index";
import { clientError } from "./errors";
import { createRequester, type FetchLike, type RequestSpec } from "./request";
import { randomId, systemTimers, type Timers } from "./timers";

/** Client timeouts from `docs/api_projection.md` §2. */
export const TIMEOUT_MS = {
  fast: 5_000,
  query: 15_000,
  /** Not in the projection: opening a USB device may take longer than a status read. */
  hardware: 15_000,
  /** Not in the projection: a long capture list takes the daemon a while. */
  list: 30_000,
  /** Not in the projection: raw files can be tens of MiB on a slow link. */
  download: 300_000,
  /** A change of a profile waits for the oscilloscope and then for the disk. */
  profile: 15_000,
  captureDefault: 5_000,
  captureMargin: 10_000,
} as const;

export interface CallOptions {
  readonly signal?: AbortSignal | undefined;
  readonly correlationId?: string | undefined;
}

export interface EnvelopeQuery {
  readonly tStartNs?: number | undefined;
  readonly tEndNs?: number | undefined;
  readonly bins?: number | undefined;
  readonly channels?: readonly string[] | undefined;
  readonly transitions?: boolean | undefined;
}

export interface HttpClientOptions {
  /** Empty for same-origin requests. */
  readonly baseUrl?: string;
  readonly fetch?: FetchLike;
  readonly timers?: Timers;
  /** Called when the daemon rejects the current token. */
  readonly onUnauthorized?: () => void;
}

type Call<T> = Promise<Result<T, ClientError>>;

export type HttpClient = ReturnType<typeof createHttpClient>;

export function createHttpClient(options: HttpClientOptions = {}) {
  const baseUrl = options.baseUrl ?? "";
  // The token stays in this closure: never storage, never a URL.
  let token: string | null = null;
  const session = randomId("ui");
  let sequence = 0;
  const nextCorrelationId = (): string => {
    sequence += 1;
    return `${session}-${sequence}`;
  };
  const send = createRequester({
    baseUrl,
    fetch: options.fetch ?? ((url, init) => globalThis.fetch(url, init)),
    timers: options.timers ?? systemTimers,
    getToken: () => token,
    nextCorrelationId,
    onUnauthorized: options.onUnauthorized,
  });

  type Extra = CallOptions & { readonly timeoutMs?: number; readonly body?: unknown };
  const json = <T>(method: RequestSpec["method"], path: string, extra: Extra = {}): Call<T> =>
    send<T>({
      ...extra,
      method,
      path,
      expect: "json",
      timeoutMs: extra.timeoutMs ?? TIMEOUT_MS.fast,
    });

  /** Calls `build` with the encoded ID, or fails for IDs that would change the path. */
  function withCapture<T>(captureId: string, build: (base: string) => Call<T>): Call<T> {
    if (captureId === "" || captureId === "." || captureId === "..") {
      return Promise.resolve(
        err(clientError("api", "InvalidCaptureId", "This is not a valid capture ID.")),
      );
    }
    return build(`/api/v1/captures/${encodeURIComponent(captureId)}`);
  }

  const changeProfiles = (action: "use" | "save" | "delete", body: unknown, o?: CallOptions) =>
    json<ApiWire.SettingsProfileChangeResponse>("POST", `/api/v1/settings-profiles/${action}`, {
      ...o,
      body,
      timeoutMs: TIMEOUT_MS.profile,
    });

  return {
    nextCorrelationId,

    /** Returns false for a token that cannot be sent in a header. */
    setToken(value: string | null): boolean {
      const trimmed = value?.trim() ?? "";
      if (trimmed !== "" && !/^[\x21-\x7e]+$/.test(trimmed)) {
        return false;
      }
      token = trimmed === "" ? null : trimmed;
      return true;
    },
    hasToken: (): boolean => token !== null,

    getStatus: (o?: CallOptions) => json<ApiWire.StatusResponse>("GET", "/api/v1/status", o),
    getCapabilities: (o?: CallOptions) =>
      json<ApiWire.CapabilitiesResponse>("GET", "/api/v1/capabilities", o),
    getConfig: (o?: CallOptions) =>
      json<ApiWire.HardwareConfigResponse>("GET", "/api/v1/config", o),
    putConfig: (
      body: ApiWire.UpdateHardwareConfigRequest,
      o: CallOptions & { readonly dryRun?: boolean } = {},
    ) =>
      json<ApiWire.UpdateHardwareConfigResponse>(
        "PUT",
        o.dryRun ? "/api/v1/config?dry_run=true" : "/api/v1/config",
        { ...o, body },
      ),

    listSettingsProfiles: (o?: CallOptions) =>
      json<ApiWire.SettingsProfileListResponse>("GET", "/api/v1/settings-profiles", o),
    useSettingsProfile: (body: ApiWire.UseSettingsProfileRequest, o?: CallOptions) =>
      changeProfiles("use", body, o),
    saveSettingsProfile: (body: ApiWire.SaveSettingsProfileRequest, o?: CallOptions) =>
      changeProfiles("save", body, o),
    deleteSettingsProfile: (body: ApiWire.DeleteSettingsProfileRequest, o?: CallOptions) =>
      changeProfiles("delete", body, o),

    capture: (body: ApiWire.CaptureRequest, o?: CallOptions) =>
      json<ApiWire.CaptureResponse>("POST", "/api/v1/capture", {
        ...o,
        body: { ...body, source: "ui" },
        timeoutMs: (body.timeout_ms ?? TIMEOUT_MS.captureDefault) + TIMEOUT_MS.captureMargin,
      }),
    cancelCapture: (body: ApiWire.CancelCaptureRequest, o?: CallOptions) =>
      json<ApiWire.CancelCaptureResponse>("POST", "/api/v1/capture/cancel", { ...o, body }),

    /** Newest first; `limit` as far as the daemon supports it. */
    listCaptures: (o: CallOptions & { readonly limit?: number } = {}) =>
      json<ApiWire.CaptureListResponse>(
        "GET",
        o.limit === undefined ? "/api/v1/captures" : `/api/v1/captures?limit=${o.limit}`,
        { ...o, timeoutMs: TIMEOUT_MS.list },
      ),
    getCapture: (captureId: string, o?: CallOptions) =>
      withCapture(captureId, (base) => json<ApiWire.CaptureMetadataResponse>("GET", base, o)),
    getEnvelope: (captureId: string, query: EnvelopeQuery = {}, o?: CallOptions) =>
      withCapture(captureId, (base) =>
        json<ApiWire.EnvelopeResponse>("GET", `${base}/envelope?${envelopeParams(query)}`, {
          ...o,
          timeoutMs: TIMEOUT_MS.query,
        }),
      ),
    getRawBin: (captureId: string, o?: CallOptions) =>
      withCapture(captureId, (base) =>
        send<Blob>({
          ...o,
          method: "GET",
          path: `${base}/raw?part=bin`,
          expect: "blob",
          timeoutMs: TIMEOUT_MS.download,
        }),
      ),
    /** As bytes: the file must stay as it is, and its large numbers do not survive parsing. */
    getRawSidecar: (captureId: string, o?: CallOptions) =>
      withCapture(captureId, (base) =>
        send<Blob>({
          ...o,
          method: "GET",
          path: `${base}/raw?part=json`,
          expect: "blob",
          timeoutMs: TIMEOUT_MS.download,
        }),
      ),

    analyze: (body: ApiWire.AnalyzeRequest, o?: CallOptions) =>
      json<ApiWire.AnalyzeResponse>("POST", "/api/v1/analyze", {
        ...o,
        body: { ...body, source: "ui" },
        timeoutMs: TIMEOUT_MS.query,
      }),

    getLock: (o?: CallOptions) => json<ApiWire.LeaseStatus>("GET", "/api/v1/lock", o),
    postLock: (body: ApiWire.LockRequest, o?: CallOptions & { readonly keepalive?: boolean }) =>
      json<ApiWire.LockResponse>("POST", "/api/v1/lock", { ...o, body }),
    forceReleaseLock: (body: ApiWire.ForceReleaseLockRequest = {}, o?: CallOptions) =>
      json<ApiWire.LockResponse>("POST", "/api/v1/lock/force-release", { ...o, body }),

    releaseHardware: (body: ApiWire.HardwareLifecycleRequest = {}, o?: CallOptions) =>
      json<ApiWire.HardwareLifecycleResponse>("POST", "/api/v1/hardware/release", {
        ...o,
        body,
        timeoutMs: TIMEOUT_MS.hardware,
      }),
    acquireHardware: (body: ApiWire.HardwareLifecycleRequest = {}, o?: CallOptions) =>
      json<ApiWire.HardwareLifecycleResponse>("POST", "/api/v1/hardware/acquire", {
        ...o,
        body,
        timeoutMs: TIMEOUT_MS.hardware,
      }),

    getUiConfig: (o?: CallOptions) => json<ApiWire.UiConfigResponse>("GET", "/api/v1/ui-config", o),
    createWsTicket: (o?: CallOptions) =>
      json<ApiWire.WsTicketResponse>("POST", "/api/v1/auth/ws-ticket", { ...o, body: {} }),
  };
}

function envelopeParams(query: EnvelopeQuery): string {
  const params = new URLSearchParams();
  if (query.tStartNs !== undefined) {
    params.set("t_start_ns", String(Math.floor(query.tStartNs)));
  }
  if (query.tEndNs !== undefined) {
    params.set("t_end_ns", String(Math.ceil(query.tEndNs)));
  }
  if (query.bins !== undefined) {
    params.set("bins", String(Math.max(1, Math.round(query.bins))));
  }
  if (query.channels !== undefined && query.channels.length > 0) {
    params.set("channels", query.channels.join(","));
  }
  if (query.transitions) {
    params.set("transitions", "true");
  }
  params.set("source", "ui");
  return params.toString();
}
