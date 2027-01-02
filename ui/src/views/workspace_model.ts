import {
  type Accessor,
  createContext,
  createEffect,
  createMemo,
  createSignal,
  on,
  onCleanup,
  useContext,
} from "solid-js";
import type { AppState } from "../state/index";
import type { ClientError } from "../types/index";
import { copyText } from "../ui-kit/index";
import { createConfigDraft } from "./config_draft";
import { createCursors } from "./cursors";
import { createDownloads } from "./download";
import { formatClock } from "./format";
import { lanesFor, type SignalFilter } from "./lanes";
import { createMeasure } from "./measure/model";
import { createNumber } from "./number_text";
import { createPicture, type PictureSource } from "./picture";
import { createPlotViewState, type ShowRequest } from "./plot_view_state";
import { type Problem, problemFromError } from "./problems";
import { createProfiles } from "./profiles";

/** Blueprint section 2. The shell decides; views only ask. */
export type DisplayClass = "1" | "2" | "3a" | "3b" | "4" | "5";

export type InspectorTab = "config" | "measure" | "captures" | "log" | "json";

export interface WorkspaceStatus {
  readonly tone: "live" | "idle" | "waiting" | "problem";
  readonly text: string;
  /** For narrow top bars. */
  readonly short: string;
}

export interface WorkspaceOptions {
  readonly app: AppState;
  readonly displayClass: Accessor<DisplayClass>;
  /** The capture in the address, or null for the live view. */
  readonly routeCaptureId: Accessor<string | null>;
  readonly openLive: () => void;
  readonly openCapture: (captureId: string) => void;
}

/**
 * A second press of Single or Cancel within this time belongs to the first one. "Waiting for trigger" and
 * "Cancel" appear after it, so that a quick capture does not make them flicker either.
 */
const DOUBLE_PRESS_MS = 500;
const TOAST_MS = 3000;
/** The most that any daemon setting allows. */
const MAX_SINGLE_WAIT_S = 300;

