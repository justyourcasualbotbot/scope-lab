import type { TimeWindow } from "../../types/index";
import { CURSOR_IDS, type HandleId, type PlotHandles } from "./plot_handles";
import { focusedHandle, handleKey } from "./plot_keys";
import type { AnalogLane, CursorId, TriggerMarker, ViewLimits } from "./plot_types";
import { panWindow, pinchWindow, type TimeScale, xToTime, zoomWindow } from "./time_axis";

/** What the input code needs from the engine. Positions are CSS pixels inside the plot. */
export interface InteractionTarget {
  readonly scroller: HTMLElement;
  readonly handles: PlotHandles;
  timeScale(): TimeScale | null;
  /** Where the rows end and the time axis begins. */
  lanesBottom(): number;
  viewLimits(): ViewLimits;
  zoomEnabled(): boolean;
  /** Time in ns of T1 and T2, volts of V1 and V2; null while that pair is off. */
  cursorValue(id: CursorId): number | null;
  /** The lane of V1 and V2. */
  voltageLane(): AnalogLane | null;
  trigger(): TriggerMarker | null;
  triggerLane(): AnalogLane | null;
  /** Volts at a height, inside the lane of the trigger or of V1 and V2. */
  voltsAt(lane: AnalogLane, y: number): number | null;
  /** Height of a level, or null while it cannot be seen. */
  yAt(lane: AnalogLane, volts: number): number | null;
  /** Whether a height lies inside the lane. */
  inLane(lane: AnalogLane, y: number): boolean;
  changeView(view: TimeWindow): void;
  moveCursor(id: CursorId, value: number): void;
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
/** A mouse this close to the line of a cursor takes it. */
const LINE_REACH = 8;
const WHEEL_ZOOM_SPEED = 0.0015;
const PINCH_WHEEL_ZOOM_SPEED = 0.01;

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

  /**
   * What a press takes. A finger takes a cursor only by its flag, so that a swipe or pinch beside
   * it still moves the picture; a mouse also takes the line.
   */
  private handleAt(event: PointerEvent, x: number, y: number): HandleId | null {
    const element = (event.target as Element).closest<HTMLElement>("[data-plot-handle]");
    const id = (element?.dataset["plotHandle"] ?? null) as HandleId | null;
    if (id === null) {
      return event.pointerType === "mouse" ? this.lineAt(x, y) : null;
    }
    return id === "trigger" ? id : this.nearestFlag(event, id);
  }

  /** Grab areas of flags can overlap; the one whose middle is nearest wins. */
  private nearestFlag(event: PointerEvent, pressed: CursorId): CursorId {
    let best = pressed;
    let nearest = Infinity;
    for (const id of CURSOR_IDS) {
      const element = this.target.handles.elements[id];
      const box = element.getBoundingClientRect();
      const dx = event.clientX - (box.left + box.width / 2);
      const dy = event.clientY - (box.top + box.height / 2);
      const under = Math.abs(dx) <= box.width / 2 && Math.abs(dy) <= box.height / 2;
      if (!element.hidden && under && Math.hypot(dx, dy) < nearest) {
        best = id;
        nearest = Math.hypot(dx, dy);
      }
    }
    return best;
  }

  /** The nearest cursor whose line passes close to this place. */
  private lineAt(x: number, y: number): CursorId | null {
    let best: CursorId | null = null;
    let nearest = LINE_REACH;
    for (const id of CURSOR_IDS) {
      const distance = this.distanceTo(id, x, y);
      if (distance <= nearest) {
        best = id;
        nearest = distance;
      }
    }
    return best;
  }

