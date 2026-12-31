import type { PlotFrame, TimeWindow } from "../../types/index";
import { type CanvasTokens, readCanvasTokens, watchCanvasTokens } from "../canvas_tokens";
import { drawGrid } from "./draw_grid";
import { drawOverlay } from "./draw_overlay";
import { TracePainter } from "./draw_traces";
import { layoutLanes, type PlotLayout } from "./lane_layout";
import { LayerLoop } from "./layer_loop";
import {
  contentTop,
  FONT_SIZE,
  findLane,
  isLaneVisible,
  levelAt,
  type PlacedLane,
  type PlotScene,
  shownLevelY,
  toDevice,
} from "./plot_geometry";
import { PlotHandles } from "./plot_handles";
import { type InteractionTarget, PlotInteraction } from "./plot_interaction";
import { PlotMarks } from "./plot_marks";
import {
  createPlotStats,
  LAYER_NAMES,
  type LayerName,
  PLOT_STATS_KEY,
  type PlotStats,
} from "./plot_stats";
import { PlotSurface, type SurfaceSize } from "./plot_surface";
import type {
  AgentWindow,
  AnalogChannelId,
  AnalogLane,
  PlotCallbacks,
  PlotCursors,
  PlotDisplayMode,
  PlotLanes,
  TriggerMarker,
  ViewLimits,
  VoltageCursors,
} from "./plot_types";
import { isUsableWindow, limitWindow, sameWindow, type TimeScale } from "./time_axis";

const TRACES: readonly LayerName[] = ["traces"];
const NO_LANES: PlotLanes = { analog: [], digital: [] };
const NO_LIMITS: ViewLimits = { bounds: null, minSpanNs: 1 };
/** Below this width the smaller lane heights are used, unless `setCompact` decides. */
const COMPACT_WIDTH = 480;
const NO_SIZE: SurfaceSize = {
  width: 0,
  height: 0,
  deviceWidth: 0,
  deviceHeight: 0,
  pixelRatio: 1,
};

/**
 * Draws oscilloscope traces on three stacked canvases. Setters only store the new value and mark
 * layers dirty; at most one redraw per display frame follows.
 */
export class PlotEngine {
  readonly stats: PlotStats = createPlotStats();

  private readonly surface: PlotSurface;
  private readonly handles: PlotHandles;
  private readonly interaction: PlotInteraction;
  private readonly loop: LayerLoop;
  private readonly painter = new TracePainter();
  private readonly stopWatchingTokens: () => void;

  private tokens: CanvasTokens;
  private size: SurfaceSize = NO_SIZE;
  private layout: PlotLayout = layoutLanes(0, 0, NO_LANES, false);
  private font = "";
  private charWidth = 0;
  private scrollTop = 0;
  /** Rebuilt when null. */
  private scene: PlotScene | null = null;
  private spacerHeight = 0;
  private gridStepNs: number | null = null;
  private columns = 0;
  private resizing = false;

  private frame: PlotFrame | null = null;
  /** A sharper picture of a part of `frame`. */
  private detail: PlotFrame | null = null;
  private framePending = false;
  private lanes: PlotLanes = NO_LANES;
  private compact: boolean | null = null;
  /** Null follows the frame. */
  private view: TimeWindow | null = null;
  private limits: ViewLimits = NO_LIMITS;
  private zoomEnabled = false;
  private readonly marks = new PlotMarks(() => this.loop.invalidate("overlay"));
  private agentWindow: AgentWindow | null = null;
  private mode: PlotDisplayMode = "full";

  private callbacks: PlotCallbacks = {};
  private viewChangedByUser = false;

