import { describeError } from "../state/index";
import type { ClientError, CommonWire } from "../types/index";
import type { BannerTone } from "../ui-kit/index";

/** Text and buttons of one banner. */
export interface Problem {
  /** Stable while the problem stays the same, so that its banner is not rebuilt. */
  readonly id: string;
  readonly tone: BannerTone;
  readonly title: string;
  readonly text: string;
  readonly details?: string | null;
  readonly action?: {
    readonly label: string;
    readonly run: () => void;
    readonly busy: boolean;
    /** Why it cannot be used now. */
    readonly blocked?: string | undefined;
  };
  readonly dismiss?: () => void;
}

type AnyError = ClientError | CommonWire.ApiError;

/** What a bug report needs. */
export function errorDetails(error: AnyError): string {
  const { code, correlationId, detail } = describeError(error);
  return [
    `Code: ${code}`,
    correlationId === null ? null : `Correlation ID: ${correlationId}`,
    error.source === undefined ? null : `Source: ${error.source}`,
    detail === null ? null : `Message: ${detail}`,
  ]
    .filter((line) => line !== null)
    .join("\n");
}

/** Any error as a banner, including codes that this build does not know. */
export function problemFromError(id: string, error: AnyError): Problem {
  const { title, explanation, action, severity } = describeError(error);
  return {
    id,
    tone: severity === "recoverable" ? "warning" : "problem",
    title: `${title}.`,
    text: `${explanation} ${action}`,
    details: errorDetails(error),
  };
}

/** In the past tense: the picture stays, the cause may be gone. */
const FROZEN_BECAUSE: Readonly<Record<string, string>> = {
  ManualLockActive: "someone else was in control",
  NetworkError: "the connection was lost",
  ClientTimeout: "the daemon did not answer",
  CaptureTimeout: "the trigger did not happen in time",
  CaptureAborted: "it was cancelled",
  HardwareReleased: "USB was released",
  Superseded: "Single was pressed",
};

const because = (reason: ClientError): string => {
  const cause = FROZEN_BECAUSE[reason.code];
  return cause === undefined ? `. Reason: ${describeError(reason).title}` : `, because ${cause}`;
};

/** Why Stop shows a frozen picture that cannot be zoomed or measured. */
export function describeFrozen(reason: ClientError): string {
  return `This is the last live picture, not a capture${because(reason)}.`;
}

/** Why Stop came before the first picture. */
export function describeNoPicture(reason: ClientError): string {
  return `No picture came${because(reason)}.`;
}
