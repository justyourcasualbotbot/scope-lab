import { createSignal } from "solid-js";
import type { StreamEvent } from "../client/index";
import type { ApiWire, CommonWire } from "../types/index";

/** Daemon status without the lease, which `lease.view()` owns. */
export type DaemonStatus = Omit<ApiWire.StatusResponse, "lease" | "control_mode">;

export type CaptureEntry = ApiWire.CaptureListItem;

export interface Notice {
  readonly id: string;
  readonly kind: "stream_error" | "restart_required" | "config_rejected";
  readonly detail: string;
  readonly error: CommonWire.ApiError | null;
}

const MAX_CAPTURES = 2000;
const MAX_METADATA = 200;
const MAX_NOTICES = 20;

/**
 * One copy of each daemon resource. Every `applyEvent` is safe to repeat, because
 * events that arrive during a snapshot are applied again on top of it.
 */
export function createProjectionStore() {
  const [status, setStatus] = createSignal<DaemonStatus | null>(null);
  const [capabilities, setCapabilities] = createSignal<ApiWire.CapabilitiesResponse | null>(null);
  const [config, setConfig] = createSignal<ApiWire.HardwareConfigResponse | null>(null);
  const [captures, setCaptures] = createSignal<readonly CaptureEntry[]>([]);
  const [notices, setNotices] = createSignal<readonly Notice[]>([]);
  const metadata = new Map<string, CommonWire.SampleMetadata>();
  let noticeSequence = 0;

  function patchStatus(change: Partial<DaemonStatus>): void {
    setStatus((current) => (current === null ? null : { ...current, ...change }));
  }

  /** Revisions only move forward between two snapshots. */
  function applyConfig(next: ApiWire.HardwareConfigResponse): void {
    const current = config();
    if (current === null || next.config_revision >= current.config_revision) {
      setConfig({ config_revision: next.config_revision, config: next.config });
      patchStatus({ config_revision: next.config_revision });
    }
  }

  function rememberMetadata(value: CommonWire.SampleMetadata): void {
    metadata.delete(value.capture_id);
    metadata.set(value.capture_id, value);
    const oldest = metadata.keys().next().value;
    if (metadata.size > MAX_METADATA && oldest !== undefined) {
      metadata.delete(oldest);
    }
  }

  const normalize = (item: CaptureEntry): CaptureEntry => ({
    ...item,
    // An older daemon sends no `temporary`.
    temporary: item.temporary ?? false,
  });

  function replaceCaptures(items: readonly CaptureEntry[]): void {
    setCaptures(
      items
        .map(normalize)
        .sort((a, b) => b.captured_at_ns - a.captured_at_ns)
        .slice(0, MAX_CAPTURES),
    );
  }

  function updateCapture(captureId: string, change: Partial<CaptureEntry>): void {
    setCaptures((current) =>
      current.map((item) => (item.capture_id === captureId ? { ...item, ...change } : item)),
    );
  }

  function addNotice(kind: Notice["kind"], detail: string, error: Notice["error"] = null): void {
    noticeSequence += 1;
    const notice = { id: `notice-${noticeSequence}`, kind, detail, error };
    setNotices((current) => [notice, ...current].slice(0, MAX_NOTICES));
  }

  function applyCaptureReady(payload: {
    readonly capture_id: string;
    readonly config_revision: number;
    readonly metadata: CommonWire.SampleMetadata;
    readonly persisted: boolean;
    readonly temporary?: boolean;
    readonly source?: CommonWire.RequestSource;
  }): void {
    const { metadata: sample } = payload;
    rememberMetadata(sample);
    const entry: CaptureEntry = {
      capture_id: payload.capture_id,
      captured_at_ns: sample.captured_at_ns,
      config_revision: payload.config_revision,
      sample_rate_hz: sample.sample_rate_hz,
      num_samples: sample.num_samples,
      analog_channels: (sample.analog_scales ?? []).map((scale) => scale.channel),
      digital_ports: sample.enabled_digital_ports ?? [],
      persisted: payload.persisted,
      in_ram: true,
      temporary: payload.temporary ?? false,
      ...(payload.source === undefined ? {} : { source: payload.source }),
    };
    replaceCaptures([entry, ...captures().filter((item) => item.capture_id !== entry.capture_id)]);
  }

  function applyEvent(event: StreamEvent): void {
    switch (event.type) {
      case "hardware.status_changed": {
        const { payload } = event;
        patchStatus({
          hardware_state: payload.hardware_state,
          driver: payload.driver,
          profile_id: payload.profile_id,
          variant: payload.variant,
          profile_matched: payload.profile_matched,
          config_revision: payload.config_revision,
        });
        break;
      }
      case "hardware.config_applied":
        applyConfig(event.payload);
        break;
      case "hardware.released":
        patchStatus({ hardware_state: "released" });
        break;
      case "hardware.acquired":
        patchStatus({
          variant: event.payload.variant,
          profile_id: event.payload.profile_id,
          profile_matched: event.payload.profile_matched,
        });
        break;
      case "capture.ready":
        applyCaptureReady(event.payload);
        break;
      case "capture.persisted":
        updateCapture(event.payload.capture_id, { persisted: true, temporary: false });
        break;
      default:
        break;
    }
  }

  /** Call once per received event; replays must not reach it. */
  function recordNotice(event: StreamEvent): void {
    if (event.type === "config.requires_restart") {
      addNotice("restart_required", event.payload.fields.join(", "));
    } else if (event.type === "config.rejected") {
      addNotice("config_rejected", `${event.payload.field_path}: ${event.payload.reason}`);
    } else if (event.type === "error") {
      addNotice("stream_error", event.payload.error.message, event.payload.error);
    }
  }

  return {
    status,
    capabilities,
    config,
    captures,
    notices,
    /** Captures to list: temporary ones are hidden unless an agent made them. */
    visibleCaptures: (): readonly CaptureEntry[] =>
      captures().filter((item) => !item.temporary || item.source === "agent"),
    applyStatus(response: ApiWire.StatusResponse): void {
      const { lease: _lease, control_mode: _mode, ...rest } = response;
      setStatus(rest);
    },
    patchStatus,
    setCapabilities,
    /** Snapshot value: replaces even a higher revision, since scoped may have restarted. */
    resetConfig: (value: ApiWire.HardwareConfigResponse | null) => setConfig(value),
    applyConfig,
    replaceCaptures,
    removeCapture(captureId: string): void {
      metadata.delete(captureId);
      setCaptures((current) => current.filter((item) => item.capture_id !== captureId));
    },
    rememberMetadata,
    metadataFor: (captureId: string) => metadata.get(captureId),
    applyEvent,
    recordNotice,
    dismissNotice(id: string): void {
      setNotices((current) => current.filter((notice) => notice.id !== id));
    },
  };
}

export type ProjectionStore = ReturnType<typeof createProjectionStore>;