/** What the views of one workspace share: the picture, the view state, and the commands. */
export function createWorkspaceModel(options: WorkspaceOptions) {
  const { app, displayClass, routeCaptureId } = options;
  const [filter, setFilter] = createSignal<SignalFilter>("mso");
  const [tab, setTab] = createSignal<InspectorTab>("config");
  const [inspectorCollapsed, setInspectorCollapsed] = createSignal(false);
  const [drawerOpen, setDrawerOpen] = createSignal(false);
  const [plotFull, setPlotFull] = createSignal(false);
  const [releaseAsked, setReleaseAsked] = createSignal(false);
  const [paletteOpen, setPaletteOpen] = createSignal(false);
  const [failure, setFailure] = createSignal<Problem | null>(null);
  const [toast, setToast] = createSignal<string | null>(null);
  const [waiting, setWaiting] = createSignal(false);
  /** Time between two grid lines of the plot, which alone knows it. */
  const [gridStepNs, setGridStepNs] = createSignal<number | null>(null);
  let toastTimer: ReturnType<typeof setTimeout> | undefined;
  let doublePress: ReturnType<typeof setTimeout> | undefined;
  onCleanup(() => {
    clearTimeout(toastTimer);
    clearTimeout(doublePress);
  });

  const source = createMemo((): PictureSource => {
    const routeId = routeCaptureId();
    if (routeId !== null) {
      return { kind: "capture", captureId: routeId };
    }
    const live = app.live.state();
    if (live.mode === "running") return { kind: "live" };
    if (live.mode === "stopping") return { kind: "stopping" };
    if (live.captureId !== null) return { kind: "capture", captureId: live.captureId };
    if (live.reason !== null && live.pictured) return { kind: "frozen", reason: live.reason };
    return { kind: "none", reason: live.reason };
  });
  const picture = createPicture(app, source);
  const lanes = createMemo(() => {
    const setup = picture.setup();
    return setup === null
      ? { analog: [], digital: [] }
      : lanesFor(setup, filter(), app.ui.view().hiddenDigitalMask);
  });
  const view = createPlotViewState(app, picture, source);
  const cursors = createCursors({
    lanes: () => lanes().analog,
    frame: picture.shape,
    view: view.view,
  });
  const measure = createMeasure({ app, picture, cursors });
  const downloads = createDownloads(app);
  /** A capture was opened while the live view ran, so going back runs it again. */
  let resumeLive = false;
  // A capture on screen needs no preview.
  createEffect(
    on(routeCaptureId, (id) => {
      if (id !== null) {
        resumeLive ||= app.live.state().mode === "running";
        app.live.pause();
      } else if (resumeLive) {
        resumeLive = false;
        app.live.run();
      }
    }),
  );

  // A memo: a press on Cancel changes the capture, and must not start the wait anew.
  const capturing = createMemo(() => app.capture.active()?.background === false);
  createEffect(
    on(capturing, (active) => {
      setWaiting(false);
      if (active) {
        const timer = setTimeout(() => setWaiting(true), DOUBLE_PRESS_MS);
        onCleanup(() => clearTimeout(timer));
      }
    }),
  );

  const online = (): boolean => app.connection.state().phase === "live";
  const running = (): boolean => source().kind === "live";
  /** The oscilloscope cannot measure until someone presses Acquire USB. */
  const usbMissing = (): boolean => {
    const state = app.device.status()?.hardware_state;
    return state === "released" || state === "disconnected" || state === "error";
  };
  // The lease changes once per second with its countdown; the owner rarely.
  const controlOwner = createMemo(() => app.control.lease().owner);
  const lockedByOther = (): boolean => controlOwner() === "other";
  const config = createConfigDraft({
    app,
    owner: controlOwner,
    onStale: clearToast,
    onArrived: () => notify("The settings did arrive and are active."),
    onDropped: (names) =>
      setFailure({
        id: "config-dropped",
        tone: "warning",
        title: "Change dropped.",
        text: `Your change to ${names.map((name) => `“${name}”`).join(", ")} no longer fits the active settings.`,
        dismiss: () => setFailure(null),
      }),
    onApplied(warnings) {
      notify("Settings applied");
      if (warnings.length > 0) {
        setFailure({
          id: "config-warnings",
          tone: "warning",
          title: "Applied with warnings.",
          text: warnings.join(" "),
          dismiss: () => setFailure(null),
        });
      }
    },
  });

  const profiles = createProfiles({
    app,
    draft: config,
    owner: controlOwner,
    notify,
    setFailure,
  });

  /** How long Single waits for its trigger, in seconds; null: as the daemon does. */
  const singleWait = createNumber({
    rule: { min: 0.1, max: MAX_SINGLE_WAIT_S, optional: true },
    value: () => {
      const ms = app.ui.view().singleTimeoutMs;
      return ms === null ? null : ms / 1000;
    },
    set: (seconds) =>
      app.ui.updateView({
        singleTimeoutMs: seconds === null ? null : Math.round(seconds * 1000),
      }),
  });

  function status(): WorkspaceStatus {
    const { phase } = app.connection.state();
    if (phase === "connecting") return { tone: "waiting", text: "Connecting", short: "Connecting" };
    if (phase === "unauthorized") {
      return { tone: "problem", text: "Token needed", short: "Token" };
    }
    if (phase === "stale") return { tone: "problem", text: "Reconnecting", short: "Offline" };
    const awaitsTrigger: WorkspaceStatus = {
      tone: "waiting",
      text: "Waiting for trigger",
      short: "Waiting",
    };
    if (waiting()) return awaitsTrigger;
    if (running()) {
      if (usbMissing()) return { tone: "problem", text: "No signal", short: "No signal" };
      const quiet = app.live.quiet();
      if (quiet === "trigger") return awaitsTrigger;
      return quiet === "no_data"
        ? { tone: "waiting", text: "No new data", short: "No data" }
        : { tone: "live", text: "Live", short: "Live" };
    }
    const capture = picture.details();
    if (routeCaptureId() !== null && capture !== null) {
      const clock = formatClock(capture.metadata.captured_at_ns);
      return { tone: "idle", text: `Capture ${clock}`, short: clock.slice(0, 5) };
    }
    if (routeCaptureId() !== null) {
      return picture.error() === null
        ? { tone: "waiting", text: "Loading", short: "Loading" }
        : { tone: "problem", text: "No capture", short: "No capture" };
    }
    return { tone: "idle", text: "Stopped", short: "Stopped" };
  }

  function clearToast(): void {
    clearTimeout(toastTimer);
    setToast(null);
  }

  function notify(message: string): void {
    clearTimeout(toastTimer);
    setToast(message);
    toastTimer = setTimeout(() => setToast(null), TOAST_MS);
  }

  function fail(error: ClientError): void {
    if (error.kind !== "aborted" && error.code !== "CaptureAborted") {
      setFailure({
        ...problemFromError(`command-${error.code}`, error),
        dismiss: () => setFailure(null),
      });
    }
  }

  /** Runs a command; its problem stays visible until the next command or until it is dismissed. */
  async function attempt(
    command: () => Promise<
      { readonly ok: true } | { readonly ok: false; readonly error: ClientError }
    >,
    success?: string,
  ): Promise<void> {
    setFailure(null);
    const result = await command();
    if (!result.ok) {
      fail(result.error);
    } else if (success !== undefined) {
      notify(success);
    }
  }

  function toggleRun(): void {
    setFailure(null);
    if (running()) {
      void app.live.stop();
    } else {
      resumeLive = false;
      app.live.run();
      options.openLive();
    }
  }

  async function single(): Promise<void> {
    if (doublePress !== undefined) {
      return;
    }
    // Also after Cancel: the button is Single again at once.
    doublePress = setTimeout(() => {
      doublePress = undefined;
    }, DOUBLE_PRESS_MS);
    if (app.capture.active()?.background === false) {
      if (waiting()) {
        await attempt(() => app.capture.cancel());
      }
      return;
    }
    setFailure(null);
    app.live.supersedeStop();
    const result = await app.capture.take();
    if (result.ok) {
      // Back leads to where Single was pressed: a live view runs again, a stopped one does not.
      resumeLive = app.live.state().mode === "running";
      app.live.pause();
      options.openCapture(result.value.capture_id);
    } else {
      fail(result.error);
    }
  }

  return {
    app,
    displayClass,
    source,
    picture,
    lanes,
    view,
    cursors,
    measure,
    downloads,
    status,
    online,
    running,
    waiting,
    usbMissing,
    controlOwner,
    lockedByOther,
    config,
    profiles,
    singleWait,

    gridStepNs,
    setGridStepNs,
    filter,
    setFilter,
    tab,
    setTab,
    /** In Classes 3a and 5 the inspector lies over the plot. */
    inspectorIsDrawer: (): boolean => displayClass() === "3a" || displayClass() === "5",
    /** In Classes 3b and 4 it is below the plot. */
    inspectorIsBelow: (): boolean => displayClass() === "3b" || displayClass() === "4",
    inspectorCollapsed,
    setInspectorCollapsed,
    drawerOpen,
    setDrawerOpen,
    /** Phones: the plot and the view bar fill the screen. */
    plotFull: (): boolean => plotFull() && displayClass() === "4",
    setPlotFull,

    failure,
    toast,
    toggleRun,
    single,
    async setManual(manual: boolean): Promise<void> {
      if (manual || !config.refuseLeave()) {
        await attempt(manual ? app.control.acquire : app.control.release);
      }
    },
    paletteOpen,
    /** Never on top of another dialog. */
    openPalette(): void {
      if (document.querySelector("dialog[open]") !== null) return;
      // An open menu goes first, so that the focus returns to its button and not to a lost item.
      const menu = document.activeElement?.closest('[role="menu"]');
      if (menu) document.querySelector<HTMLElement>(`[aria-controls="${menu.id}"]`)?.focus();
      setPaletteOpen(true);
    },
    closePalette: () => setPaletteOpen(false),
    /** Shows a tab, wherever the inspector is at the moment. */
    showTab(next: InspectorTab): void {
      setTab(next);
      setPlotFull(false);
      setInspectorCollapsed(false);
      if (displayClass() === "3a" || displayClass() === "5") setDrawerOpen(true);
    },
    routeCaptureId,
    releaseAsked,
    askRelease: () => setReleaseAsked(true),
    closeRelease: () => setReleaseAsked(false),
    async releaseUsb(): Promise<void> {
      setReleaseAsked(false);
      await attempt(() => app.device.releaseUsb(), "USB released");
    },
    acquireUsb: (): Promise<void> => attempt(() => app.device.acquireUsb(), "USB acquired"),
    openLive: options.openLive,
    openCapture(captureId: string): void {
      setDrawerOpen(false);
      options.openCapture(captureId);
    },
    /** Opens the capture and zooms to the window that an agent looked at. */
    showWindow(request: ShowRequest): void {
      view.show(request);
      setDrawerOpen(false);
      options.openCapture(request.captureId);
    },
    async copy(text: string): Promise<void> {
      if (await copyText(text)) {
        notify("Copied");
      } else {
        setFailure({
          id: "copy",
          tone: "warning",
          title: "Not copied.",
          text: "This browser does not allow it. Select the text and copy it by hand.",
          dismiss: () => setFailure(null),
        });
      }
    },
    theme: () => app.ui.config().theme,
    toggleTheme(): void {
      // A refused preference shows up in `app.ui.problems()`.
      app.ui.setPreference("theme", app.ui.config().theme === "dark" ? "light" : "dark");
    },
  };
}

export type WorkspaceModel = ReturnType<typeof createWorkspaceModel>;

const WorkspaceContext = createContext<WorkspaceModel>();
export const WorkspaceProvider = WorkspaceContext.Provider;

export function useWorkspace(): WorkspaceModel {
  const model = useContext(WorkspaceContext);
  if (model === undefined) {
    throw new Error("Views must be inside a WorkspaceProvider.");
  }
  return model;
}
