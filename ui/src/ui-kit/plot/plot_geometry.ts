import type { TimeWindow } from "../../types/index";
import type { CanvasTokens } from "../canvas_tokens";
import type { VerticalMapping } from "./columns";
import type { LaneBox, PlotLayout } from "./lane_layout";
import type { AgentWindow, AnalogChannelId, AnalogLane, PlotLanes } from "./plot_types";
import type { TimeScale } from "./time_axis";

/** Everything the layers share. Except for analog lines, canvas code works in whole device pixels only. */
export interface PlotScene {
  readonly layout: PlotLayout;
  readonly lanes: PlotLanes;
  readonly tokens: CanvasTokens;
  /** Device pixels per CSS pixel. Can be fractional, for example 1.25. */
  readonly scale: number;
  readonly deviceWidth: number;
  readonly deviceHeight: number;
  readonly font: string;
  /** Width of one character of `font` in device pixels; the font is monospaced. */
  readonly charWidth: number;
  readonly scrollTop: number;
  readonly view: TimeWindow | null;
  readonly agentWindow: AgentWindow | null;
}

export const FONT_SIZE = 11;
/** Areas where a digital pin toggles are filled this strongly, between its two level lines. */
export const TOGGLE_FILL_ALPHA = 0.35;

export function toDevice(scene: PlotScene, css: number): number {
  return Math.round(css * scene.scale);
}

/** Width of thin lines: a whole number of device pixels, never thinner than 1 CSS pixel. */
export function lineWidth(scene: PlotScene, css = 1): number {
  return Math.max(1, Math.ceil(css * scene.scale - 0.01));
}

export function deviceTimeScale(scene: PlotScene, view: TimeWindow): TimeScale {
  const left = toDevice(scene, scene.layout.plotLeft);
  return { view, left, width: toDevice(scene, scene.layout.plotRight) - left };
}

/** Top edge of the scrolled content on the canvas, in CSS pixels. */
export function contentTop(scene: PlotScene): number {
  return scene.layout.lanesTop - scene.scrollTop;
}

export function isLaneVisible(scene: PlotScene, box: LaneBox): boolean {
  const top = contentTop(scene) + box.top;
  return top + box.height > scene.layout.lanesTop && top < scene.layout.lanesBottom;
}

/** Maps volts to the top edge of a line of `thickness` device pixels inside the lane. */
export function voltsToY(
  scene: PlotScene,
  lane: AnalogLane,
  box: LaneBox,
  thickness: number,
): VerticalMapping {
  const origin = contentTop(scene);
  const top = toDevice(scene, origin + box.signalTop);
  const bottom = Math.max(top, toDevice(scene, origin + box.signalBottom) - thickness);
  const scale = -(bottom - top) / (lane.maxVolts - lane.minVolts);
  return { scale, offset: top - lane.maxVolts * scale, top, bottom };
}

export interface PlacedLane {
  readonly lane: AnalogLane;
  readonly box: LaneBox;
}

/** The lane of a channel, or null if it is not shown. */
export function findLane(
  lanes: PlotLanes,
  layout: PlotLayout,
  channel: AnalogChannelId,
): PlacedLane | null {
  const index = lanes.analog.findIndex((lane) => lane.channel === channel);
  const lane = lanes.analog[index];
  const box = layout.analog[index];
  return lane === undefined || box === undefined ? null : { lane, box };
}

/** Height of a level inside its lane, in CSS pixels from the top of the plot. */
export function levelY(scene: PlotScene, { lane, box }: PlacedLane, volts: number): number {
  const y = voltsToY(scene, lane, box, 1);
  return Math.min(y.bottom, Math.max(y.top, volts * y.scale + y.offset)) / scene.scale;
}

/** `levelY`, or null while the lane or this level is scrolled out of sight. */
export function shownLevelY(scene: PlotScene, placed: PlacedLane, volts: number): number | null {
  if (!isLaneVisible(scene, placed.box)) {
    return null;
  }
  const y = levelY(scene, placed, volts);
  return y >= scene.layout.lanesTop && y <= scene.layout.lanesBottom ? y : null;
}

/** The level at a height given in CSS pixels, limited to the range of the lane. */
export function levelAt(scene: PlotScene, { lane, box }: PlacedLane, y: number): number {
  const mapping = voltsToY(scene, lane, box, 1);
  const volts = (toDevice(scene, y) - mapping.offset) / mapping.scale;
  return Math.min(Math.max(volts, lane.minVolts), lane.maxVolts);
}

/**
 * Clears the whole canvas, including its unused part. Firefox then drops the old picture instead
 * of copying it first, which would take longer than drawing.
 */
export function clearLayer(ctx: CanvasRenderingContext2D): void {
  ctx.clearRect(0, 0, ctx.canvas.width, ctx.canvas.height);
}

/** Limits drawing to the scrolling part. The caller restores the context. */
export function clipToLanes(ctx: CanvasRenderingContext2D, scene: PlotScene): void {
  const top = toDevice(scene, scene.layout.lanesTop);
  ctx.beginPath();
  ctx.rect(0, top, scene.deviceWidth, toDevice(scene, scene.layout.lanesBottom) - top);
  ctx.clip();
}
