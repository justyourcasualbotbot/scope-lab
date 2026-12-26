import { TAG_BAND_HEIGHT } from "./lane_layout";
import {
  clipToLanes,
  contentTop,
  deviceTimeScale,
  isLaneVisible,
  lineWidth,
  type PlotScene,
  toDevice,
  voltsToY,
} from "./plot_geometry";
import type { AgentWindow } from "./plot_types";
import { type TimeScale, timeTicks, timeToX } from "./time_axis";

const MIN_TICK_SPACING = 80;
const HATCH_SPACING = 9;

/**
 * Background, grid, labels, and the agent window: everything that lies behind the traces.
 * Returns the time between two grid lines, or null when there is no time axis.
 */
export function drawGrid(ctx: CanvasRenderingContext2D, scene: PlotScene): number | null {
  const { tokens, view } = scene;
  ctx.fillStyle = tokens.background;
  // The whole canvas, for the same reason as in `clearLayer`.
  ctx.fillRect(0, 0, ctx.canvas.width, ctx.canvas.height);
  ctx.font = scene.font;
  ctx.textBaseline = "middle";
  let stepNs: number | null = null;
  if (view !== null) {
    const time = deviceTimeScale(scene, view);
    if (time.width <= 0) {
      return null;
    }
    stepNs = drawTimeAxis(ctx, scene, time);
    if (scene.agentWindow !== null) {
      drawAgentWindow(ctx, scene, time, scene.agentWindow);
    }
  }
  ctx.save();
  clipToLanes(ctx, scene);
  drawLanes(ctx, scene);
  ctx.restore();
  return stepNs;
}

function drawTimeAxis(ctx: CanvasRenderingContext2D, scene: PlotScene, time: TimeScale): number {
  const { layout, tokens, charWidth } = scene;
  const top = toDevice(scene, layout.lanesTop);
  const bottom = toDevice(scene, layout.lanesBottom);
  const labelY = toDevice(scene, layout.axisTop + 13);
  const line = lineWidth(scene);
  const { stepNs, ticks } = timeTicks(time, charWidth, toDevice(scene, MIN_TICK_SPACING));
  ctx.textAlign = "center";
  for (const tick of ticks) {
    const x = Math.round(timeToX(time, tick.tNs));
    ctx.fillStyle = tick.tNs === 0 ? tokens.gridZero : tokens.grid;
    ctx.fillRect(Math.min(x, time.left + time.width - line), top, line, bottom - top);
    const half = (tick.label.length * charWidth) / 2;
    if (x - half >= 0 && x + half <= scene.deviceWidth) {
      ctx.fillStyle = tokens.text;
      ctx.fillText(tick.label, x, labelY);
    }
  }
  return stepNs;
}

function drawLanes(ctx: CanvasRenderingContext2D, scene: PlotScene): void {
  const { layout, lanes, tokens, charWidth } = scene;
  const origin = contentTop(scene);
  const left = toDevice(scene, layout.plotLeft);
  const width = toDevice(scene, layout.plotRight) - left;
  const line = lineWidth(scene);

  ctx.textAlign = "left";
  for (const [index, lane] of lanes.analog.entries()) {
    const box = layout.analog[index];
    if (box === undefined || !isLaneVisible(scene, box)) {
      continue;
    }
    if (lane.minVolts <= 0 && lane.maxVolts >= 0) {
      const y = voltsToY(scene, lane, box, line);
      ctx.fillStyle = tokens.grid;
      ctx.fillRect(left, Math.round(y.offset), width, line);
    }
    // The background keeps grid lines out of the text.
    const tagTop = toDevice(scene, origin + box.top);
    const tagHeight = toDevice(scene, origin + box.top + TAG_BAND_HEIGHT) - tagTop;
    ctx.fillStyle = tokens.background;
    ctx.fillRect(left, tagTop, tagTextWidth(scene, lane.tag) + 2 * charWidth, tagHeight);
    ctx.fillStyle = tokens.channels[lane.channel];
    ctx.fillText(lane.tag, left + charWidth, tagTop + Math.round(tagHeight / 2));
  }

  ctx.fillStyle = tokens.digital;
  ctx.textAlign = "right";
  for (const [index, row] of lanes.digital.entries()) {
    const box = layout.digital[index];
    if (box !== undefined && isLaneVisible(scene, box)) {
      const y = toDevice(scene, origin + box.top + box.height / 2);
      ctx.fillText(row.label, left - toDevice(scene, 6), y);
    }
  }
}

export function tagTextWidth(scene: PlotScene, tag: string): number {
  return Math.ceil(tag.length * scene.charWidth);
}

function drawAgentWindow(
  ctx: CanvasRenderingContext2D,
  scene: PlotScene,
  time: TimeScale,
  agent: AgentWindow,
): void {
  const { layout, tokens } = scene;
  const plotRight = time.left + time.width;
  const start = Math.round(timeToX(time, agent.tStartNs));
  const end = Math.round(timeToX(time, agent.tEndNs));
  if (end < time.left || start > plotRight) {
    return;
  }
  const left = Math.max(time.left, start);
  const right = Math.min(plotRight, Math.max(end, start + 1));
  const top = toDevice(scene, layout.lanesTop);
  const bottom = toDevice(scene, layout.lanesBottom);

  ctx.save();
  ctx.beginPath();
  ctx.rect(left, top, right - left, bottom - top);
  ctx.clip();
  ctx.fillStyle = tokens.agent;
  ctx.globalAlpha = 0.16;
  ctx.fillRect(left, top, right - left, bottom - top);
  ctx.globalAlpha = 0.28;
  ctx.strokeStyle = tokens.agent;
  ctx.lineWidth = lineWidth(scene);
  const height = bottom - top;
  const spacing = toDevice(scene, HATCH_SPACING);
  ctx.beginPath();
  // Anchored to the window's start, so that the hatching moves with it while panning.
  const firstLine = start + Math.floor((left - start) / spacing) * spacing;
  for (let x = firstLine; x < right + height; x += spacing) {
    ctx.moveTo(x, top);
    ctx.lineTo(x - height, bottom);
  }
  ctx.stroke();
  ctx.restore();

  const edge = lineWidth(scene, 2);
  ctx.fillStyle = tokens.agent;
  if (start >= time.left) {
    ctx.fillRect(start, top, edge, bottom - top);
  }
  if (end <= plotRight) {
    ctx.fillRect(Math.max(start, end - edge), top, edge, bottom - top);
  }

  const labelWidth = tagTextWidth(scene, agent.label) + toDevice(scene, 12);
  const labelLeft = Math.max(0, Math.min(left, scene.deviceWidth - labelWidth));
  const labelTop = toDevice(scene, layout.agentBandTop);
  const labelHeight = toDevice(scene, layout.agentBandTop + 16) - labelTop;
  ctx.fillRect(labelLeft, labelTop, labelWidth, labelHeight);
  ctx.fillStyle = tokens.agentText;
  ctx.textAlign = "left";
  ctx.fillText(
    agent.label,
    labelLeft + toDevice(scene, 6),
    labelTop + Math.round(labelHeight / 2) + 1,
  );
}
