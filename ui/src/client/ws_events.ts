import type { WsEventsWire } from "../types/index";
import { isRecord } from "./errors";

type Guard = (payload: Record<string, unknown>) => boolean;

const text =
  (key: string): Guard =>
  (payload) =>
    typeof payload[key] === "string";
const object =
  (key: string): Guard =>
  (payload) =>
    isRecord(payload[key]);
const list =
  (key: string): Guard =>
  (payload) =>
    Array.isArray(payload[key]);

/** The fields that the state layer dereferences; anything else may be absent. */
const REQUIRED = {
  hello: [text("ws_client_id")],
  "hardware.status_changed": [text("hardware_state")],
  "hardware.config_applied": [object("config")],
  "hardware.released": [],
  "hardware.acquired": [],
  "lease.changed": [object("lease")],
  "capture.ready": [text("capture_id"), object("metadata")],
  "capture.persisted": [text("capture_id")],
  "capture.failed": [object("error")],
  "agent.inspection_recorded": [text("capture_id"), list("channels")],
  "analysis.completed": [text("capture_id"), text("plugin")],
  "config.changed": [text("target")],
  "config.requires_restart": [list("fields")],
  "config.rejected": [text("target")],
  "settings_profiles.changed": [text("active")],
  pong: [],
  error: [object("error")],
} satisfies Record<WsEventsWire.WsEventType, readonly Guard[]>;

export type ParsedMessage =
  | { readonly kind: "event"; readonly event: WsEventsWire.WsServerEvent }
  | { readonly kind: "unknown" }
  | { readonly kind: "invalid" };

export function parseServerMessage(data: string): ParsedMessage {
  let message: unknown;
  try {
    message = JSON.parse(data);
  } catch {
    return { kind: "invalid" };
  }
  if (!isRecord(message) || typeof message["type"] !== "string") {
    return { kind: "invalid" };
  }
  const type = message["type"];
  if (!Object.hasOwn(REQUIRED, type)) {
    return { kind: "unknown" };
  }
  const payload = message["payload"];
  const guards: readonly Guard[] = REQUIRED[type as WsEventsWire.WsEventType];
  if (!isRecord(payload) || !guards.every((guard) => guard(payload))) {
    return { kind: "invalid" };
  }
  return { kind: "event", event: message as unknown as WsEventsWire.WsServerEvent };
}
