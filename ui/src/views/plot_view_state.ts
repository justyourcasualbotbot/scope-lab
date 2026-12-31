import { type Accessor, createEffect, createMemo, createSignal, on } from "solid-js";
import type { AppState, LookedAt } from "../state/index";
import type { TimeWindow } from "../types/index";
import {
  limitWindow,
  type PlotDisplayMode,
  type ViewLimits,
  zoomWindow,
} from "../ui-kit/plot/index";
import { createDetail } from "./detail";
import type { Picture, PictureSource } from "./picture";

/** The smallest window, in samples. */
const MIN_SPAN_SAMPLES = 10;
/** A window of an agent fills this much of the view, so that its surroundings are seen. */
const MARK_SHARE = 0.6;
/** One press of − or +. */
export const ZOOM_STEP = 2;

/** A window that an agent looked at, marked in the plot. */
export interface AgentMark extends TimeWindow {
  /** For example `timing_edges`. */
  readonly tool: string | null;
  /** What the agent got of it; absent for a measurement. */
  readonly steps?: LookedAt["steps"];
}

export interface ShowRequest {
  readonly captureId: string;
  readonly window: LookedAt;
  readonly tool: string | null;
}

/** Zoom, pan, the Agent view, and the mark of an agent's window. Only captures have them. */
export function createPlotViewState(
  app: AppState,
  picture: Picture,
  source: Accessor<PictureSource>,
) {
  const [view, setRawView] = createSignal<TimeWindow | null>(null);
  const [columns, setColumns] = createSignal(0);
  const [chosenMode, setMode] = createSignal<PlotDisplayMode | null>(null);
  const [mark, setMark] = createSignal<AgentMark | null>(null);
  const [asked, setAsked] = createSignal<ShowRequest | null>(null);

  /** The capture whose picture is on screen. */
  const capture = createMemo(() => (source().kind === "capture" ? picture.details() : null));
  const limits = createMemo((): ViewLimits | null => {
    const metadata = capture()?.metadata;
    return metadata === undefined
      ? null
      : {
          bounds: { tStartNs: metadata.t_start_ns, tEndNs: metadata.t_end_ns },
          minSpanNs: MIN_SPAN_SAMPLES * metadata.sample_interval_ns,
        };
  });
  const mode = (): PlotDisplayMode => chosenMode() ?? app.ui.config().default_view_mode;
  const displayMode = createMemo((): PlotDisplayMode => (capture() === null ? "full" : mode()));

  /** Keeps the window inside the capture; the whole capture is `null`. */
  function setView(next: TimeWindow | null): void {
    const current = limits();
    const bounds = current?.bounds;
    if (next === null || current === null || !bounds) {
      setRawView(null);
      return;
    }
    const limited = limitWindow(next, current);
    const whole = limited.tStartNs <= bounds.tStartNs && limited.tEndNs >= bounds.tEndNs;
    setRawView(whole ? null : limited);
  }

  // Another capture, and the live view, start unzoomed.
  const shownSource = createMemo(() => {
    const current = source();
    return current.kind === "capture" ? current.captureId : current.kind;
  });
  createEffect(
    on(
      shownSource,
      (shown) => {
        setRawView(null);
        setMark(null);
        setAsked((request) => (request?.captureId === shown ? request : null));
      },
      { defer: true },
    ),
  );

  // Show was pressed: act once the capture is there.
  createEffect(() => {
    const request = asked();
    const current = limits();
    if (request === null || !current?.bounds || capture()?.capture_id !== request.captureId) {
      return;
    }
    const { bounds, minSpanNs } = current;
    const tStartNs = Math.max(request.window.tStartNs, bounds.tStartNs);
    const tEndNs = Math.min(request.window.tEndNs, bounds.tEndNs);
    // A window outside the capture marks nothing.
    const inside = tEndNs >= tStartNs;
    const { steps } = request.window;
    setMark(inside ? { tStartNs, tEndNs, tool: request.tool, steps } : null);
    const span = Math.max((tEndNs - tStartNs) / MARK_SHARE, minSpanNs);
    const middle = (tStartNs + tEndNs) / 2;
    setView(inside ? { tStartNs: middle - span / 2, tEndNs: middle + span / 2 } : null);
    setAsked(null);
  });

  const detail = createDetail(app, () => ({
    capture: capture(),
    view: view(),
    agent: displayMode() === "agent",
    inspection: displayMode() === "agent" && mark()?.steps ? mark() : null,
    columns: columns(),
    whole: picture.shape(),
    online: app.connection.state().phase === "live",
  }));

  return {
    view,
    setView,
    limits,
    /** Zooming and the Agent view work: a capture is on screen. */
    zoomable: createMemo(() => limits() !== null),
    /** Below 1 zooms in, around the middle of the view. */
    zoomBy(factor: number): void {
      const current = limits();
      const window = view() ?? current?.bounds;
      if (current !== null && window) {
        const middle = (window.tStartNs + window.tEndNs) / 2;
        setView(zoomWindow(window, factor, middle, current));
      }
    },
    fit(): void {
      setRawView(null);
    },
    /** What the plot draws; the live view is always `full`. */
    displayMode,
    setMode,
    setColumns,
    mark,
    removeMark(): void {
      setMark(null);
    },
    /** Zooms to the window as soon as its capture is on screen. */
    show: setAsked,
    detail,
  };
}

export type PlotViewState = ReturnType<typeof createPlotViewState>;
