import {
  clipToLanes,
  deviceTimeScale,
  findLane,
  isLaneVisible,
  levelY,
  lineWidth,
  type PlotScene,
  shownLevelY,
  toDevice,
} from "./plot_geometry";
import type { PlotCursors, VoltageCursors } from "./plot_types";
import { timeToX } from "./time_axis";

export const FLAG_WIDTH = 26;
export const FLAG_HEIGHT = 18;
export const FLAG_TOP = 3;
const DASH = 5;
const DASH_GAP = 4;

/** Where a cursor or its flag lies, in CSS pixels. */
export interface Point {
  readonly x: number;
  readonly y: number;
}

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

/** Middles of the flags of T1 and T2. Flags that would overlap move apart; their lines do not. */
export function timeFlags(scene: PlotScene, cursors: PlotCursors): readonly [Point, Point] {
  const first = cursorPosition(scene, cursors.t1Ns).x;
  const second = cursorPosition(scene, cursors.t2Ns).x;
  const overlap = FLAG_WIDTH + 2 - Math.abs(second - first);
  const shift = overlap > 0 ? (second >= first ? overlap / 2 : -overlap / 2) : 0;
  const flag = (x: number): Point => ({
    x: Math.min(scene.layout.width - FLAG_WIDTH / 2, Math.max(FLAG_WIDTH / 2, x)),
    y: FLAG_TOP + FLAG_HEIGHT / 2,
  });
  return [flag(first - shift), flag(second + shift)];
}

/** Height of the line of V1 or V2, or null while it cannot be seen. */
export function voltagePosition(
  scene: PlotScene,
  cursors: VoltageCursors,
  volts: number,
): number | null {
  const placed = findLane(scene.lanes, scene.layout, cursors.channel);
  return placed === null ? null : shownLevelY(scene, placed, volts);
}

/**
 * Middles of the flags of V1 and V2, at the left edge of their lane, or null while it is hidden.
 * A flag stays below the tag band, and V2 moves to the right when the two would overlap.
 */
export function voltageFlags(
  scene: PlotScene,
  cursors: VoltageCursors,
): readonly [Point, Point] | null {
  const placed = findLane(scene.lanes, scene.layout, cursors.channel);
  if (placed === null || !isLaneVisible(scene, placed.box)) {
    return null;
  }
  const signalTop = levelY(scene, placed, placed.lane.maxVolts);
  const signalBottom = levelY(scene, placed, placed.lane.minVolts);
  const middle = (volts: number): number =>
    Math.max(
      signalTop + FLAG_HEIGHT / 2,
      Math.min(levelY(scene, placed, volts), signalBottom - FLAG_HEIGHT / 2),
    );
  const first = middle(cursors.v1Volts);
  const second = middle(cursors.v2Volts);
  const x = scene.layout.plotLeft + FLAG_WIDTH / 2;
  const beside = Math.abs(second - first) < FLAG_HEIGHT + 2;
  return [
    { x, y: first },
    { x: beside ? x + FLAG_WIDTH + 2 : x, y: second },
  ];
}

export function drawTimeCursors(
  ctx: CanvasRenderingContext2D,
  scene: PlotScene,
  cursors: PlotCursors,
): void {
  const [first, second] = timeFlags(scene, cursors);
  drawTimeCursor(ctx, scene, "T1", cursors.t1Ns, first);
  drawTimeCursor(ctx, scene, "T2", cursors.t2Ns, second);
}

function drawTimeCursor(
  ctx: CanvasRenderingContext2D,
  scene: PlotScene,
  name: string,
  tNs: number,
  flag: Point,
): void {
  const { tokens, layout, view } = scene;
  const { side } = cursorPosition(scene, tNs);
  ctx.fillStyle = tokens.cursor;
  if (side === 0 && view !== null) {
    const line = lineWidth(scene, 1.5);
    const x = Math.round(timeToX(deviceTimeScale(scene, view), tNs)) - (line >> 1);
    const bottom = toDevice(scene, layout.lanesBottom);
    const dash = toDevice(scene, DASH);
    const step = dash + toDevice(scene, DASH_GAP);
    for (let y = toDevice(scene, FLAG_TOP + FLAG_HEIGHT); y < bottom; y += step) {
      ctx.fillRect(x, y, line, Math.min(dash, bottom - y));
    }
  }
  drawFlag(ctx, scene, side === 0 ? name : side < 0 ? `‹${name}` : `${name}›`, flag);
}

/** Horizontal lines across the plot with their flags at the left edge of the lane. */
export function drawVoltageCursors(
  ctx: CanvasRenderingContext2D,
  scene: PlotScene,
  cursors: VoltageCursors,
): void {
  const flags = voltageFlags(scene, cursors);
  const placed = findLane(scene.lanes, scene.layout, cursors.channel);
  if (flags === null || placed === null) {
    return;
  }
  const { layout, tokens } = scene;
  const left = toDevice(scene, layout.plotLeft);
  const right = toDevice(scene, layout.plotRight);
  const line = lineWidth(scene, 1.5);
  const dash = toDevice(scene, DASH);
  const step = dash + toDevice(scene, DASH_GAP);

  ctx.save();
  clipToLanes(ctx, scene);
  ctx.fillStyle = tokens.cursor;
  for (const volts of [cursors.v1Volts, cursors.v2Volts]) {
    const y = toDevice(scene, levelY(scene, placed, volts));
    for (let x = left; x < right; x += step) {
      ctx.fillRect(x, y - (line >> 1), Math.min(dash, right - x), line);
    }
  }
  drawFlag(ctx, scene, "V1", flags[0]);
  drawFlag(ctx, scene, "V2", flags[1]);
  ctx.restore();
}

function drawFlag(
  ctx: CanvasRenderingContext2D,
  scene: PlotScene,
  text: string,
  middle: Point,
): void {
  const width = toDevice(scene, FLAG_WIDTH);
  const height = toDevice(scene, FLAG_HEIGHT);
  const left = toDevice(scene, middle.x - FLAG_WIDTH / 2);
  const top = toDevice(scene, middle.y - FLAG_HEIGHT / 2);
  ctx.fillStyle = scene.tokens.cursor;
  ctx.fillRect(left, top, width, height);
  ctx.fillStyle = scene.tokens.cursorText;
  ctx.fillText(text, left + (width >> 1), top + (height >> 1) + 1);
}
