import { createEffect, type JSX, on } from "solid-js";

export interface SliderProps {
  readonly label: string;
  readonly value: number;
  /** The value with its unit, for screen readers. */
  readonly valueText: string;
  readonly min: number;
  readonly max: number;
  /** Of the arrow keys and the pointer; Shift and PageUp take ten. */
  readonly step: number;
  readonly disabled?: boolean;
  /** `grid` is what the value is to be rounded to. The owner keeps it in its limits. */
  readonly onMove: (value: number, grid: number) => void;
}

/** How far a finger moves before it counts as dragging or scrolling, in CSS pixels. */
const MOVED = 8;
/** An `input` that comes later than this after a touch, in ms, does not belong to it. */
const TRAILING_MS = 250;

/**
 * A range input whose steps are made here, not by the browser: it would only take values that are
 * whole steps, and the thumb would stand beside a typed one.
 */
export function Slider(props: SliderProps): JSX.Element {
  let slider: HTMLInputElement | undefined;
  const show = (): void => {
    if (slider !== undefined) slider.value = String(props.value);
  };
  // Again with new limits: the browser may have moved the thumb into the old ones.
  createEffect(on([() => props.value, () => props.min, () => props.max], show));

  function move(value: number, grid: number): void {
    props.onMove(value, grid);
    // The owner may keep the value it had, and then nothing else puts the thumb back.
    show();
  }

  /**
   * A finger moves the thumb as soon as it lands, also when it only wants to scroll the form. So
   * its value waits until it has moved sideways or lifted. A scroll cancels the pointer before,
   * but not where the form ends: there moving up or down is enough to forget the value.
   *
   * The touch is remembered after the finger has lifted: Firefox sends one more `input` then,
   * which must change nothing after a scroll or a value that was taken already.
   */
  let touch: {
    x: number;
    y: number;
    value: number | null;
    moved: "not yet" | "sideways" | "scrolls";
    /** When the finger lifted or the browser took over to scroll. */
    endedAt: number | null;
    taken: boolean;
  } | null = null;

  function onInput(value: number, at: number): void {
    // Screen readers change the value without a pointer or a key.
    if (touch !== null && touch.endedAt !== null && at - touch.endedAt > TRAILING_MS) forget();
    const done =
      touch !== null && (touch.moved === "scrolls" || (touch.endedAt !== null && touch.taken));
    if (touch === null) move(value, props.step);
    else if (done) show();
    else {
      touch.value = value;
      if (touch.moved === "sideways" || touch.endedAt !== null) take();
      else show();
    }
  }

  function take(): void {
    if (touch === null || touch.value === null) return;
    touch.taken = true;
    move(touch.value, props.step);
  }

  function onPointerMove(event: PointerEvent): void {
    if (touch === null || touch.endedAt !== null || touch.moved !== "not yet") return;
    const across = Math.abs(event.clientX - touch.x);
    const along = Math.abs(event.clientY - touch.y);
    if (across >= MOVED && across > along) {
      touch.moved = "sideways";
      take();
    } else if (along >= MOVED) touch.moved = "scrolls";
  }

  function onPointerUp(event: PointerEvent): void {
    if (touch === null) return;
    touch.endedAt = event.timeStamp;
    if (!touch.taken && touch.moved !== "scrolls") take();
  }

  /** The touch is over: what comes now is another way of moving the slider. */
  function forget(): void {
    touch = null;
  }

  function onKeyDown(event: KeyboardEvent): void {
    forget();
    const steps = {
      ArrowUp: 1,
      ArrowRight: 1,
      ArrowDown: -1,
      ArrowLeft: -1,
      PageUp: 10,
      PageDown: -10,
    };
    const count = steps[event.key as keyof typeof steps] as number | undefined;
    const target =
      event.key === "Home"
        ? props.min
        : event.key === "End"
          ? props.max
          : count && props.value + count * props.step * (event.shiftKey ? 10 : 1);
    if (target === undefined || event.ctrlKey || event.metaKey || event.altKey) return;
    event.preventDefault();
    move(target, 1e-6);
  }

  return (
    <input
      ref={slider}
      type="range"
      class="scope-slider"
      aria-label={props.label}
      aria-valuetext={props.valueText}
      disabled={props.disabled}
      min={props.min}
      max={props.max}
      step="any"
      onInput={(event) => onInput(event.currentTarget.valueAsNumber, event.timeStamp)}
      onPointerDown={(event) => {
        const { pointerType, clientX: x, clientY: y } = event;
        touch =
          pointerType === "touch"
            ? { x, y, value: null, moved: "not yet", endedAt: null, taken: false }
            : null;
      }}
      onPointerMove={onPointerMove}
      onPointerUp={onPointerUp}
      onPointerCancel={(event) => {
        if (touch !== null) {
          touch.moved = "scrolls";
          touch.endedAt = event.timeStamp;
        }
        show();
      }}
      // Comes when the browser is done with a touch that set a value, and never before it.
      onChange={() => {
        if (touch !== null && touch.endedAt !== null) forget();
      }}
      onBlur={forget}
      onKeyDown={onKeyDown}
    />
  );
}
