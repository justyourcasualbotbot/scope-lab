import {
  createHttpClient,
  type FetchLike,
  randomId,
  type SocketFactory,
  systemTimers,
  type Timers,
} from "../client/index";
import { createAgentLog } from "./agent_log";
import { createCaptureControl } from "./capture_control";
import { createCaptures } from "./captures";
import { createConnection, type Snapshot } from "./connection";
import { createDeviceCommands } from "./device_commands";
import {
  animationFrameScheduler,
  browserPageEnv,
  browserStorage,
  type FrameScheduler,
  type KeyValueStorage,
  type PageEnv,
} from "./env";
import { createFrameMailbox, type FrameSource } from "./frame_mailbox";
import { createLease } from "./lease";
import { createLiveControl } from "./live";
import { createPendingCommands } from "./pending_commands";
import { createPreviewWatch } from "./preview_watch";
import { createProjectionStore } from "./projection_store";
import { createSettingsProfiles } from "./settings_profiles";
import { createUiSettings } from "./ui_config";
import { createViewSettings } from "./view_settings";

/** Everything has a browser default; tests replace what they script. */
export interface AppStateDeps {
  /** Empty: same origin. */
  readonly baseUrl?: string;
  readonly wsUrl?: string;
  readonly fetch?: FetchLike;
  readonly createSocket?: SocketFactory;
  readonly timers?: Timers;
  readonly random?: () => number;
  /** Null: nothing is stored. */
  readonly storage?: KeyValueStorage | null;
  readonly page?: PageEnv;
  readonly scheduleFrame?: FrameScheduler;
  readonly log?: (message: string) => void;
}

export type AppState = ReturnType<typeof createAppState>;

function defaultWsUrl(baseUrl: string): string {
  const origin =
    baseUrl || (typeof location === "undefined" ? "http://localhost" : location.origin);
  return `${origin.replace(/^http/, "ws")}/ws/stream`;
}

