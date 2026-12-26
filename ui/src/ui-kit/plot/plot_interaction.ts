import type { TimeWindow } from "../../types/index";
import { cursorKeyStep, type HandleId, levelKeyStep, type PlotHandles } from "./plot_handles";
import type { AnalogLane, PlotCursors, TriggerMarker, ViewLimits } from "./plot_types";
import { panWindow, pinchWindow, type TimeScale, xToTime, zoomWindow } from "./time_axis";

/** What the input code needs from the engine. Positions are CSS pixels inside the plot. */
export interface InteractionTarget {
  readonly scroller: HTMLElement;
  readonly handles: PlotHandles;
  timeScale(): TimeScale | null;
  viewLimits(): ViewLimits;
  zoomEnabled(): boolean;
  cursors(): PlotCursors | null;
  trigger(): TriggerMarker | null;
  triggerLane(): AnalogLane | null;
  /** Volts at a height, for the lane of the trigger channel. */
  triggerLevelAt(y: number): number | null;
  changeView(view: TimeWindow): void;
  moveCursor(id: "T1" | "T2", tNs: number): void;
  moveTriggerLevel(volts: number): void;
  setLevelLine(visible: boolean): void;
}

interface Pointer {
  x: number;
  y: number;
  /** Time under the pointer when the current gesture began. */
  tNs: number;
}

type Gesture =
  | { readonly kind: "idle" }
  | { readonly kind: "handle"; readonly handle: HandleId; readonly offset: number }
  | { readonly kind: "pan"; lastY: number }
  | { readonly kind: "pinch" };

const IDLE: Gesture = { kind: "idle" };
/** A press that moves less than this is a tap. */
const TAP_DISTANCE = 6;
const WHEEL_ZOOM_SPEED = 0.0015;
const PINCH_WHEEL_ZOOM_SPEED = 0.01;
const KEY_ZOOM_FACTOR = 0.8;

/** Turns pointer, wheel, and keyboard input into view, cursor, and trigger changes. */
export class PlotInteraction {
  private readonly pointers = new Map<number, Pointer>();
  private readonly abort = new AbortController();
  private gesture: Gesture = IDLE;
  private pressX = 0;
  private pressY = 0;
  private moved = false;

  constructor(private readonly target: InteractionTarget) {
    const { scroller } = target;
    const { signal } = this.abort;
    scroller.addEventListener("pointerdown", this.onPointerDown, { signal });
    scroller.addEventListener("pointermove", this.onPointerMove, { signal });
    scroller.addEventListener("pointerup", this.onPointerEnd, { signal });
    scroller.addEventListener("pointercancel", this.onPointerEnd, { signal });
    scroller.addEventListener("mousedown", this.keepFocus, { signal });
    scroller.addEventListener("wheel", this.onWheel, { signal, passive: false });
    scroller.addEventListener("keydown", this.onKeyDown, { signal });
    for (const type of ["focusin", "focusout"] as const) {
      scroller.addEventListener(type, this.updateLevelLine, { signal });
    }
  }

  dispose(): void {
    this.abort.abort();
  }

  private position(event: MouseEvent): { x: number; y: number } {
    const box = this.target.scroller.getBoundingClientRect();
    return { x: event.clientX - box.left, y: event.clientY - box.top };
  }

  /** The handle under the pointer. Where grab areas overlap, the nearer cursor wins. */
  private handleAt(event: PointerEvent, x: number): HandleId | null {
    const element = (event.target as Element).closest<HTMLElement>("[data-plot-handle]");
    const id = (element?.dataset["plotHandle"] ?? null) as HandleId | null;
    const cursors = this.target.cursors();
    const scale = this.target.timeScale();
    if (id === null || id === "trigger" || cursors === null || scale === null) {
      return id;
    }
    const span = scale.view.tEndNs - scale.view.tStartNs;
    const distance = (tNs: number): number => {
      const position = scale.left + ((tNs - scale.view.tStartNs) / span) * scale.width;
      return Math.abs(Math.min(Math.max(position, scale.left), scale.left + scale.width) - x);
    };
    const other = id === "T1" ? "T2" : "T1";
    const [own, others] =
      id === "T1"
        ? [distance(cursors.t1Ns), distance(cursors.t2Ns)]
        : [distance(cursors.t2Ns), distance(cursors.t1Ns)];
    return others < own ? other : id;
  }

