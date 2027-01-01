import type { PlotFrame } from "../types/index";
import type { FrameScheduler } from "./env";

export interface FrameStats {
  readonly received: number;
  readonly delivered: number;
  /** Replaced by a newer frame before anyone drew them. */
  readonly dropped: number;
}

/** Live frames for views, outside Solid's reactivity. */
export interface FrameSource {
  /** Calls `callback` for each delivered frame, and at once with the latest one. */
  subscribe(callback: (frame: PlotFrame) => void): () => void;
  latest(): PlotFrame | null;
  stats(): FrameStats;
}

export interface FrameMailbox extends FrameSource {
  publish(frame: PlotFrame): void;
  setMaxFps(fps: number): void;
  dispose(): void;
}

/** Holds only the newest frame and hands it out at most once per scheduled flush. */
export function createFrameMailbox(options: {
  readonly schedule: FrameScheduler;
  readonly now: () => number;
  readonly log: (message: string) => void;
}): FrameMailbox {
  const subscribers = new Set<(frame: PlotFrame) => void>();
  let latest: PlotFrame | null = null;
  let undelivered = false;
  let cancel: (() => void) | null = null;
  let deliveredAt = Number.NEGATIVE_INFINITY;
  let minIntervalMs = 0;
  let received = 0;
  let delivered = 0;
  let dropped = 0;

  function call(callback: (frame: PlotFrame) => void, frame: PlotFrame): void {
    try {
      callback(frame);
    } catch (error) {
      options.log(`frame subscriber failed: ${String(error)}`);
    }
  }

  function flush(): void {
    cancel = null;
    if (!undelivered || latest === null) {
      return;
    }
    if (options.now() - deliveredAt < minIntervalMs) {
      cancel = options.schedule(flush);
      return;
    }
    undelivered = false;
    deliveredAt = options.now();
    delivered += 1;
    for (const callback of subscribers) {
      call(callback, latest);
    }
  }

  return {
    publish(frame) {
      received += 1;
      if (undelivered) {
        dropped += 1;
      }
      latest = frame;
      undelivered = true;
      cancel ??= options.schedule(flush);
    },
    subscribe(callback) {
      subscribers.add(callback);
      if (latest !== null) {
        call(callback, latest);
      }
      return () => {
        subscribers.delete(callback);
      };
    },
    latest: () => latest,
    stats: () => ({ received, delivered, dropped }),
    setMaxFps(fps) {
      // 10 % slack, so that display-frame jitter does not halve the rate.
      minIntervalMs = fps > 0 ? 900 / fps : 0;
    },
    dispose() {
      cancel?.();
      cancel = null;
      subscribers.clear();
    },
  };
}