  /** CSS pixels from a place to the line of a cursor, as far as that line is drawn. */
  private distanceTo(id: CursorId, x: number, y: number): number {
    const { target } = this;
    const value = target.cursorValue(id);
    const scale = target.timeScale();
    if (value === null || scale === null) {
      return Infinity;
    }
    if (id === "T1" || id === "T2") {
      const span = scale.view.tEndNs - scale.view.tStartNs;
      const position = scale.left + ((value - scale.view.tStartNs) / span) * scale.width;
      return y <= target.lanesBottom() ? Math.abs(position - x) : Infinity;
    }
    const lane = target.voltageLane();
    const position = lane === null ? null : target.yAt(lane, value);
    const beside = x >= scale.left && x <= scale.left + scale.width;
    return position === null || !beside ? Infinity : Math.abs(position - y);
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
      // Also when the first finger took a flag: two fingers mean zooming.
      if (this.pointers.size === 2 && target.zoomEnabled()) {
        this.beginGesture({ kind: "pinch" });
        target.scroller.setPointerCapture(event.pointerId);
      }
      return;
    }
    this.pressX = x;
    this.pressY = y;
    this.moved = false;
    const handle = this.handleAt(event, x, y);
    if (handle !== null) {
      this.grabHandle(handle, x, y);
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

  private grabHandle(handle: HandleId, x: number, y: number): void {
    const { target } = this;
    const marker = handle === "trigger" ? target.trigger() : null;
    // The marker of a digital pin is only a label.
    if (marker?.kind === "digital") return;
    target.handles.elements[handle].focus({ preventScroll: true });
    if (handle === "trigger") {
      if (marker?.kind === "analog" && !marker.locked) {
        this.gesture = { kind: "handle", handle, offset: 0 };
        this.updateLevelLine();
      }
      return;
    }
    const value = target.cursorValue(handle);
    const scale = target.timeScale();
    if (value === null || scale === null) {
      return;
    }
    // The cursor keeps its distance to the pointer instead of jumping under it.
    let offset = 0;
    if (handle === "T1" || handle === "T2") {
      const inView = value >= scale.view.tStartNs && value <= scale.view.tEndNs;
      offset = inView ? value - xToTime(scale, x) : 0;
    } else {
      const lane = target.voltageLane();
      const line = lane === null ? null : target.yAt(lane, value);
      offset = line === null ? 0 : line - y;
    }
    this.gesture = { kind: "handle", handle, offset };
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
      if (event.pointerType === "mouse" && this.pointers.size === 0) {
        this.hover(event);
      }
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
      } else if (gesture.handle === "T1" || gesture.handle === "T2") {
        this.moveCursorInView(gesture.handle, xToTime(scale, x) + gesture.offset);
      } else {
        this.setLevelFrom(gesture.handle, y + gesture.offset);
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

  /** Shows that a line can be taken. */
  private hover(event: PointerEvent): void {
    const { x, y } = this.position(event);
    const line = this.lineAt(x, y);
    const shape = line === "V1" || line === "V2" ? "ns-resize" : "ew-resize";
    this.target.scroller.style.cursor = line === null ? "" : shape;
  }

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
    const handle = focusedHandle(target);
    const scale = target.timeScale();
    if (handle === "trigger") {
      // A tap elsewhere is not meant for the level.
      const lane = target.triggerLane();
      if (lane !== null && target.inLane(lane, at.y)) {
        this.setTriggerFrom(at.y);
      }
    } else if (handle === "V1" || handle === "V2") {
      // A tap elsewhere is not meant for this cursor.
      const lane = target.voltageLane();
      if (lane !== null && target.inLane(lane, at.y)) {
        this.setLevelFrom(handle, at.y);
      }
    } else if (handle !== null && scale !== null) {
      this.moveCursorInView(handle, xToTime(scale, at.x));
    } else {
      target.scroller.focus({ preventScroll: true });
    }
  }

  private setTriggerFrom(y: number): void {
    const { target } = this;
    const marker = target.trigger();
    const lane = target.triggerLane();
    const level = lane === null ? null : target.voltsAt(lane, y);
    if (level !== null && marker?.kind === "analog" && !marker.locked) {
      target.moveTriggerLevel(level);
    }
  }

  private setLevelFrom(id: "V1" | "V2", y: number): void {
    const lane = this.target.voltageLane();
    const volts = lane === null ? null : this.target.voltsAt(lane, y);
    if (volts !== null) {
      this.target.moveCursor(id, volts);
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
    this.target.setLevelLine(focusedHandle(this.target) === "trigger");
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
    if (handleKey(this.target, event)) {
      event.preventDefault();
    }
  };
}
