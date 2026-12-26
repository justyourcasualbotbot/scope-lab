import {
  clearLayer,
  contentTop,
  deviceTimeScale,
  isLaneVisible,
  lineWidth,
  type PlotScene,
  toDevice,
  voltsToY,
} from "./plot_geometry";
import type { PlotCursors, TriggerMarker } from "./plot_types";
import { timeToX } from "./time_axis";

export interface OverlayState {
  readonly cursors: PlotCursors | null;
  readonly trigger: TriggerMarker | null;
  /** Draws a line at the trigger level across the lane while the level is being changed. */
  readonly showTriggerLevel: boolean;
}

const FLAG_WIDTH = 26;
const FLAG_HEIGHT = 18;
const FLAG_TOP = 3;
const DASH = 5;
const DASH_GAP = 4;

/** Horizontal place of a cursor in CSS pixels. Outside the view its flag stays at the edge. */
export function cursorPosition(
  scene: PlotScene,
  tNs: number,
): { readonly x: number; readonly side: -1 | 0 | 1 } {
  const { plotLeft, plotRight } = scene.layout;
  if (scene.view === null) {
    return { x: plotLeft, side: -1 };
  }
  const x = timeToX({ view: scene.view, left: plotLeft, width: plotRight - plotLeft }, tNs);
  if (x < plotLeft - 0.5) return { x: plotLeft, side: -1 };
  if (x > plotRight + 0.5) return { x: plotRight, side: 1 };
  return { x, side: 0 };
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
  const index = lanes.analog.findIndex((lane) => lane.channel === trigger.channel);
  const lane = lanes.analog[index];
  const box = layout.analog[index];
  if (lane === undefined || box === undefined || !isLaneVisible(scene, box)) {
    return null;
  }
  const y = voltsToY(scene, lane, box, 1);
  const deviceY = trigger.levelVolts * y.scale + y.offset;
  return inside(Math.min(y.bottom, Math.max(y.top, deviceY)) / scene.scale);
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
  if (state.cursors !== null && scene.view !== null) {
    drawCursors(ctx, scene, state.cursors);
  }
}

function drawCursors(ctx: CanvasRenderingContext2D, scene: PlotScene, cursors: PlotCursors): void {
  const first = cursorPosition(scene, cursors.t1Ns);
  const second = cursorPosition(scene, cursors.t2Ns);
  // Flags that would overlap move apart; their lines stay where they are.
  const overlap = FLAG_WIDTH + 2 - Math.abs(second.x - first.x);
  let shift = 0;
  if (overlap > 0) {
    shift = second.x >= first.x ? overlap / 2 : -overlap / 2;
  }
  drawCursor(ctx, scene, "T1", cursors.t1Ns, first, first.x - shift);
  drawCursor(ctx, scene, "T2", cursors.t2Ns, second, second.x + shift);
}

function drawCursor(
  ctx: CanvasRenderingContext2D,
  scene: PlotScene,
  name: string,
  tNs: number,
  place: { readonly x: number; readonly side: -1 | 0 | 1 },
  flagCentre: number,
): void {
  const { tokens, layout, view } = scene;
  const flagTop = toDevice(scene, FLAG_TOP);
  const flagBottom = toDevice(scene, FLAG_TOP + FLAG_HEIGHT);
  const flagWidth = toDevice(scene, FLAG_WIDTH);
  const flagLeft = Math.min(
    scene.deviceWidth - flagWidth,
    Math.max(0, toDevice(scene, flagCentre) - (flagWidth >> 1)),
  );
  ctx.fillStyle = tokens.cursor;
  if (place.side === 0 && view !== null) {
    const line = lineWidth(scene, 1.5);
    const x = Math.round(timeToX(deviceTimeScale(scene, view), tNs)) - (line >> 1);
    const bottom = toDevice(scene, layout.lanesBottom);
    const dash = toDevice(scene, DASH);
    const step = dash + toDevice(scene, DASH_GAP);
    for (let y = flagBottom; y < bottom; y += step) {
      ctx.fillRect(x, y, line, Math.min(dash, bottom - y));
    }
  }
  ctx.fillRect(flagLeft, flagTop, flagWidth, flagBottom - flagTop);
  ctx.fillStyle = tokens.cursorText;
  const text = place.side === 0 ? name : place.side < 0 ? `‹${name}` : `${name}›`;
  ctx.fillText(text, flagLeft + (flagWidth >> 1), ((flagTop + flagBottom) >> 1) + 1);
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
  if (showLevel) {
    const line = lineWidth(scene);
    const step = toDevice(scene, 6);
    for (let x = toDevice(scene, layout.plotLeft); x < tip; x += step) {
      ctx.fillRect(x, y, Math.min(step >> 1, tip - x), line);
    }
  }
  ctx.fillStyle = tokens.cursorText;
  ctx.fillText("T", (shoulder + right) >> 1, y + 1);
}
