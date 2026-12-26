export const LAYER_NAMES = ["grid", "traces", "overlay"] as const;
export type LayerName = (typeof LAYER_NAMES)[number];

export interface LayerStats {
  redraws: number;
  lastMs: number;
  maxMs: number;
  totalMs: number;
}

/** Plain counters, updated in place. Readers compare two readings; nothing is ever reset. */
export interface PlotStats {
  readonly layers: Readonly<Record<LayerName, LayerStats>>;
  framesReceived: number;
  framesDrawn: number;
  /** Frames replaced by a newer one before they were drawn. */
  framesDropped: number;
  resizes: number;
}

/**
 * Property on the plot's host element that holds its PlotStats. A registered symbol, so that a
 * browser test can read the counters of a production build.
 */
export const PLOT_STATS_KEY = "scope-lab.plot-stats";

export function createPlotStats(): PlotStats {
  const layer = (): LayerStats => ({ redraws: 0, lastMs: 0, maxMs: 0, totalMs: 0 });
  return {
    layers: { grid: layer(), traces: layer(), overlay: layer() },
    framesReceived: 0,
    framesDrawn: 0,
    framesDropped: 0,
    resizes: 0,
  };
}

export function recordRedraw(stats: LayerStats, ms: number): void {
  stats.redraws += 1;
  stats.lastMs = ms;
  stats.totalMs += ms;
  if (ms > stats.maxMs) {
    stats.maxMs = ms;
  }
}
