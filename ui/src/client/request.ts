import { err, ok, type Result } from "ws-error-typescript";
import type { ClientError } from "../types/index";
import {
  abortedError,
  invalidResponse,
  isRecord,
  isUnauthorized,
  networkError,
  parseApiError,
  timeoutError,
} from "./errors";
import type { Timers } from "./timers";

export type FetchLike = (url: string, init: RequestInit) => Promise<Response>;

export interface RequestSpec {
  readonly method: "GET" | "POST" | "PUT";
  readonly path: string;
  readonly timeoutMs: number;
  readonly expect: "json" | "blob";
  readonly body?: unknown;
  readonly signal?: AbortSignal | undefined;
  readonly correlationId?: string | undefined;
  /** Sent even while the page goes away. */
  readonly keepalive?: boolean | undefined;
}

export interface RequesterOptions {
  readonly baseUrl: string;
  readonly fetch: FetchLike;
  readonly timers: Timers;
  readonly getToken: () => string | null;
  readonly nextCorrelationId: () => string;
  readonly onUnauthorized?: (() => void) | undefined;
}

/** Sends one request. Resolves to a Result in every case and never rejects. */
export function createRequester(options: RequesterOptions) {
  async function exchange(
    spec: RequestSpec,
    signal: AbortSignal,
    token: string | null,
    correlationId: string,
  ): Promise<Result<unknown, ClientError>> {
    try {
      const headers: Record<string, string> = { "X-Correlation-Id": correlationId };
      if (token !== null) {
        headers["Authorization"] = `Bearer ${token}`;
      }
      const init: RequestInit = { method: spec.method, headers, signal, cache: "no-store" };
      if (spec.keepalive) {
        init.keepalive = true;
      }
      if (spec.body !== undefined) {
        headers["Content-Type"] = "application/json";
        init.body = JSON.stringify(spec.body);
      }
      const response = await options.fetch(`${options.baseUrl}${spec.path}`, init);
      if (!response.ok) {
        const error = parseApiError(parseJson(await response.text()), {
          status: response.status,
          correlationId,
        });
        // A late 401 for an old token must not undo a newer sign-in.
        if (isUnauthorized(error) && options.getToken() === token) {
          options.onUnauthorized?.();
        }
        return err(error);
      }
      if (spec.expect === "blob") {
        return ok(await response.blob());
      }
      const body = parseJson(await response.text());
      if (!isRecord(body)) {
        return err(
          invalidResponse("The answer is not a JSON object.", {
            status: response.status,
            correlationId,
          }),
        );
      }
      return ok(body);
    } catch {
      return err(networkError(correlationId));
    }
  }

  return async function send<T>(spec: RequestSpec): Promise<Result<T, ClientError>> {
    const correlationId = spec.correlationId ?? options.nextCorrelationId();
    if (spec.signal?.aborted) {
      return err(abortedError(correlationId));
    }
    const controller = new AbortController();
    let timer: unknown;
    let onAbort = (): void => {};
    // Settles the call on time even if fetch ignores the abort signal.
    const interrupted = new Promise<Result<never, ClientError>>((resolve) => {
      const stop = (error: ClientError): void => {
        resolve(err(error));
        controller.abort();
      };
      timer = options.timers.setTimeout(
        () => stop(timeoutError(spec.timeoutMs, correlationId)),
        spec.timeoutMs,
      );
      onAbort = () => stop(abortedError(correlationId));
      spec.signal?.addEventListener("abort", onAbort, { once: true });
    });
    try {
      const result = await Promise.race([
        exchange(spec, controller.signal, options.getToken(), correlationId),
        interrupted,
      ]);
      return result as Result<T, ClientError>;
    } finally {
      options.timers.clearTimeout(timer);
      spec.signal?.removeEventListener("abort", onAbort);
    }
  };
}

function parseJson(text: string): unknown {
  try {
    return JSON.parse(text);
  } catch {
    return undefined;
  }
}
