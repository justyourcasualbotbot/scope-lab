import { cursorPosition, type OverlayState, triggerPosition } from "./draw_overlay";
import type { PlotScene } from "./plot_geometry";
import { formatTime, niceStep } from "./time_axis";

export type HandleId = "T1" | "T2" | "trigger";

/** Size of one arrow key press; Shift multiplies it by 10. */
export function cursorKeyStep(spanNs: number): number {
  return niceStep(spanNs / 500);
}

export function levelKeyStep(spanVolts: number): number {
  return niceStep(spanVolts / 200);
}

export function formatVolts(volts: number, stepVolts: number): string {
  const decimals = Math.min(9, Math.max(0, -Math.floor(Math.log10(stepVolts) + 1e-9)));
  const text = Math.abs(volts).toFixed(decimals);
  return `${volts < 0 && Number(text) !== 0 ? "−" : ""}${text} V`;
}

/**
 * Invisible focusable sliders on top of the drawn cursors and trigger marker. They are the grab
 * areas for pointers, and give keyboards and screen readers names and values.
 */
export class PlotHandles {
  readonly elements: Readonly<Record<HandleId, HTMLElement>>;
  /** Last written attributes, so that nothing is written to the DOM without a change. */
  private readonly written = new Map<HTMLElement, string>();

  constructor(parent: HTMLElement) {
    const document = parent.ownerDocument;
    const create = (id: HandleId, label: string): HTMLElement => {
      const element = document.createElement("div");
      const vertical = id === "trigger";
      element.dataset["plotHandle"] = id;
      element.tabIndex = 0;
      element.hidden = true;
      element.setAttribute("role", "slider");
      element.setAttribute("aria-label", label);
      element.setAttribute("aria-orientation", vertical ? "vertical" : "horizontal");
      const { style } = element;
      style.position = "absolute";
      style.top = "0";
      style.width = "var(--scope-grab-size)";
      style.height = vertical ? "max(24px, var(--scope-grab-size))" : "0";
      style.outlineOffset = "-2px";
      // Without this a touch would start scrolling instead of dragging.
      style.touchAction = "none";
      style.cursor = vertical ? "ns-resize" : "ew-resize";
      if (vertical) {
        style.right = "0";
        style.minWidth = "24px";
      } else {
        style.left = "0";
      }
      parent.append(element);
      return element;
    };
    this.elements = {
      T1: create("T1", "Cursor T1"),
      T2: create("T2", "Cursor T2"),
      trigger: create("trigger", "Trigger level"),
    };
  }

  update(scene: PlotScene, state: OverlayState): void {
    const { T1, T2, trigger } = this.elements;
    this.updateCursor(T1, scene, state.cursors?.t1Ns ?? null);
    this.updateCursor(T2, scene, state.cursors?.t2Ns ?? null);
    this.updateTrigger(trigger, scene, state);
  }

  private updateCursor(element: HTMLElement, scene: PlotScene, tNs: number | null): void {
    if (tNs === null || scene.view === null) {
      this.hide(element);
      return;
    }
    const { view, layout } = scene;
    const span = view.tEndNs - view.tStartNs;
    const largest = Math.max(Math.abs(view.tStartNs), Math.abs(view.tEndNs), Math.abs(tNs));
    const { x } = cursorPosition(scene, tNs);
    this.write(element, {
      transform: `translateX(calc(${x.toFixed(1)}px - 50%))`,
      height: `${layout.lanesBottom}px`,
      min: view.tStartNs,
      max: view.tEndNs,
      now: tNs,
      text: formatTime(tNs, cursorKeyStep(span), largest),
      disabled: false,
    });
  }

  private updateTrigger(element: HTMLElement, scene: PlotScene, state: OverlayState): void {
    const marker = state.trigger;
    const y = marker === null ? null : triggerPosition(scene, marker);
    const lane =
      marker?.kind === "analog"
        ? scene.lanes.analog.find((candidate) => candidate.channel === marker.channel)
        : undefined;
    if (y === null || marker?.kind !== "analog" || lane === undefined) {
      this.hide(element);
      return;
    }
    this.write(element, {
      transform: `translateY(calc(${y.toFixed(1)}px - 50%))`,
      height: element.style.height,
      min: lane.minVolts,
      max: lane.maxVolts,
      now: marker.levelVolts,
      text: `${formatVolts(marker.levelVolts, levelKeyStep(lane.maxVolts - lane.minVolts))}, channel ${marker.channel}`,
      disabled: marker.locked,
    });
  }

  private hide(element: HTMLElement): void {
    if (!element.hidden) {
      element.hidden = true;
      this.written.delete(element);
    }
  }

  private write(
    element: HTMLElement,
    next: {
      readonly transform: string;
      readonly height: string;
      readonly min: number;
      readonly max: number;
      readonly now: number;
      readonly text: string;
      readonly disabled: boolean;
    },
  ): void {
    const key = `${next.transform}|${next.height}|${next.min}|${next.max}|${next.now}|${next.disabled}|${next.text}`;
    if (this.written.get(element) === key) {
      return;
    }
    this.written.set(element, key);
    element.hidden = false;
    element.style.transform = next.transform;
    element.style.height = next.height;
    element.setAttribute("aria-valuemin", String(next.min));
    element.setAttribute("aria-valuemax", String(next.max));
    element.setAttribute("aria-valuenow", String(next.now));
    element.setAttribute("aria-valuetext", next.text);
    element.setAttribute("aria-disabled", String(next.disabled));
    if (element.dataset["plotHandle"] === "trigger") {
      element.style.cursor = next.disabled ? "not-allowed" : "ns-resize";
    }
  }
}
