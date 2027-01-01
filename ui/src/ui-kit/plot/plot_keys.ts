import { CURSOR_IDS, cursorKeyStep, type HandleId } from "./plot_handles";
import type { InteractionTarget } from "./plot_interaction";
import type { TimeCursorId, VoltageCursorId } from "./plot_types";
import { levelKeyStep, panWindow, zoomWindow } from "./time_axis";

const KEY_ZOOM_FACTOR = 0.8;

/** The handle that has the focus, or null when the plot itself or nothing of it has it. */
export function focusedHandle(target: InteractionTarget): HandleId | null {
  const { elements } = target.handles;
  const active = target.scroller.ownerDocument.activeElement;
  for (const id of [...CURSOR_IDS, "trigger"] as const) {
    if (elements[id] === active) {
      return id;
    }
  }
  return null;
}

/** Acts on a key; false if it does nothing here, so that the browser can use it. */
export function handleKey(target: InteractionTarget, event: KeyboardEvent): boolean {
  const handle = focusedHandle(target);
  if (handle === null) return viewKey(target, event);
  if (handle === "trigger") return triggerKey(target, event);
  if (handle === "T1" || handle === "T2") return timeKey(target, event, handle);
  return voltageKey(target, event, handle);
}

function viewKey(target: InteractionTarget, event: KeyboardEvent): boolean {
  const scale = target.timeScale();
  if (scale === null || !target.zoomEnabled()) {
    return false;
  }
  const { view } = scale;
  const span = view.tEndNs - view.tStartNs;
  const limits = target.viewLimits();
  if (event.key === "ArrowLeft" || event.key === "ArrowRight") {
    const share = event.shiftKey ? 0.5 : 0.1;
    target.changeView(panWindow(view, arrowDirection(event.key) * span * share, limits));
    return true;
  }
  if (event.key === "+" || event.key === "=" || event.key === "-") {
    const factor = event.key === "-" ? 1 / KEY_ZOOM_FACTOR : KEY_ZOOM_FACTOR;
    target.changeView(zoomWindow(view, factor, view.tStartNs + span / 2, limits));
    return true;
  }
  return false;
}

function timeKey(target: InteractionTarget, event: KeyboardEvent, id: TimeCursorId): boolean {
  const current = target.cursorValue(id);
  const scale = target.timeScale();
  if (current === null || scale === null) {
    return false;
  }
  const { tStartNs, tEndNs } = scale.view;
  const next = keyedValue(event, current, tStartNs, tEndNs, cursorKeyStep(tEndNs - tStartNs));
  if (next === null) {
    return false;
  }
  target.moveCursor(id, Math.min(Math.max(next, tStartNs), tEndNs));
  return true;
}

function voltageKey(target: InteractionTarget, event: KeyboardEvent, id: VoltageCursorId): boolean {
  const current = target.cursorValue(id);
  const lane = target.voltageLane();
  if (current === null || lane === null) {
    return false;
  }
  const step = levelKeyStep(lane.maxVolts - lane.minVolts);
  return levelKey(event, current, lane, step, (volts) => target.moveCursor(id, volts));
}

function triggerKey(target: InteractionTarget, event: KeyboardEvent): boolean {
  const marker = target.trigger();
  const lane = target.triggerLane();
  if (marker?.kind !== "analog" || marker.locked || lane === null) {
    return false;
  }
  const { levelVolts } = marker;
  // A level outside the lane, before a new range is applied: a key must not throw it back in.
  const limits = {
    minVolts: Math.min(lane.minVolts, levelVolts),
    maxVolts: Math.max(lane.maxVolts, levelVolts),
  };
  const step = levelKeyStep(lane.maxVolts - lane.minVolts);
  return levelKey(event, levelVolts, limits, step, (volts) => target.moveTriggerLevel(volts));
}

function levelKey(
  event: KeyboardEvent,
  current: number,
  { minVolts, maxVolts }: { readonly minVolts: number; readonly maxVolts: number },
  step: number,
  move: (volts: number) => void,
): boolean {
  const next = keyedValue(event, current, minVolts, maxVolts, step);
  if (next === null) {
    return false;
  }
  move(Math.min(Math.max(next, minVolts), maxVolts));
  return true;
}

function arrowDirection(key: string): -1 | 0 | 1 {
  if (key === "ArrowRight" || key === "ArrowUp") return 1;
  if (key === "ArrowLeft" || key === "ArrowDown") return -1;
  return 0;
}

/** New slider value for a key press, or null if the key does nothing. */
function keyedValue(
  event: KeyboardEvent,
  current: number,
  low: number,
  high: number,
  step: number,
): number | null {
  const direction = arrowDirection(event.key);
  if (direction !== 0) return current + direction * step * (event.shiftKey ? 10 : 1);
  if (event.key === "PageUp") return current + 10 * step;
  if (event.key === "PageDown") return current - 10 * step;
  if (event.key === "Home") return low;
  if (event.key === "End") return high;
  return null;
}
