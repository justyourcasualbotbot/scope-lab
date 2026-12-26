import type { CommonWire } from "./generated/index";

export * from "./generated/index";
export type * from "./plot";

export type ThemeMode = "dark" | "light";

export type ViewMode = "full" | "agent";

export type ControlMode = "observe" | "manual";

export interface UiBuildMetadata {
  readonly appName: string;
  readonly uiVersion: string;
  readonly contractVersion: string;
}

export type Severity = CommonWire.ApiError["severity"];

/** `api`: the daemon answered with an error. The other kinds happened in the browser. */
export type ClientErrorKind = "api" | "network" | "timeout" | "aborted" | "invalid_response";

/** Codes made by the browser itself. All other codes come from the daemon. */
export type ClientErrorCode =
  | "NetworkError"
  | "ClientTimeout"
  | "RequestAborted"
  | "InvalidResponse"
  | "InvalidFrame"
  | "CommandBusy"
  | "PreferenceRejected";

/** Error value of every client and state call. Assignable to `WsError`. */
export interface ClientError {
  readonly kind: ClientErrorKind;
  /** A newer daemon may send codes that this build does not know. */
  readonly code: CommonWire.ApiErrorCode | ClientErrorCode | (string & {});
  readonly message?: string;
  readonly source?: string;
  readonly severity: Severity;
  readonly correlationId?: string;
  /** HTTP status, when the daemon answered over HTTP. */
  readonly status?: number;
}
