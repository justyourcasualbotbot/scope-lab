import { createSignal } from "solid-js";
import type { Timers } from "../client/index";
import type { ApiWire } from "../types/index";

/** Why the running preview shows no new picture; null while pictures arrive as expected. */
export type Quiet = "no_data" | "trigger" | null;

const TICK_MS = 500;
/** Longer than the wait between two pictures at the lowest preview rate, 1 per second. */
const ALLOWED_GAP_MS = 2000;

/** The trigger may hold pictures back for as long as it likes. */
function waitsForTrigger(config: ApiWire.AcquisitionConfig | undefined): boolean {
  const mode = config?.trigger?.mode;
  return mode === "normal" || mode === "single";
}

/** How long one picture may take with these settings. */
function allowedGapMs(config: ApiWire.AcquisitionConfig | undefined): number {
  const acquiredMs = ((config?.num_samples ?? 0) / (config?.sample_rate_hz || 1)) * 1000;
  const trigger = config?.trigger;
  const autoMs = trigger?.mode === "auto" ? (trigger.auto_trigger_ms ?? 0) : 0;
  return ALLOWED_GAP_MS + acquiredMs + autoMs;
}

/**
 * Notices a preview that stands still. It only compares the count of received pictures a few times
 * per second, so a picture costs nothing extra.
 */
export function createPreviewWatch(options: {
  readonly timers: Timers;
  readonly received: () => number;
  /** True while no picture is expected, for example during a capture. */
  readonly paused: () => boolean;
  readonly config: () => ApiWire.AcquisitionConfig | undefined;
  /** Called once per standstill: the connection may be dead. */
  readonly check: () => void;
}) {
  const { timers } = options;
  const [quiet, setQuiet] = createSignal<Quiet>(null);
  let timer: unknown;
  let count = 0;
  let changedAt = 0;
  let checked = false;

  function restart(): void {
    count = options.received();
    changedAt = timers.now();
    checked = false;
    setQuiet(null);
  }

  function tick(): void {
    timer = timers.setTimeout(tick, TICK_MS);
    if (options.paused() || options.received() !== count) {
      restart();
    } else if (timers.now() - changedAt >= allowedGapMs(options.config())) {
      setQuiet(waitsForTrigger(options.config()) ? "trigger" : "no_data");
      if (!checked) {
        checked = true;
        options.check();
      }
    }
  }

  return {
    quiet,
    /** Follows the preview subscription. */
    setRunning(running: boolean): void {
      timers.clearTimeout(timer);
      restart();
      if (running) {
        timer = timers.setTimeout(tick, TICK_MS);
      }
    },
  };
}
