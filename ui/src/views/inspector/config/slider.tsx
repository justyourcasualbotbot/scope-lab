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
   */
  let landed: { x: number; y: number; value: number | null; scrolls: boolean } | null = null;

  function onInput(value: number): void {
    if (landed === null) move(value, props.step);
    else {
      if (!landed.scrolls) landed.value = value;
      show();
    }
  }

  function take(): void {
    const value = landed?.value ?? null;
    landed = null;
    if (value !== null) move(value, props.step);
  }

  function onPointerMove(event: PointerEvent): void {
    if (landed === null || landed.scrolls) return;
    const across = Math.abs(event.clientX - landed.x);
    const along = Math.abs(event.clientY - landed.y);
    if (across >= MOVED && across > along) take();
    else if (along >= MOVED) landed = { ...landed, value: null, scrolls: true };
  }

  function onKeyDown(event: KeyboardEvent): void {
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
      onInput={(event) => onInput(event.currentTarget.valueAsNumber)}
      onPointerDown={(event) => {
        const { pointerType, clientX: x, clientY: y } = event;
        landed = pointerType === "touch" ? { x, y, value: null, scrolls: false } : null;
      }}
      onPointerMove={onPointerMove}
      onPointerUp={take}
      onPointerCancel={() => {
        landed = null;
        show();
      }}
      onKeyDown={onKeyDown}
    />
  );
}