  private readonly onPointerDown = (event: PointerEvent): void => {
    if (event.pointerType === "mouse" && event.button !== 0) {
      return;
    }
    const { target } = this;
    const { x, y } = this.position(event);
    // A press on the scroll bar must keep scrolling.
    if (x >= target.scroller.clientWidth) {
      return;
    }
    const scale = target.timeScale();
    this.pointers.set(event.pointerId, { x, y, tNs: scale === null ? 0 : xToTime(scale, x) });

    if (this.pointers.size > 1) {
      if (this.pointers.size === 2 && this.gesture.kind !== "handle" && target.zoomEnabled()) {
        this.beginGesture({ kind: "pinch" });
        target.scroller.setPointerCapture(event.pointerId);
      }
      return;
    }
    this.pressX = x;
    this.pressY = y;
    this.moved = false;
    const handle = this.handleAt(event, x);
    if (handle !== null) {
      this.grabHandle(handle, x);
      target.scroller.setPointerCapture(event.pointerId);
    } else if (event.pointerType === "mouse") {
      this.beginGesture({ kind: "pan", lastY: y });
      target.scroller.setPointerCapture(event.pointerId);
    } else {
      this.beginGesture({ kind: "pan", lastY: y });
    }
  };

  /** The browser would move the focus on press, but a focused handle waits for a tap. */
  private readonly keepFocus = (event: MouseEvent): void => {
    if (this.position(event).x < this.target.scroller.clientWidth) {
      event.preventDefault();
    }
  };

  private grabHandle(handle: HandleId, x: number): void {
    const { target } = this;
    target.handles.elements[handle].focus({ preventScroll: true });
    if (handle === "trigger") {
      const marker = target.trigger();
      if (marker?.kind === "analog" && !marker.locked) {
        this.gesture = { kind: "handle", handle, offset: 0 };
        this.updateLevelLine();
      }
      return;
    }
    const cursors = target.cursors();
    const scale = target.timeScale();
    if (cursors !== null && scale !== null) {
      const tNs = handle === "T1" ? cursors.t1Ns : cursors.t2Ns;
      const inView = tNs >= scale.view.tStartNs && tNs <= scale.view.tEndNs;
      // The cursor keeps its distance to the pointer instead of jumping under it.
      this.gesture = { kind: "handle", handle, offset: inView ? tNs - xToTime(scale, x) : 0 };
    }
  }

  private beginGesture(gesture: Gesture): void {
    this.gesture = gesture;
    const scale = this.target.timeScale();
    if (scale !== null) {
      for (const pointer of this.pointers.values()) {
        pointer.tNs = xToTime(scale, pointer.x);
      }
    }
  }

  private readonly onPointerMove = (event: PointerEvent): void => {
    const pointer = this.pointers.get(event.pointerId);
    if (pointer === undefined) {
      return;
    }
    const { target, gesture } = this;
    const { x, y } = this.position(event);
    pointer.x = x;
    pointer.y = y;
    if (!this.moved && Math.hypot(x - this.pressX, y - this.pressY) < TAP_DISTANCE) {
      return;
    }
    this.moved = true;
    const scale = target.timeScale();
    if (scale === null) {
      return;
    }
    if (gesture.kind === "handle") {
      if (gesture.handle === "trigger") {
        this.setTriggerFrom(y);
      } else {
        this.moveCursorInView(gesture.handle, xToTime(scale, x) + gesture.offset);
      }
    } else if (gesture.kind === "pan") {
      if (event.pointerType === "mouse") {
        // Touch scrolls natively (touch-action: pan-y).
        target.scroller.scrollTop -= y - gesture.lastY;
        gesture.lastY = y;
      }
      if (target.zoomEnabled()) {
        const deltaNs = pointer.tNs - xToTime(scale, x);
        target.changeView(panWindow(scale.view, deltaNs, target.viewLimits()));
      }
    } else if (gesture.kind === "pinch") {
      const [a, b] = this.pointers.values();
      if (a !== undefined && b !== undefined) {
        const [left, right] = a.tNs <= b.tNs ? [a, b] : [b, a];
        target.changeView(pinchWindow(scale, left, right, target.viewLimits()));
      }
    }
  };

  private readonly onPointerEnd = (event: PointerEvent): void => {
    const pointer = this.pointers.get(event.pointerId);
    if (pointer === undefined) {
      return;
    }
    this.pointers.delete(event.pointerId);
    const wasTap = event.type === "pointerup" && !this.moved && this.gesture.kind === "pan";
    if (this.pointers.size === 0) {
      this.gesture = IDLE;
      this.updateLevelLine();
    } else if (this.gesture.kind === "pinch") {
      const [rest] = this.pointers.values();
      this.beginGesture({ kind: "pan", lastY: rest?.y ?? 0 });
    }
    if (wasTap) {
      this.placeFocusedHandle(pointer);
    }
  };

  /** Alternative to dragging: tap a handle, then tap where it should go. */
  private placeFocusedHandle(at: Pointer): void {
    const { target } = this;
    const handle = this.focusedHandle();
    const scale = target.timeScale();
    if (handle === "trigger") {
      this.setTriggerFrom(at.y);
    } else if (handle !== null && scale !== null) {
      this.moveCursorInView(handle, xToTime(scale, at.x));
    } else {
      target.scroller.focus({ preventScroll: true });
    }
  }

