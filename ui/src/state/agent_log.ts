import { createSignal } from "solid-js";
import type { StreamEvent } from "../client/index";

export interface AgentLogEntry {
  readonly id: string;
  readonly kind: "inspection" | "capture" | "analysis";
  readonly timestampNs: number;
  readonly captureId: string;
  /** Window relative to the trigger; null when the daemon did not say. */
  readonly window: { readonly tStartNs: number; readonly tEndNs: number } | null;
  readonly channels: readonly string[];
  /** Tool or plugin name. */
  readonly tool: string | null;
  readonly summary: string | null;
}

export const MAX_LOG_ENTRIES = 1000;

type Draft = Omit<AgentLogEntry, "id" | "timestampNs">;

const windowOf = (start: number | undefined, end: number | undefined): Draft["window"] =>
  start === undefined || end === undefined ? null : { tStartNs: start, tEndNs: end };

/** What the event says an agent did, or null for events of this UI and others. */
function draftOf(event: StreamEvent): Draft | null {
  switch (event.type) {
    case "agent.inspection_recorded": {
      const { payload } = event;
      return {
        kind: "inspection",
        captureId: payload.capture_id,
        window: windowOf(payload.t_start_ns, payload.t_end_ns),
        channels: payload.channels,
        tool: payload.source_tool ?? null,
        summary: payload.summary ?? null,
      };
    }
    case "capture.ready": {
      const { payload } = event;
      if (payload.source === "ui") {
        return null;
      }
      const sample = payload.metadata;
      return {
        kind: "capture",
        captureId: payload.capture_id,
        window: windowOf(sample.t_start_ns, sample.t_end_ns),
        channels: [
          ...(sample.analog_scales ?? []).map((scale) => scale.channel),
          ...(sample.enabled_digital_ports ?? []),
        ],
        tool: null,
        summary: null,
      };
    }
    case "analysis.completed": {
      const { payload } = event;
      if (payload.source === "ui") {
        return null;
      }
      return {
        kind: "analysis",
        captureId: payload.capture_id,
        window: windowOf(payload.t_start_ns, payload.t_end_ns),
        channels: payload.channels ?? [],
        tool: payload.plugin,
        summary: null,
      };
    }
    default:
      return null;
  }
}

/** Bounded list of agent activity, newest first. */
export function createAgentLog() {
  const [entries, setEntries] = createSignal<readonly AgentLogEntry[]>([]);
  let limit = MAX_LOG_ENTRIES;
  let sequence = 0;

  return {
    entries,
    /** Call once per received event; replays must not reach it. */
    record(event: StreamEvent): void {
      const draft = draftOf(event);
      if (draft === null) {
        return;
      }
      sequence += 1;
      const entry = { ...draft, id: `agent-${sequence}`, timestampNs: event.timestamp_ns };
      setEntries((current) => [entry, ...current].slice(0, limit));
    },
    setLimit(value: number): void {
      limit = Math.max(1, Math.min(MAX_LOG_ENTRIES, value));
      setEntries((current) => (current.length > limit ? current.slice(0, limit) : current));
    },
  };
}