/** The one object that shell and views use. Accessors are Solid-reactive. */
export function createAppState(deps: AppStateDeps = {}) {
  const baseUrl = deps.baseUrl ?? "";
  const timers = deps.timers ?? systemTimers;
  const page = deps.page ?? browserPageEnv();
  const storage = deps.storage === undefined ? browserStorage() : deps.storage;
  const log = deps.log ?? ((message: string) => console.warn(`[scope-ui] ${message}`));
  // One per tab; a reload is a new holder.
  const holderId = randomId("ui");

  const http = createHttpClient({
    baseUrl,
    timers,
    ...(deps.fetch === undefined ? {} : { fetch: deps.fetch }),
    onUnauthorized: () => {
      // Only reported for the token in use, so a newer one is never lost here.
      http.setToken(null);
      connection.markUnauthorized();
    },
  });
  const projections = createProjectionStore();
  const agentLog = createAgentLog();
  const uiSettings = createUiSettings(storage);
  const view = createViewSettings(storage, page);
  const pending = createPendingCommands({ timers, log });
  const mailbox = createFrameMailbox({
    schedule: deps.scheduleFrame ?? animationFrameScheduler,
    now: timers.now,
    log,
  });
  const online = (): boolean => connection.state().phase === "live";
  const lease = createLease({
    http,
    pending,
    timers,
    holderId,
    wsClientId: () => connection.wsClientId(),
    online,
  });
  const capture = createCaptureControl({
    http,
    pending,
    projections,
    holderId,
    lease,
    defaultTimeoutMs: () => view.settings().singleTimeoutMs,
    delay: (ms) => new Promise((resolve) => timers.setTimeout(resolve, ms)),
  });
  const watch = createPreviewWatch({
    timers,
    received: () => mailbox.stats().received,
    paused: () => {
      const hardware = projections.status()?.hardware_state;
      // Also a capture of somebody else holds the preview back.
      const busy = hardware !== undefined && hardware !== "idle" && hardware !== "previewing";
      return !online() || capture.active() !== null || busy;
    },
    config: () => projections.config()?.config,
    check: () => connection.retryNow(),
  });
  const live = createLiveControl({
    mailbox,
    capture,
    setPreview: (enabled) => {
      connection.setPreview(enabled);
      watch.setRunning(enabled);
    },
    lease: lease.view,
    online,
    // Without an oscilloscope the capture says what is wrong.
    awaitsTrigger: () => {
      const hardware = projections.status()?.hardware_state;
      const missing =
        hardware === "released" || hardware === "disconnected" || hardware === "error";
      return !missing && watch.quiet() === "trigger";
    },
  });
  const captures = createCaptures({
    http,
    pending,
    projections,
    timers,
    replayed: (load, apply, repeats) => connection.replayed(load, apply, repeats),
  });

  const profiles = createSettingsProfiles({ http, timers });

  function applyUiSettings(): void {
    mailbox.setMaxFps(uiSettings.effective().stream_max_fps);
    agentLog.setLimit(uiSettings.effective().activity_log_limit);
  }

  function applySnapshot(snapshot: Snapshot): void {
    if (snapshot.uiConfig !== null) {
      uiSettings.applyServerConfig({ ...snapshot.uiConfig });
      applyUiSettings();
    }
    projections.applyStatus(snapshot.status);
    lease.apply(snapshot.status.lease);
    // Keeps what is shown when the daemon refused one resource.
    if (snapshot.capabilities !== null) {
      projections.setCapabilities(snapshot.capabilities);
    }
    if (snapshot.config !== null) {
      projections.resetConfig(snapshot.config);
    }
  }

  const connection = createConnection({
    http,
    timers,
    wsUrl: deps.wsUrl ?? defaultWsUrl(baseUrl),
    createSocket: deps.createSocket,
    random: deps.random,
    hooks: {
      applySnapshot,
      applyResources({ capabilities, config }) {
        if (capabilities !== null) {
          projections.setCapabilities(capabilities);
        }
        if (config !== null) {
          projections.applyConfig(config);
        }
      },
      applyEvent(event) {
        if (event.type === "lease.changed") {
          lease.apply(event.payload.lease);
        }
        projections.applyEvent(event);
      },
      recordEvent(event) {
        agentLog.record(event);
        projections.recordNotice(event);
        // What the file got wrong before does not matter now. Its next version is loaded afresh.
        if (event.type === "config.rejected" && event.payload.target === "ui") {
          uiSettings.forgetServerProblems();
        }
        // Saving a capture can delete the oldest ones, and no event says that.
        if (event.type === "capture.persisted") {
          captures.refreshSoon();
        }
        if (event.type === "settings_profiles.changed") {
          void profiles.refresh();
        }
      },
      applyUiConfig(config) {
        uiSettings.applyServerConfig({ ...config });
        applyUiSettings();
      },
      onFrame: live.onFrame,
      onConnected() {
        projections.forgetRejections();
        void captures.refresh();
        void profiles.refresh();
      },
      onLive: lease.afterReconnect,
    },
  });
  const device = createDeviceCommands({
    http,
    pending,
    projections,
    holderId,
    resync: connection.resync,
    refreshProfiles: () => void profiles.refresh(),
    changingProfiles: profiles.changing,
    onWrite: () => {
      if (lease.view().owner === "mine") {
        void lease.refresh();
      }
    },
  });

  const unsubscribe = [
    page.onActivity(lease.noteActivity),
    page.onWake(connection.retryNow),
    page.onLeave(lease.releaseOnLeave),
    // What it shows is from before it was left.
    page.onReturn(() => {
      void lease.refresh();
      connection.retryNow();
    }),
  ];
  applyUiSettings();

  const frames: FrameSource = {
    subscribe: mailbox.subscribe,
    latest: mailbox.latest,
    stats: mailbox.stats,
  };

  return {
    /** Call once, after the shell is mounted. */
    start: connection.start,
    dispose(): void {
      for (const stop of unsubscribe) {
        stop();
      }
      connection.dispose();
      watch.setRunning(false);
      pending.abortAll();
      captures.dispose();
      profiles.dispose();
      lease.dispose();
      mailbox.dispose();
      view.dispose();
    },
    connection: {
      state: connection.state,
      submitToken: connection.submitToken,
      retryNow: connection.retryNow,
      /** Counters of ignored or broken stream messages. */
      stats: connection.stats,
    },
    device: {
      status: projections.status,
      capabilities: projections.capabilities,
      config: projections.config,
      notices: projections.notices,
      /** The settings profiles that `scoped` keeps. */
      profiles: profiles.list,
      refreshProfiles: profiles.refresh,
      dismissNotice: projections.dismissNotice,
      ...device,
    },
    control: {
      holderId,
      lease: lease.view,
      acquire: lease.acquire,
      release: lease.release,
      noteActivity: lease.noteActivity,
      setAsksBeforeLeaving: lease.setAsksBeforeLeaving,
    },
    live: {
      state: live.state,
      layout: live.layout,
      run: live.run,
      stop: live.stop,
      pause: live.pause,
      supersedeStop: live.supersedeStop,
      /** Why the running preview stands still, if it does. */
      quiet: watch.quiet,
      frames,
    },
    capture,
    captures: { all: projections.captures, visible: projections.visibleCaptures, ...captures },
    agentLog: { entries: agentLog.entries },
    pending: { list: pending.list, isPending: pending.isPending },
    ui: {
      /** Server settings with the stored preferences applied. */
      config: uiSettings.effective,
      degraded: uiSettings.degraded,
      problems: uiSettings.problems,
      setPreference: uiSettings.setPreference,
      view: view.settings,
      updateView: view.update,
      inspectorWidth: view.inspectorWidth,
      inspectorHeight: view.inspectorHeight,
    },
  };
}
