import { type JSX, onCleanup, Show } from "solid-js";
import { ChevronIcon } from "./icons";

export interface ResizeSeamProps {
  /** `vertical`: a line from top to bottom with the panel on its right. Otherwise the panel is below. */
  readonly orientation: "vertical" | "horizontal";
  /** Name of the panel, for example `inspector`. */
  readonly panel: string;
  /** Size of the panel in pixels. */
  readonly size: number;
  readonly min: number;
  readonly max: number;
  readonly collapsed: boolean;
  readonly onResize: (size: number) => void;
  readonly onCollapsedChange: (collapsed: boolean) => void;
}

const STEP = 16;
const BIG_STEP = 64;
/** A press on the pill that moves less than this is a click. */
const CLICK_SLOP = 4;

/** The adjustable line between two panels: drag it, use the arrow keys, or press the pill. */
export function ResizeSeam(props: ResizeSeamProps): JSX.Element {
  const vertical = (): boolean => props.orientation === "vertical";
  const position = (event: PointerEvent): number => (vertical() ? event.clientX : event.clientY);
  let stopDrag: (() => void) | undefined;
  let dragged = false;
  onCleanup(() => stopDrag?.());

  function resize(size: number): void {
    props.onResize(Math.min(props.max, Math.max(props.min, size)));
  }

  /** On the line and on the pill, which covers the middle of the line. */
  function onPointerDown(event: PointerEvent & { currentTarget: HTMLElement }): void {
    dragged = false;
    if (event.button !== 0 || props.collapsed) {
      return;
    }
    event.preventDefault();
    const element = event.currentTarget;
    const { pointerId } = event;
    const start = position(event);
    const startSize = props.size;
    element.focus({ preventScroll: true });
    element.setPointerCapture(pointerId);
    const move = (next: PointerEvent): void => {
      const distance = start - position(next);
      dragged ||= Math.abs(distance) >= CLICK_SLOP;
      if (next.pointerId === pointerId && (dragged || element.role === "separator")) {
        resize(startSize + distance);
      }
    };
    stopDrag?.();
    stopDrag = () => {
      stopDrag = undefined;
      element.removeEventListener("pointermove", move);
      element.removeEventListener("lostpointercapture", end);
    };
    const end = (): void => stopDrag?.();
    element.addEventListener("pointermove", move);
    element.addEventListener("lostpointercapture", end);
  }

  function onKeyDown(event: KeyboardEvent): void {
    const grow = vertical() ? "ArrowLeft" : "ArrowUp";
    const shrink = vertical() ? "ArrowRight" : "ArrowDown";
    const step = event.shiftKey ? BIG_STEP : STEP;
    if (event.key === "Enter") {
      props.onCollapsedChange(!props.collapsed);
    } else if (props.collapsed) {
      return;
    } else if (event.key === grow) {
      resize(props.size + step);
    } else if (event.key === shrink) {
      resize(props.size - step);
    } else if (event.key === "Home") {
      resize(props.min);
    } else if (event.key === "End") {
      resize(props.max);
    } else {
      return;
    }
    event.preventDefault();
  }

  return (
    <div class="scope-seam" data-orientation={props.orientation} data-collapsed={props.collapsed}>
      {/* biome-ignore lint/a11y/useSemanticElements: an <hr> cannot be moved. */}
      <div
        role="separator"
        tabindex="0"
        class="scope-seam-handle"
        aria-label={`Resize ${props.panel}`}
        aria-orientation={props.orientation}
        aria-valuenow={props.collapsed ? 0 : Math.round(props.size)}
        aria-valuemin={props.collapsed ? 0 : Math.round(props.min)}
        aria-valuemax={Math.round(props.max)}
        aria-valuetext={props.collapsed ? "hidden" : `${Math.round(props.size)} pixels`}
        onPointerDown={onPointerDown}
        onKeyDown={onKeyDown}
      />
      <Show when={!props.collapsed}>
        <span class="scope-seam-dots" />
      </Show>
      <button
        type="button"
        class="scope-seam-pill"
        aria-label={`${props.collapsed ? "Show" : "Hide"} ${props.panel}`}
        aria-expanded={!props.collapsed}
        onPointerDown={onPointerDown}
        onClick={(event) => {
          // `detail` is 0 for the keyboard, which never drags.
          if (!dragged || event.detail === 0) {
            props.onCollapsedChange(!props.collapsed);
          }
        }}
      >
        <ChevronIcon
          direction={
            vertical() ? (props.collapsed ? "left" : "right") : props.collapsed ? "up" : "down"
          }
        />
      </button>
    </div>
  );
}
