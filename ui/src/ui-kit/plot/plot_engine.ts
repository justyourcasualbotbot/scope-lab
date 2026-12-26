import type { PlotFrame, TimeWindow } from "../../types/index";
import { type CanvasTokens, readCanvasTokens, watchCanvasTokens } from "../canvas_tokens";
import { drawGrid } from "./draw_grid";
import { drawOverlay, type OverlayState } from "./draw_overlay";
import { TracePainter } from "./draw_traces";
import { layoutLanes, type PlotLayout } from "./lane_layout";
import { LayerLoop } from "./layer_loop";
import { FONT_SIZE, type PlotScene, toDevice, voltsToY } from "./plot_geometry";
import { PlotHandles } from "./plot_handles";
import { type InteractionTarget, PlotInteraction } from "./plot_interaction";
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
  AnalogLane,
  CursorId,
  PlotCallbacks,
  PlotCursors,
  PlotDisplayMode,
  PlotLanes,
  TriggerMarker,
  ViewLimits,
} from "./plot_types";
import { isUsableWindow, limitWindow, sameWindow, type TimeScale, zoomWindow } from "./time_axis";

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
  private resizing = false;

  private frame: PlotFrame | null = null;
  private framePending = false;
  private lanes: PlotLanes = NO_LANES;
  private compact: boolean | null = null;
  /** Null follows the frame. */
  private view: TimeWindow | null = null;
  private limits: ViewLimits = NO_LIMITS;
  private zoomEnabled = false;
  private cursors: PlotCursors | null = null;
  private trigger: TriggerMarker | null = null;
  private agentWindow: AgentWindow | null = null;
  private mode: PlotDisplayMode = "full";
  private levelLine = false;

  private callbacks: PlotCallbacks = {};
  private readonly changedByUser = { view: false, T1: false, T2: false, trigger: false };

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

  /** Sets the visible window; `null` always shows the whole frame. */
  setView(view: TimeWindow | null): void {
    this.changedByUser.view = false;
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

  /** For − and + buttons: below 1 zooms in, around the middle of the view. */
  zoomBy(factor: number): void {
    const view = this.effectiveView();
    if (view !== null && this.zoomEnabled) {
      const middle = (view.tStartNs + view.tEndNs) / 2;
      this.changeView(zoomWindow(view, factor, middle, this.limits));
    }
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
    const current = this.cursors;
    if (cursors?.t1Ns !== current?.t1Ns || cursors?.t2Ns !== current?.t2Ns) {
      this.cursors = cursors;
      this.loop.invalidate("overlay");
    }
  }

  setTrigger(trigger: TriggerMarker | null): void {
    if (trigger !== this.trigger) {
      this.trigger = trigger;
      this.loop.invalidate("overlay");
    }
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
    const stepNs = drawGrid(this.surface.contexts.grid, this.getScene());
    if (stepNs !== this.gridStepNs) {
      this.gridStepNs = stepNs;
      this.callbacks.onGridStepChange?.(stepNs);
    }
  }

  private drawTraces(): void {
    this.painter.draw(this.surface.contexts.traces, this.getScene(), this.frame, this.mode);
    if (this.framePending) {
      this.framePending = false;
      this.stats.framesDrawn += 1;
    }
  }

  private drawOverlay(): void {
    const scene = this.getScene();
    const state: OverlayState = {
      cursors: this.cursors,
      trigger: this.trigger,
      showTriggerLevel: this.levelLine,
    };
    drawOverlay(this.surface.contexts.overlay, scene, state);
    this.handles.update(scene, state);
  }

  private beforeDraw(): void {
    if (!this.resizing && this.spacerHeight !== this.layout.overflow) {
      this.spacerHeight = this.layout.overflow;
      this.surface.setOverflow(this.spacerHeight);
    }
    const { changedByUser: changed, callbacks } = this;
    if (changed.view) {
      changed.view = false;
      if (this.view !== null) callbacks.onViewChange?.(this.view);
    }
    if (changed.T1) {
      changed.T1 = false;
      if (this.cursors !== null) callbacks.onCursorMove?.("T1", this.cursors.t1Ns);
    }
    if (changed.T2) {
      changed.T2 = false;
      if (this.cursors !== null) callbacks.onCursorMove?.("T2", this.cursors.t2Ns);
    }
    if (changed.trigger) {
      changed.trigger = false;
      if (this.trigger?.kind === "analog") {
        callbacks.onTriggerLevelChange?.(this.trigger.levelVolts);
      }
    }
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
      this.view = limitWindow(view, this.limits);
      this.changedByUser.view = true;
      this.invalidateAll();
    }
  }

  private moveCursor(id: CursorId, tNs: number): void {
    const { cursors } = this;
    if (cursors === null || tNs === (id === "T1" ? cursors.t1Ns : cursors.t2Ns)) {
      return;
    }
    this.cursors =
      id === "T1" ? { t1Ns: tNs, t2Ns: cursors.t2Ns } : { t1Ns: cursors.t1Ns, t2Ns: tNs };
    this.changedByUser[id] = true;
    this.loop.invalidate("overlay");
  }

  private triggerLane(): { lane: AnalogLane; index: number } | null {
    const { trigger } = this;
    if (trigger?.kind !== "analog") {
      return null;
    }
    const index = this.lanes.analog.findIndex((lane) => lane.channel === trigger.channel);
    const lane = this.lanes.analog[index];
    return lane === undefined ? null : { lane, index };
  }

  private triggerLevelAt(y: number): number | null {
    const found = this.triggerLane();
    const box = found === null ? undefined : this.layout.analog[found.index];
    if (found === null || box === undefined) {
      return null;
    }
    const { lane } = found;
    const scene = this.getScene();
    const mapping = voltsToY(scene, lane, box, 1);
    const volts = (toDevice(scene, y) - mapping.offset) / mapping.scale;
    return Math.min(Math.max(volts, lane.minVolts), lane.maxVolts);
  }

  private createInteractionTarget(): InteractionTarget {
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
      viewLimits: () => this.limits,
      zoomEnabled: () => this.zoomEnabled,
      cursors: () => this.cursors,
      trigger: () => this.trigger,
      triggerLane: () => this.triggerLane()?.lane ?? null,
      triggerLevelAt: (y) => this.triggerLevelAt(y),
      changeView: (view) => this.changeView(view),
      moveCursor: (id, tNs) => this.moveCursor(id, tNs),
      moveTriggerLevel: (levelVolts) => {
        if (this.trigger?.kind === "analog" && this.trigger.levelVolts !== levelVolts) {
          this.trigger = { ...this.trigger, levelVolts };
          this.changedByUser.trigger = true;
          this.loop.invalidate("overlay");
        }
      },
      setLevelLine: (visible) => {
        if (visible !== this.levelLine) {
          this.levelLine = visible;
          this.loop.invalidate("overlay");
        }
      },
    };
  }
}
