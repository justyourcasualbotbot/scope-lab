import type { TimeWindow } from "../../types/index";
import type { ViewLimits } from "./plot_types";

/** Maps visible time to a pixel range. Any pixel unit works. */
export interface TimeScale {
  readonly view: TimeWindow;
  readonly left: number;
  readonly width: number;
}

export function timeToX(scale: TimeScale, tNs: number): number {
  const { tStartNs, tEndNs } = scale.view;
  return scale.left + ((tNs - tStartNs) / (tEndNs - tStartNs)) * scale.width;
}

export function xToTime(scale: TimeScale, x: number): number {
  const { tStartNs, tEndNs } = scale.view;
  return tStartNs + ((x - scale.left) / scale.width) * (tEndNs - tStartNs);
}

export function isUsableWindow(view: TimeWindow | null): view is TimeWindow {
  return (
    view !== null &&
    Number.isFinite(view.tStartNs) &&
    Number.isFinite(view.tEndNs) &&
    view.tEndNs > view.tStartNs
  );
}

export function sameWindow(a: TimeWindow | null, b: TimeWindow | null): boolean {
  if (a === null || b === null) {
    return a === b;
  }
  return a.tStartNs === b.tStartNs && a.tEndNs === b.tEndNs;
}

/** Keeps a window inside the limits: first its span, then its position. */
export function limitWindow(view: TimeWindow, limits: ViewLimits): TimeWindow {
  const { bounds, minSpanNs } = limits;
  let span = view.tEndNs - view.tStartNs;
  let start = view.tStartNs;
  if (span < minSpanNs) {
    start -= (minSpanNs - span) / 2;
    span = minSpanNs;
  }
  if (bounds !== null) {
    if (span >= bounds.tEndNs - bounds.tStartNs) {
      return { tStartNs: bounds.tStartNs, tEndNs: bounds.tEndNs };
    }
    start = Math.min(Math.max(start, bounds.tStartNs), bounds.tEndNs - span);
  }
  return { tStartNs: start, tEndNs: start + span };
}

/** Scales the visible span by `factor` (below 1 zooms in) while `anchorNs` stays in place. */
export function zoomWindow(
  view: TimeWindow,
  factor: number,
  anchorNs: number,
  limits: ViewLimits,
): TimeWindow {
  const span = view.tEndNs - view.tStartNs;
  const maxSpan = limits.bounds === null ? Infinity : limits.bounds.tEndNs - limits.bounds.tStartNs;
  const newSpan = Math.min(Math.max(span * factor, limits.minSpanNs), maxSpan);
  const ratio = (anchorNs - view.tStartNs) / span;
  const start = anchorNs - ratio * newSpan;
  return limitWindow({ tStartNs: start, tEndNs: start + newSpan }, limits);
}

export function panWindow(view: TimeWindow, deltaNs: number, limits: ViewLimits): TimeWindow {
  return limitWindow({ tStartNs: view.tStartNs + deltaNs, tEndNs: view.tEndNs + deltaNs }, limits);
}

/** The window that puts time `tA` at pixel `xA` and `tB` at `xB` (two fingers of a pinch). */
export function pinchWindow(
  scale: TimeScale,
  a: { readonly tNs: number; readonly x: number },
  b: { readonly tNs: number; readonly x: number },
  limits: ViewLimits,
): TimeWindow {
  const distance = b.x - a.x;
  const nsPerPx = (b.tNs - a.tNs) / distance;
  if (!Number.isFinite(nsPerPx) || nsPerPx <= 0) {
    return scale.view;
  }
  const start = a.tNs - (a.x - scale.left) * nsPerPx;
  return limitWindow({ tStartNs: start, tEndNs: start + scale.width * nsPerPx }, limits);
}

/** Smallest 1-2-5 step that is at least `minStep`. */
export function niceStep(minStep: number): number {
  const power = 10 ** Math.floor(Math.log10(minStep));
  for (const factor of [1, 2, 5]) {
    // The tolerance keeps 5.000000001e3 from skipping to the next step.
    if (factor * power >= minStep * (1 - 1e-9)) {
      return factor * power;
    }
  }
  return 10 * power;
}

const TIME_UNITS = [
  { ns: 1e9, name: "s" },
  { ns: 1e6, name: "ms" },
  { ns: 1e3, name: "µs" },
  { ns: 1, name: "ns" },
] as const;

/** Formats a time with just enough decimals to tell neighbours `stepNs` apart. */
export function formatTime(tNs: number, stepNs: number, largestNs = Math.abs(tNs)): string {
  const unit =
    TIME_UNITS.find((candidate) => largestNs >= candidate.ns * (1 - 1e-9)) ?? TIME_UNITS[3];
  const decimals = Math.min(12, Math.max(0, -Math.floor(Math.log10(stepNs / unit.ns) + 1e-9)));
  const text = (Math.abs(tNs) / unit.ns).toFixed(decimals);
  const sign = tNs < 0 && Number(text) !== 0 ? "−" : "";
  return `${sign}${text} ${unit.name}`;
}

export function levelKeyStep(spanVolts: number): number {
  return niceStep(spanVolts / 200);
}

/** The trigger level next to its marker: as fine as dragging sets it, and finer if it is. */
export function formatTriggerLevel(volts: number, spanVolts: number): string {
  const decimals = String(Number(volts.toFixed(6))).split(".")[1]?.length ?? 0;
  return formatVolts(volts, Math.min(levelKeyStep(spanVolts) / 10, 10 ** -decimals));
}

export function formatVolts(volts: number, stepVolts: number): string {
  const decimals = Math.min(9, Math.max(0, -Math.floor(Math.log10(stepVolts) + 1e-9)));
  const text = Math.abs(volts).toFixed(decimals);
  return `${volts < 0 && Number(text) !== 0 ? "−" : ""}${text} V`;
}

export interface TimeTicks {
  readonly stepNs: number;
  readonly ticks: readonly { readonly tNs: number; readonly label: string }[];
}

/**
 * 1-2-5 ticks for the visible window. Labels share one unit and never touch: the step grows until
 * the longest label plus a gap fits between two ticks.
 */
export function timeTicks(scale: TimeScale, charWidth: number, minSpacing: number): TimeTicks {
  const { tStartNs, tEndNs } = scale.view;
  const nsPerPx = (tEndNs - tStartNs) / scale.width;
  const largest = Math.max(Math.abs(tStartNs), Math.abs(tEndNs));
  let spacing = minSpacing;
  let stepNs = niceStep(spacing * nsPerPx);
  for (let attempt = 0; attempt < 4; attempt++) {
    const longest = Math.max(
      formatTime(tStartNs, stepNs, largest).length,
      formatTime(tEndNs, stepNs, largest).length,
    );
    spacing = (longest + 2) * charWidth;
    if (stepNs / nsPerPx >= spacing) {
      break;
    }
    stepNs = niceStep(spacing * nsPerPx);
  }
  const ticks: { tNs: number; label: string }[] = [];
  const last = Math.floor(tEndNs / stepNs + 1e-9);
  for (let index = Math.ceil(tStartNs / stepNs - 1e-9); index <= last; index++) {
    // `+ 0` turns -0 into 0.
    const tNs = index * stepNs + 0;
    ticks.push({ tNs, label: formatTime(tNs, stepNs, largest) });
  }
  return { stepNs, ticks };
}
