import type { ClientError, CommonWire, Severity } from "../types/index";

type Extra = Partial<
  Pick<ClientError, "source" | "correlationId" | "status" | "severity" | "fieldPath">
>;

export function clientError(
  kind: ClientError["kind"],
  code: ClientError["code"],
  message: string,
  extra: Extra = {},
): ClientError {
  return { kind, code, message, severity: "recoverable", ...extra };
}

export function networkError(correlationId?: string): ClientError {
  return clientError("network", "NetworkError", "The daemon could not be reached.", {
    severity: "degraded",
    ...(correlationId === undefined ? {} : { correlationId }),
  });
}

export function timeoutError(timeoutMs: number, correlationId?: string): ClientError {
  return clientError("timeout", "ClientTimeout", `No answer within ${timeoutMs} ms.`, {
    ...(correlationId === undefined ? {} : { correlationId }),
  });
}

export function abortedError(correlationId?: string): ClientError {
  return clientError("aborted", "RequestAborted", "The request was cancelled.", {
    ...(correlationId === undefined ? {} : { correlationId }),
  });
}

export function invalidResponse(message: string, extra: Extra = {}): ClientError {
  return clientError("invalid_response", "InvalidResponse", message, extra);
}

export function isRecord(value: unknown): value is Record<string, unknown> {
  return typeof value === "object" && value !== null && !Array.isArray(value);
}

function isSeverity(value: unknown): value is Severity {
  return value === "recoverable" || value === "degraded" || value === "fatal";
}

/**
 * Turns an `ApiError` body into a ClientError. Never fails: a body that is not an
 * `ApiError` still produces a usable error (401 is kept recognisable).
 */
export function parseApiError(
  body: unknown,
  context: { readonly status?: number; readonly correlationId?: string } = {},
): ClientError {
  const { status, correlationId } = context;
  const record = isRecord(body) ? body : {};
  const code = record["code"];
  if (typeof code !== "string" || code === "") {
    return clientError(
      "api",
      status === 401 ? "Unauthorized" : "InvalidResponse",
      status === undefined ? "Unreadable error report." : `HTTP ${status} without error details.`,
      {
        ...(status === undefined ? {} : { status }),
        ...(correlationId === undefined ? {} : { correlationId }),
      },
    );
  }
  const message = record["message"];
  const source = record["source"];
  const corr = record["correlation_id"];
  const severity = record["severity"];
  const fieldPath = record["field_path"];
  const resolvedCorr = typeof corr === "string" && corr !== "" ? corr : correlationId;
  return clientError(
    "api",
    code as CommonWire.ApiErrorCode,
    typeof message === "string" ? message : "",
    {
      severity: isSeverity(severity) ? severity : "recoverable",
      ...(typeof source === "string" ? { source } : {}),
      ...(typeof fieldPath === "string" ? { fieldPath } : {}),
      ...(resolvedCorr === undefined ? {} : { correlationId: resolvedCorr }),
      ...(status === undefined ? {} : { status }),
    },
  );
}

export function isUnauthorized(error: ClientError): boolean {
  return error.status === 401 || error.code === "Unauthorized";
}

/** The daemon did not answer at all. */
export function isUnreachable(error: ClientError): boolean {
  return error.kind === "network" || error.kind === "timeout";
}
