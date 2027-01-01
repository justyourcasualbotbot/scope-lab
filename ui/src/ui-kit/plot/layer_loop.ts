import {
  LAYER_NAMES,
  type LayerName,
  type LayerStats,
  type PlotStats,
  recordRedraw,
} from "./plot_stats";

export interface FrameClock {
  request(callback: () => void): number;
  cancel(handle: number): void;
  now(): number;
}

export const browserClock: FrameClock = {
  request: (callback) => requestAnimationFrame(callback),
  cancel: (handle) => cancelAnimationFrame(handle),
  now: () => performance.now(),
};

export interface LayerLoopHooks {
  /** Returns true to skip this display frame because `drawNow` should follow within it. */
  readonly postpone: () => boolean;
  /** Runs first in every display frame, before the dirty layers are drawn. */
  readonly beforeDraw: () => void;
  readonly draw: Readonly<Record<LayerName, () => void>>;
}

/** One dirty flag per layer and one animation frame request that exists only while needed. */
export class LayerLoop {
  private readonly dirty: Record<LayerName, boolean> = {
    grid: false,
    traces: false,
    overlay: false,
  };
  private handle: number | null = null;
  private visible = true;
  private wanted = false;
  private ticking = false;
  private postponed = false;

  constructor(
    private readonly hooks: LayerLoopHooks,
    private readonly stats: PlotStats,
    private readonly clock: FrameClock = browserClock,
  ) {}

  invalidate(...layers: readonly LayerName[]): void {
    this.mark(layers);
    this.wake();
  }

  /** Requests a frame even if no layer is dirty, so that `beforeDraw` runs. */
  wake(): void {
    this.wanted = true;
    if (this.visible && !this.ticking && this.handle === null) {
      this.handle = this.clock.request(this.onFrame);
    }
  }

  /** While hidden nothing is drawn; what became dirty is drawn on return. */
  setVisible(visible: boolean): void {
    if (visible === this.visible) {
      return;
    }
    this.visible = visible;
    if (!visible) {
      this.stop();
    } else if (this.wanted) {
      this.wake();
    }
  }

  /**
   * Draws the dirty layers, and `layers` with them, at once: after a resize, which clears the
   * canvases, and for a live frame, which arrives in a display frame.
   */
  drawNow(...layers: readonly LayerName[]): void {
    this.mark(layers);
    if (!this.visible) {
      this.wanted ||= layers.length > 0;
      return;
    }
    this.stop();
    this.draw();
  }

  stop(): void {
    if (this.handle !== null) {
      this.clock.cancel(this.handle);
      this.handle = null;
    }
  }

  private mark(layers: readonly LayerName[]): void {
    for (const layer of layers) {
      this.dirty[layer] = true;
    }
  }

  private readonly onFrame = (): void => {
    this.handle = null;
    // Never twice in a row: a report that does not come must not stop the drawing.
    if (!this.postponed && this.hooks.postpone()) {
      this.postponed = true;
      // `drawNow` cancels this.
      this.wake();
    } else {
      this.draw();
    }
  };

  private draw(): void {
    this.postponed = false;
    this.ticking = true;
    this.hooks.beforeDraw();
    // Whatever beforeDraw made dirty is drawn right below, without another frame.
    this.wanted = false;
    for (const layer of LAYER_NAMES) {
      if (this.dirty[layer]) {
        this.dirty[layer] = false;
        this.drawLayer(layer, this.stats.layers[layer]);
      }
    }
    this.ticking = false;
    if (this.wanted) {
      this.wake();
    }
  }

  private drawLayer(layer: LayerName, stats: LayerStats): void {
    const start = this.clock.now();
    this.hooks.draw[layer]();
    recordRedraw(stats, this.clock.now() - start);
  }
}