  constructor(private readonly host: HTMLElement) {
    host.dataset["scopePlot"] = "";
    Object.defineProperty(host, Symbol.for(PLOT_STATS_KEY), {
      value: this.stats,
      configurable: true,
    });
    this.tokens = readCanvasTokens(host);
    this.loop = new LayerLoop(
      {
        // A resize redraws everything right after this; drawing now would double the work.
        postpone: () => this.surface.resizePending(),
        beforeDraw: () => this.beforeDraw(),
        draw: {
          grid: () => this.drawGridLayer(),
          traces: () => this.drawTraces(),
          overlay: () => this.drawOverlay(),
        },
      },
      this.stats,
    );
    this.surface = new PlotSurface(host, (size) => this.onResize(size));
    this.handles = new PlotHandles(this.surface.stack);
    this.interaction = new PlotInteraction(this.createInteractionTarget());
    this.surface.scroller.addEventListener("scroll", this.onScroll, { passive: true });
    host.ownerDocument.addEventListener("visibilitychange", this.updateVisibility);
    this.stopWatchingTokens = watchCanvasTokens(host, (tokens) => {
      this.tokens = tokens;
      this.updateFont();
      this.invalidateAll();
    });
    this.setZoomEnabled(false);
    this.updateVisibility();
  }

  dispose(): void {
    this.loop.setVisible(false);
    this.stopWatchingTokens();
    this.host.ownerDocument.removeEventListener("visibilitychange", this.updateVisibility);
    this.interaction.dispose();
    this.surface.dispose();
    Reflect.deleteProperty(this.host, Symbol.for(PLOT_STATS_KEY));
  }

  /**
   * Shows a frame. A frame that was not drawn yet is replaced. The engine keeps the arrays for
   * redraws while zooming: do not write to them until the next `setFrame`.
   */
  setFrame(frame: PlotFrame | null): void {
    this.loop.invalidate(...this.takeFrame(frame));
  }

  /**
   * `setFrame` for a caller that already runs in a display frame: the frame is drawn in this one.
   * Waiting for the next one would lose every second picture while the plot is being resized.
   */
  showFrame(frame: PlotFrame | null): void {
    const layers = this.takeFrame(frame);
    if (this.surface.resizePending()) {
      this.loop.invalidate(...layers);
    } else {
      this.loop.drawNow(...layers);
    }
  }

  /** Keeps the frame and names the layers that it changes. */
  private takeFrame(frame: PlotFrame | null): readonly LayerName[] {
    if (this.framePending) {
      this.stats.framesDropped += 1;
    }
    const before = this.effectiveView();
    this.frame = frame;
    this.framePending = frame !== null;
    if (frame !== null) {
      this.stats.framesReceived += 1;
    }
    if (sameWindow(before, this.effectiveView())) {
      return TRACES;
    }
    this.scene = null;
    return LAYER_NAMES;
  }

  /**
   * Draws `detail` over the frame where it covers, for example the envelope of the zoomed window.
   * The frame stays visible around it, so that panning never shows an empty stretch.
   */
  setDetail(detail: PlotFrame | null): void {
    if (detail !== this.detail) {
      this.detail = detail;
      this.loop.invalidate("traces");
    }
  }

  /** Sets the visible window; `null` always shows the whole frame. */
  setView(view: TimeWindow | null): void {
    this.viewChangedByUser = false;
    if (!sameWindow(view, this.view)) {
      this.view = isUsableWindow(view) ? view : null;
      this.invalidateAll();
    }
  }

  setViewLimits(limits: ViewLimits | null): void {
    this.limits = limits ?? NO_LIMITS;
  }

  /** The window on screen, or null before the first frame. */
  effectiveView(): TimeWindow | null {
    if (this.view !== null) {
      return this.view;
    }
    return isUsableWindow(this.frame) ? this.frame : null;
  }

  setZoomEnabled(enabled: boolean): void {
    this.zoomEnabled = enabled;
    // While zooming is on, only vertical scrolling is left to the browser.
    this.surface.scroller.style.touchAction = enabled ? "pan-y" : "auto";
  }

  setLanes(lanes: PlotLanes): void {
    if (lanes !== this.lanes) {
      this.lanes = lanes;
      this.updateLayout();
    }
  }

  /** `null` chooses by width. */
  setCompact(compact: boolean | null): void {
    if (compact !== this.compact) {
      this.compact = compact;
      this.updateLayout();
    }
  }

  setCursors(cursors: PlotCursors | null): void {
    this.marks.setCursors(cursors);
  }