  private focusedHandle(): HandleId | null {
    const { elements } = this.target.handles;
    const active = this.target.scroller.ownerDocument.activeElement;
    for (const id of ["T1", "T2", "trigger"] as const) {
      if (elements[id] === active) {
        return id;
      }
    }
    return null;
  }

  private setTriggerFrom(y: number): void {
    const marker = this.target.trigger();
    const level = this.target.triggerLevelAt(y);
    if (level !== null && marker?.kind === "analog" && !marker.locked) {
      this.target.moveTriggerLevel(level);
    }
  }

  private moveCursorInView(id: "T1" | "T2", tNs: number): void {
    const scale = this.target.timeScale();
    if (scale !== null) {
      const { tStartNs, tEndNs } = scale.view;
      this.target.moveCursor(id, Math.min(Math.max(tNs, tStartNs), tEndNs));
    }
  }

  private readonly updateLevelLine = (): void => {
    this.target.setLevelLine(this.focusedHandle() === "trigger");
  };

  private readonly onWheel = (event: WheelEvent): void => {
    const { target } = this;
    const scale = target.timeScale();
    if (scale === null || !target.zoomEnabled()) {
      return;
    }
    event.preventDefault();
    // Lines and pages (Firefox, some mice) in pixels.
    const unit = event.deltaMode === 1 ? 16 : event.deltaMode === 2 ? 400 : 1;
    const dx = event.deltaX * unit;
    const dy = event.deltaY * unit;
    if (event.shiftKey) {
      // The wheel zooms, so Shift+wheel is what scrolls many channels.
      target.scroller.scrollTop += dy === 0 ? dx : dy;
    } else if (Math.abs(dx) > Math.abs(dy)) {
      const nsPerPx = (scale.view.tEndNs - scale.view.tStartNs) / scale.width;
      target.changeView(panWindow(scale.view, dx * nsPerPx, target.viewLimits()));
    } else {
      // Trackpad pinches arrive as Ctrl+wheel with small deltas.
      const speed = event.ctrlKey ? PINCH_WHEEL_ZOOM_SPEED : WHEEL_ZOOM_SPEED;
      const anchor = xToTime(scale, this.position(event).x);
      const factor = Math.exp(Math.min(Math.max(dy * speed, -1), 1));
      target.changeView(zoomWindow(scale.view, factor, anchor, target.viewLimits()));
    }
  };

  private readonly onKeyDown = (event: KeyboardEvent): void => {
    if (event.ctrlKey || event.metaKey || event.altKey) {
      return;
    }
    const handle = this.focusedHandle();
    const handled =
      handle === null
        ? this.viewKey(event)
        : handle === "trigger"
          ? this.triggerKey(event)
          : this.cursorKey(event, handle);
    if (handled) {
      event.preventDefault();
    }
  };

  private viewKey(event: KeyboardEvent): boolean {
    const { target } = this;
    const scale = target.timeScale();
    if (scale === null || !target.zoomEnabled()) {
      return false;
    }
    const { view } = scale;
    const span = view.tEndNs - view.tStartNs;
    const limits = target.viewLimits();
    const direction = arrowDirection(event.key);
    if (event.key === "ArrowLeft" || event.key === "ArrowRight") {
      target.changeView(panWindow(view, direction * span * (event.shiftKey ? 0.5 : 0.1), limits));
      return true;
    }
    if (event.key === "+" || event.key === "=" || event.key === "-") {
      const factor = event.key === "-" ? 1 / KEY_ZOOM_FACTOR : KEY_ZOOM_FACTOR;
      target.changeView(zoomWindow(view, factor, view.tStartNs + span / 2, limits));
      return true;
    }
    return false;
  }

  private cursorKey(event: KeyboardEvent, id: "T1" | "T2"): boolean {
    const cursors = this.target.cursors();
    const scale = this.target.timeScale();
    if (cursors === null || scale === null) {
      return false;
    }
    const { tStartNs, tEndNs } = scale.view;
    const current = id === "T1" ? cursors.t1Ns : cursors.t2Ns;
    const next = keyedValue(event, current, tStartNs, tEndNs, cursorKeyStep(tEndNs - tStartNs));
    if (next === null) {
      return false;
    }
    this.moveCursorInView(id, next);
    return true;
  }

  private triggerKey(event: KeyboardEvent): boolean {
    const marker = this.target.trigger();
    const lane = this.target.triggerLane();
    if (marker?.kind !== "analog" || marker.locked || lane === null) {
      return false;
    }
    const { minVolts, maxVolts } = lane;
    const step = levelKeyStep(maxVolts - minVolts);
    const next = keyedValue(event, marker.levelVolts, minVolts, maxVolts, step);
    if (next === null) {
      return false;
    }
    this.target.moveTriggerLevel(Math.min(Math.max(next, minVolts), maxVolts));
    return true;
  }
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
