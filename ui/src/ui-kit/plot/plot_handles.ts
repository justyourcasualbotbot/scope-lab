import { type Point, timeFlags, voltageFlags, voltagePosition } from "./draw_cursors";
import { type OverlayState, triggerPosition } from "./draw_overlay";
import { findLane, type PlotScene } from "./plot_geometry";
import type { CursorId, VoltageCursors } from "./plot_types";
import { formatTime, formatTriggerLevel, formatVolts, levelKeyStep, niceStep } from "./time_axis";

export type HandleId = CursorId | "trigger";
export const CURSOR_IDS = ["T1", "T2", "V1", "V2"] as const satisfies readonly CursorId[];

/** Size of one arrow key press; Shift multiplies it by 10. */
export function cursorKeyStep(spanNs: number): number {
  return niceStep(spanNs / 500);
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
      // Which way the slider moves.
      const vertical = id !== "T1" && id !== "T2";
      element.dataset["plotHandle"] = id;
      element.tabIndex = 0;
      element.hidden = true;
      element.setAttribute("role", "slider");
      element.setAttribute("aria-label", label);
      element.setAttribute("aria-orientation", vertical ? "vertical" : "horizontal");
      const { style } = element;
      style.position = "absolute";
      style.top = "0";
      // Around the flag only: beside it a finger scrolls, pans, and zooms. A mouse also grabs lines.
      style.width = "max(26px, var(--scope-grab-size))";
      style.height = "max(24px, var(--scope-grab-size))";
      style.outlineOffset = "-2px";
      // Without this a touch would start scrolling instead of dragging.
      style.touchAction = "none";
      style.cursor = vertical ? "ns-resize" : "ew-resize";
      if (id === "trigger") {
        style.width = "var(--scope-grab-size)";
        style.right = "0";
        style.minWidth = "24px";
      } else {
        style.left = "0";
      }
      parent.append(element);
      return element;
    };
    // Where grab areas cross, the nearest one wins: see `PlotInteraction`.
    this.elements = {
      T1: create("T1", "Cursor T1"),
      T2: create("T2", "Cursor T2"),
      V1: create("V1", "Cursor V1"),
      V2: create("V2", "Cursor V2"),
      trigger: create("trigger", "Trigger marker"),
    };
  }

  update(scene: PlotScene, state: OverlayState): void {
    const times = state.cursors === null ? null : timeFlags(scene, state.cursors);
    this.updateTime(this.elements.T1, scene, state.cursors?.t1Ns, times?.[0]);
    this.updateTime(this.elements.T2, scene, state.cursors?.t2Ns, times?.[1]);
    const levels = state.voltage === null ? null : voltageFlags(scene, state.voltage);
    this.updateLevel(this.elements.V1, scene, state.voltage, state.voltage?.v1Volts, levels?.[0]);
    this.updateLevel(this.elements.V2, scene, state.voltage, state.voltage?.v2Volts, levels?.[1]);
    this.updateTrigger(this.elements.trigger, scene, state);
  }

  private updateTime(
    element: HTMLElement,
    scene: PlotScene,
    tNs: number | undefined,
    flag: Point | undefined,
  ): void {
    if (tNs === undefined || flag === undefined || scene.view === null) {
      this.hide(element);
      return;
    }
    const { view } = scene;
    const span = view.tEndNs - view.tStartNs;
    const largest = Math.max(Math.abs(view.tStartNs), Math.abs(view.tEndNs), Math.abs(tNs));
    this.write(element, {
      transform: `translateX(calc(${flag.x.toFixed(1)}px - 50%))`,
      height: element.style.height,
      min: view.tStartNs,
      max: view.tEndNs,
      now: tNs,
      text: formatTime(tNs, cursorKeyStep(span), largest),
      disabled: false,
    });
  }

  private updateLevel(
    element: HTMLElement,
    scene: PlotScene,
    voltage: VoltageCursors | null,
    volts: number | undefined,
    flag: Point | undefined,
  ): void {
    const placed = voltage === null ? null : findLane(scene.lanes, scene.layout, voltage.channel);
    // Gone with its line, also when the flag could still be shown at the edge of the lane.
    const seen =
      voltage !== null && volts !== undefined && voltagePosition(scene, voltage, volts) !== null;
    if (!seen || placed === null || flag === undefined) {
      this.hide(element);
      return;
    }
    const { minVolts, maxVolts } = placed.lane;
    this.write(element, {
      transform: `translate(calc(${flag.x.toFixed(1)}px - 50%), calc(${flag.y.toFixed(1)}px - 50%))`,
      height: element.style.height,
      min: minVolts,
      max: maxVolts,
      now: volts,
      text: `${formatVolts(volts, levelKeyStep(maxVolts - minVolts))}, channel ${voltage.channel}`,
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
    if (y === null || marker === null || (marker.kind === "analog" && lane === undefined)) {
      this.hide(element);
      return;
    }
    const transform = `translateY(calc(${y.toFixed(1)}px - 50%))`;
    if (lane === undefined || marker.kind === "digital") {
      this.writeLabel(element, transform);
    } else {
      const { levelVolts, channel, locked } = marker;
      this.write(element, {
        transform,
        height: element.style.height,
        // The level can lie outside the lane until a new range is applied.
        min: Math.min(lane.minVolts, levelVolts),
        max: Math.max(lane.maxVolts, levelVolts),
        now: levelVolts,
        text: `${formatTriggerLevel(levelVolts, lane.maxVolts - lane.minVolts)}, channel ${channel}`,
        disabled: locked,
      });
    }
    const name = marker.note ?? "Trigger marker";
    if (element.getAttribute("aria-label") !== name) {
      element.setAttribute("aria-label", name);
      element.title = marker.note ?? "";
    }
  }

  /** The marker of a digital pin has a name, but nothing to move. */
  private writeLabel(element: HTMLElement, transform: string): void {
    if (this.written.get(element) === transform) return;
    this.written.set(element, transform);
    element.hidden = false;
    element.tabIndex = -1;
    element.setAttribute("role", "img");
    for (const name of [...element.getAttributeNames()]) {
      if (name.startsWith("aria-") && name !== "aria-label") element.removeAttribute(name);
    }
    element.style.transform = transform;
    element.style.cursor = "";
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
    if (element.tabIndex !== 0) {
      // It was the label of a digital pin.
      element.tabIndex = 0;
      element.setAttribute("role", "slider");
      element.setAttribute("aria-orientation", "vertical");
    }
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
