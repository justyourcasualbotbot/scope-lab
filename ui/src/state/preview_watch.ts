import { createSignal } from "solid-js";
import type { Timers } from "../client/index";
import type { ApiWire } from "../types/index";

/** Why the running preview shows no new picture; null while pictures arrive as expected. */
export type Quiet = "no_data" | "trigger" | null;

const TICK_MS = 500;
/** Longer than the wait between two pictures at the lowest preview rate, 1 per second. */
const ALLOWED_GAP_MS = 2000;

/** After this time without a trigger the daemon gives a live picture up, and starts the next one. */
const PREVIEW_WAIT_MS = 5000;

/** The trigger may hold pictures back for as long as it likes. */
function waitsForTrigger(config: ApiWire.AcquisitionConfig | undefined): boolean {
  const trigger = config?.trigger;
  if (trigger?.mode === "normal" || trigger?.mode === "single") return true;
  // An automatic trigger that never comes: 0 means never.
  const auto = trigger?.mode === "auto" ? trigger.auto_trigger_ms : undefined;
  return auto === 0 || (auto ?? 0) >= PREVIEW_WAIT_MS;
}

/** How long one picture may take with these settings. */
function allowedGapMs(config: ApiWire.AcquisitionConfig | undefined): number {
  const acquiredMs = ((config?.num_samples ?? 0) / (config?.sample_rate_hz || 1)) * 1000;
  const trigger = config?.trigger;
  const autoMs =
    trigger?.mode === "auto" && !waitsForTrigger(config) ? (trigger.auto_trigger_ms ?? 0) : 0;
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
  /** Whether the settings let the trigger hold pictures back, at the last look. */
  let waited = false;

  function restart(next: Quiet = null): void {
    count = options.received();
    changedAt = timers.now();
    checked = false;
    setQuiet(next);
  }

  function tick(): void {
    timer = timers.setTimeout(tick, TICK_MS);
    const waits = waitsForTrigger(options.config());
    // New settings that end the wait get their own time for a picture.
    const ended = waited && !waits;
    waited = waits;
    if (options.received() !== count || ended) {
      restart();
    } else if (options.paused()) {
      // The picture still stands: a live view that waited for its trigger waits on after a capture.
      restart(quiet() === "trigger" ? "trigger" : null);
    } else if (timers.now() - changedAt >= allowedGapMs(options.config())) {
      setQuiet(waits ? "trigger" : "no_data");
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
