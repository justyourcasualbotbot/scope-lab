import { createSignal } from "solid-js";
import type { StreamEvent } from "../client/index";
import type { ApiWire, CommonWire } from "../types/index";

/** Daemon status without the lease, which `lease.view()` owns. */
export type DaemonStatus = Omit<ApiWire.StatusResponse, "lease" | "control_mode">;

export type CaptureEntry = ApiWire.CaptureListItem;

export interface Notice {
  readonly id: string;
  readonly kind:
    | "stream_error"
    | "restart_required"
    | "config_rejected"
    | "not_saved"
    | "profiles_unread";
  readonly detail: string;
  readonly error: CommonWire.ApiError | null;
  /** `not_saved`: when the capture was taken, if known. */
  readonly capturedAtNs?: number | null;
  /** `config_rejected`: see `RejectedSetting`. */
  readonly rejected?: RejectedSetting;
}

/** From a `field_path` such as `ui.stream_max_fps`. */
export interface RejectedSetting {
  /** `ui`, `user` for the user's overrides, or the name of a part of scoped. */
  readonly file: string;
  /** Null: the file as a whole. */
  readonly setting: string | null;
}

/** One banner for each file, however often it is rejected. */
const rejectionId = (file: string): string => `config:${file}`;

const RESTART_ID = "restart";
const UNREAD_ID = "profiles-unread";

export const MAX_CAPTURES = 2000;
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
  // What was last said, so that a dismissed banner stays away while it is the same.
  let restartFields = "";
  let unreadSince: number | null = null;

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

  /** A notice replaces the one with the same ID. */
  function addNotice(notice: Omit<Notice, "id" | "error"> & Partial<Notice>): void {
    noticeSequence += 1;
    const next: Notice = { id: `notice-${noticeSequence}`, error: null, ...notice };
    setNotices((current) =>
      [next, ...current.filter((other) => other.id !== next.id)].slice(0, MAX_NOTICES),
    );
  }

  function removeNotices(gone: (notice: Notice) => boolean): void {
    setNotices((current) => current.filter((notice) => !gone(notice)));
  }

  function noteRestartList(fields: readonly string[]): void {
    const detail = fields.join(", ");
    if (detail === restartFields) {
      return;
    }
    restartFields = detail;
    if (detail === "") {
      removeNotices((notice) => notice.id === RESTART_ID);
    } else {
      addNotice({ id: RESTART_ID, kind: "restart_required", detail });
    }
  }

  /** From a status in which the config system answered. */
  function noteUnreadProfiles(problem: ApiWire.SettingsProfilesUnread | undefined): void {
    if (problem === undefined) {
      removeNotices((notice) => notice.id === UNREAD_ID);
    } else if (problem.read_at_ns !== unreadSince) {
      unreadSince = problem.read_at_ns;
      addNotice({ id: UNREAD_ID, kind: "profiles_unread", detail: problem.message });
    }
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
    // The event is from before the write. The list can already know how that ended.
    const known = captures().find((item) => item.capture_id === entry.capture_id);
    if (known?.persisted || known?.save_failed) {
      const { persisted, temporary, save_failed = false } = known;
      Object.assign(entry, { persisted, temporary, save_failed });
    }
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
        updateCapture(event.payload.capture_id, {
          persisted: true,
          temporary: false,
          save_failed: false,
        });
        break;
      case "capture.failed":
        // With an ID the capture exists, in memory only. Without one nothing was captured.
        if (event.payload.capture_id !== undefined) {
          updateCapture(event.payload.capture_id, {
            persisted: false,
            temporary: true,
            save_failed: true,
          });
        }
        break;
      case "config.requires_restart":
        patchStatus({ restart_required: event.payload.fields });
        noteRestartList(event.payload.fields);
        break;
      case "settings_profiles.changed":
        // Any change means that the profiles are in order again.
        removeNotices((notice) => notice.id === UNREAD_ID);
        break;
      default:
        break;
    }
  }

  function addRejection(target: string, fieldPath: string, reason: string): void {
    const [first = fieldPath, ...rest] = fieldPath.split(".");
    const file = target === "ui" ? "ui" : first;
    addNotice({
      id: rejectionId(file),
      kind: "config_rejected",
      detail: `${fieldPath}: ${reason}`,
      rejected: { file, setting: rest.length > 0 ? rest.join(".") : null },
    });
  }

  /** Call once per received event; replays must not reach it. */
  function recordNotice(event: StreamEvent): void {
    if (event.type === "config.rejected") {
      const { target, field_path, reason } = event.payload;
      addRejection(target, field_path, reason);
    } else if (event.type === "config.changed") {
      // The daemon took the file. A change of its own settings names the part.
      const { target, diffs } = event.payload;
      const accepted =
        target === "ui" ? ["ui"] : (diffs ?? []).map((difference) => difference.system);
      const ids = new Set(accepted.map(rejectionId));
      removeNotices((notice) => ids.has(notice.id));
    } else if (event.type === "capture.persisted") {
      // Saves finish in order, so this capture is a later one than the one that failed.
      removeNotices((notice) => notice.kind === "not_saved");
    } else if (event.type === "capture.failed") {
      // Other failures belong to whoever asked for the capture.
      const { capture_id: id, error } = event.payload;
      if (error.code === "PersistenceFailed") {
        // A full disk fails every capture: one banner says it, not one for each.
        addNotice({
          id: "not-saved",
          kind: "not_saved",
          detail: id ?? "",
          error,
          capturedAtNs: metadata.get(id ?? "")?.captured_at_ns ?? null,
        });
      }
    } else if (event.type === "error") {
      const { error } = event.payload;
      addNotice({ kind: "stream_error", detail: error.message, error });
    }
  }

  return {
    status,
    capabilities,
    config,
    captures,
    notices,
    /**
     * Captures to list. A browser takes a capture that it never saves for one thing only: the
     * still picture of Stop.
     */
    visibleCaptures: (): readonly CaptureEntry[] =>
      captures().filter(
        (item) => !(item.temporary && item.source === "ui" && item.save_failed !== true),
      ),
    applyStatus(response: ApiWire.StatusResponse): void {
      const { lease: _lease, control_mode: _mode, ...rest } = response;
      setStatus(rest);
      // Without the list, the config system did not answer: what was said stays.
      if (rest.restart_required !== undefined) {
        noteRestartList(rest.restart_required);
        noteUnreadProfiles(rest.settings_profiles_unread);
      }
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
      removeNotices((notice) => notice.id === id);
    },
    /** For a new connection: whether the files were accepted meanwhile is unknown. */
    forgetRejections(): void {
      removeNotices((notice) => notice.kind === "config_rejected");
    },
  };
}

export type ProjectionStore = ReturnType<typeof createProjectionStore>;