  /** Scrolls to the lane of the channel when V1 and V2 appear there, so that they can be seen. */
  setVoltageCursors(cursors: VoltageCursors | null): void {
    const appears = cursors !== null && cursors.channel !== this.marks.voltage?.channel;
    this.marks.setVoltage(cursors);
    if (appears) {
      this.revealLane(cursors.channel);
    }
  }

  setTrigger(trigger: TriggerMarker | null): void {
    this.marks.setTrigger(trigger);
  }

  setAgentWindow(agentWindow: AgentWindow | null): void {
    if (agentWindow !== this.agentWindow) {
      this.agentWindow = agentWindow;
      this.scene = null;
      this.loop.invalidate("grid");
    }
  }

  setDisplayMode(mode: PlotDisplayMode): void {
    if (mode !== this.mode) {
      this.mode = mode;
      this.loop.invalidate("traces");
    }
  }

  setCallbacks(callbacks: PlotCallbacks): void {
    this.callbacks = callbacks;
  }

  focus(): void {
    this.surface.scroller.focus();
  }

  setLabel(label: string): void {
    this.surface.scroller.setAttribute("aria-label", label);
  }

  private invalidateAll(): void {
    this.scene = null;
    this.loop.invalidate("grid", "traces", "overlay");
  }

  private getScene(): PlotScene {
    this.scene ??= {
      layout: this.layout,
      lanes: this.lanes,
      tokens: this.tokens,
      scale: this.size.pixelRatio,
      deviceWidth: this.size.deviceWidth,
      deviceHeight: this.size.deviceHeight,
      font: this.font,
      charWidth: this.charWidth,
      scrollTop: Math.min(this.scrollTop, this.layout.overflow),
      view: this.effectiveView(),
      agentWindow: this.agentWindow,
    };
    return this.scene;
  }

  private drawGridLayer(): void {
    const scene = this.getScene();
    const stepNs = drawGrid(this.surface.contexts.grid, scene);
    const { plotLeft, plotRight } = scene.layout;
    const columns = toDevice(scene, plotRight) - toDevice(scene, plotLeft);
    if (columns !== this.columns) {
      this.columns = columns;
      this.callbacks.onColumnsChange?.(columns);
    }
    if (stepNs !== this.gridStepNs) {
      this.gridStepNs = stepNs;
      this.callbacks.onGridStepChange?.(stepNs);
    }
  }

  private drawTraces(): void {
    const { traces } = this.surface.contexts;
    this.painter.draw(traces, this.getScene(), this.frame, this.detail, this.mode);
    if (this.framePending) {
      this.framePending = false;
      this.stats.framesDrawn += 1;
    }
  }

  private drawOverlay(): void {
    const scene = this.getScene();
    drawOverlay(this.surface.contexts.overlay, scene, this.marks);
    this.handles.update(scene, this.marks);
  }

  private beforeDraw(): void {
    if (!this.resizing && this.spacerHeight !== this.layout.overflow) {
      this.spacerHeight = this.layout.overflow;
      this.surface.setOverflow(this.spacerHeight);
    }
    if (this.viewChangedByUser) {
      this.viewChangedByUser = false;
      const view = this.view ?? this.limits.bounds;
      if (view !== null) this.callbacks.onViewChange?.(view);
    }
    this.marks.report(this.callbacks);
  }

  private onResize(size: SurfaceSize): void {
    const old = this.size;
    this.size = size;
    this.updateVisibility();
    if (size.deviceWidth === 0 || size.deviceHeight === 0) {
      return;
    }
    if (
      size.deviceWidth !== old.deviceWidth ||
      size.deviceHeight !== old.deviceHeight ||
      size.pixelRatio !== old.pixelRatio
    ) {
      this.stats.resizes += 1;
      this.surface.resize(size);
      this.updateFont();
      this.updateLayout();
    }
    // Resizing may have cleared the canvases, and the browser paints right after this callback. A spacer
    // change here could trigger another resize in the same frame, so it waits for the next one.
    this.resizing = true;
    this.loop.drawNow();
    this.resizing = false;
    if (this.spacerHeight !== this.layout.overflow) {
      this.loop.wake();
    }
  }

