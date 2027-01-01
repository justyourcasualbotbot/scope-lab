import { drawTimeCursors, drawVoltageCursors } from "./draw_cursors";
import {
  clearLayer,
  contentTop,
  findLane,
  isLaneVisible,
  levelY,
  lineWidth,
  type PlotScene,
  toDevice,
} from "./plot_geometry";
import type { PlotCursors, TriggerMarker, VoltageCursors } from "./plot_types";
import { formatTriggerLevel } from "./time_axis";

export interface OverlayState {
  readonly cursors: PlotCursors | null;
  readonly voltage: VoltageCursors | null;
  readonly trigger: TriggerMarker | null;
  /** Draws a line at the trigger level across the lane while the level is being changed. */
  readonly showTriggerLevel: boolean;
}

/** Middle of the marker in CSS pixels, or null while its lane is hidden or scrolled away. */
export function triggerPosition(scene: PlotScene, trigger: TriggerMarker): number | null {
  const { layout, lanes } = scene;
  const inside = (y: number): number | null =>
    y >= layout.lanesTop && y <= layout.lanesBottom ? y : null;
  if (trigger.kind === "digital") {
    const box = layout.digital[lanes.digital.findIndex((row) => row.bit === trigger.bit)];
    return box === undefined ? null : inside(contentTop(scene) + box.top + box.height / 2);
  }
  const placed = findLane(lanes, layout, trigger.channel);
  if (placed === null || !isLaneVisible(scene, placed.box)) {
    return null;
  }
  return inside(levelY(scene, placed, trigger.levelVolts));
}

export function drawOverlay(
  ctx: CanvasRenderingContext2D,
  scene: PlotScene,
  state: OverlayState,
): void {
  clearLayer(ctx);
  ctx.font = scene.font;
  ctx.textAlign = "center";
  ctx.textBaseline = "middle";
  if (state.trigger !== null) {
    drawTrigger(ctx, scene, state.trigger, state.showTriggerLevel);
  }
  if (state.voltage !== null) {
    drawVoltageCursors(ctx, scene, state.voltage);
  }
  if (state.cursors !== null && scene.view !== null) {
    drawTimeCursors(ctx, scene, state.cursors);
  }
  // Last, on its own background, so that no cursor line crosses the digits.
  const { trigger } = state;
  if (trigger?.kind === "analog" && (state.showTriggerLevel || trigger.unsaved)) {
    drawLevelText(ctx, scene, trigger);
  }
}

function drawTrigger(
  ctx: CanvasRenderingContext2D,
  scene: PlotScene,
  trigger: TriggerMarker,
  showLevel: boolean,
): void {
  const position = triggerPosition(scene, trigger);
  if (position === null) {
    return;
  }
  const { layout, tokens } = scene;
  const y = toDevice(scene, position);
  const right = scene.deviceWidth;
  const tip = toDevice(scene, layout.plotRight);
  const half = toDevice(scene, 8);
  const shoulder = tip + toDevice(scene, 6);
  ctx.fillStyle = trigger.kind === "analog" ? tokens.channels[trigger.channel] : tokens.digital;
  ctx.beginPath();
  ctx.moveTo(tip, y);
  ctx.lineTo(shoulder, y - half);
  ctx.lineTo(right, y - half);
  ctx.lineTo(right, y + half);
  ctx.lineTo(shoulder, y + half);
  ctx.closePath();
  ctx.fill();
  // A digital pin has no level to show.
  if (trigger.kind === "analog" && (showLevel || trigger.unsaved)) {
    drawLevelLine(ctx, scene, y, tip);
  }
  ctx.fillStyle = tokens.cursorText;
  ctx.fillText("T", (shoulder + right) >> 1, y + 1);
}

/** A dashed line across the lane at the level. */
function drawLevelLine(
  ctx: CanvasRenderingContext2D,
  scene: PlotScene,
  y: number,
  tip: number,
): void {
  const { layout } = scene;
  const line = lineWidth(scene);
  const step = toDevice(scene, 6);
  for (let x = toDevice(scene, layout.plotLeft); x < tip; x += step) {
    ctx.fillRect(x, y, Math.min(step >> 1, tip - x), line);
  }
}

/** The voltage of the level, left of the marker. */
function drawLevelText(
  ctx: CanvasRenderingContext2D,
  scene: PlotScene,
  trigger: TriggerMarker & { readonly kind: "analog" },
): void {
  const position = triggerPosition(scene, trigger);
  if (position === null) {
    return;
  }
  const { layout, tokens } = scene;
  const y = toDevice(scene, position);
  const tip = toDevice(scene, layout.plotRight);
  const lane = findLane(scene.lanes, layout, trigger.channel)?.lane;
  if (lane === undefined) {
    return;
  }
  const text = formatTriggerLevel(trigger.levelVolts, lane.maxVolts - lane.minVolts);
  const width = Math.ceil(text.length * scene.charWidth) + toDevice(scene, 8);
  const height = toDevice(scene, 15);
  // Above the line, or below it at the top of the plot; never outside the rows.
  const top = toDevice(scene, layout.lanesTop);
  const above = y - height - toDevice(scene, 2);
  const boxTop = Math.min(
    toDevice(scene, layout.lanesBottom) - height,
    above >= top ? above : y + toDevice(scene, 3),
  );
  const left = tip - width - toDevice(scene, 2);
  ctx.fillStyle = tokens.background;
  ctx.fillRect(left, boxTop, width, height);
  ctx.fillStyle = tokens.channels[trigger.channel];
  ctx.fillText(text, left + (width >> 1), boxTop + (height >> 1) + 1);
}