  private updateLayout(): void {
    const { width, height } = this.size;
    const compact = this.compact ?? width < COMPACT_WIDTH;
    this.layout = layoutLanes(width, height, this.lanes, compact);
    this.updateMoreBelow();
    this.invalidateAll();
  }

  private updateMoreBelow(): void {
    const { overflow, lanesBottom } = this.layout;
    // In a zoomed browser the last scroll position can be more than a pixel short.
    const more = this.size.height > 0 && overflow - this.scrollTop > 2;
    this.surface.setMoreBelow(more ? lanesBottom : null);
  }

  private updateFont(): void {
    const pixels = Math.round(FONT_SIZE * this.size.pixelRatio);
    this.font = `${pixels}px ${this.tokens.fontFamily}`;
    const context = this.surface.contexts.grid;
    context.font = this.font;
    this.charWidth = context.measureText("0").width;
  }

  private readonly onScroll = (): void => {
    const { scrollTop } = this.surface.scroller;
    if (scrollTop !== this.scrollTop) {
      this.scrollTop = scrollTop;
      this.updateMoreBelow();
      this.invalidateAll();
    }
  };

  private readonly updateVisibility = (): void => {
    const hasSize = this.size.deviceWidth > 0 && this.size.deviceHeight > 0;
    this.loop.setVisible(hasSize && !this.host.ownerDocument.hidden);
  };

  private changeView(view: TimeWindow): void {
    if (!sameWindow(view, this.effectiveView())) {
      const limited = limitWindow(view, this.limits);
      // All of it is no window of its own: the next picture brings its own.
      this.view = sameWindow(limited, this.limits.bounds) ? null : limited;
      this.viewChangedByUser = true;
      this.invalidateAll();
    }
  }

  private placedLane(channel: AnalogChannelId): PlacedLane | null {
    return findLane(this.lanes, this.layout, channel);
  }

  private revealLane(channel: AnalogChannelId): void {
    const placed = this.placedLane(channel);
    if (placed !== null && !isLaneVisible(this.getScene(), placed.box)) {
      this.surface.scroller.scrollTop = placed.box.top;
    }
  }

  private laneOf(channel: AnalogChannelId | undefined): AnalogLane | null {
    return channel === undefined ? null : (this.placedLane(channel)?.lane ?? null);
  }

  private createInteractionTarget(): InteractionTarget {
    const { marks } = this;
    return {
      scroller: this.surface.scroller,
      handles: this.handles,
      timeScale: (): TimeScale | null => {
        const view = this.effectiveView();
        const { plotLeft, plotRight } = this.layout;
        return view === null || plotRight <= plotLeft
          ? null
          : { view, left: plotLeft, width: plotRight - plotLeft };
      },
      lanesBottom: () => this.layout.lanesBottom,
      viewLimits: () => this.limits,
      zoomEnabled: () => this.zoomEnabled,
      cursorValue: (id) => marks.value(id),
      voltageLane: () => this.laneOf(marks.voltage?.channel),
      trigger: () => marks.trigger,
      triggerLane: () =>
        this.laneOf(marks.trigger?.kind === "analog" ? marks.trigger.channel : undefined),
      voltsAt: (lane, y) => {
        const placed = this.placedLane(lane.channel);
        return placed === null ? null : levelAt(this.getScene(), placed, y);
      },
      yAt: (lane, volts) => {
        const placed = this.placedLane(lane.channel);
        return placed === null ? null : shownLevelY(this.getScene(), placed, volts);
      },
      inLane: (lane, y) => {
        const box = this.placedLane(lane.channel)?.box;
        const top = box === undefined ? 0 : contentTop(this.getScene()) + box.top;
        return box !== undefined && y >= top && y <= top + box.height;
      },
      changeView: (view) => this.changeView(view),
      moveCursor: (id, value) => marks.move(id, value),
      moveTriggerLevel: (volts) => marks.moveTriggerLevel(volts),
      setLevelLine: (visible) => marks.setLevelLine(visible),
    };
  }
}
