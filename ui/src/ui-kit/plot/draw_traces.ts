import type { PlotFrame } from "../../types/index";
import { ColumnMap, ColumnMasks } from "./columns";
import { drawAgentAnalog, drawAgentDigital } from "./draw_agent_bars";
import { tagTextWidth } from "./draw_grid";
import { type LaneBox, TAG_BAND_HEIGHT } from "./lane_layout";
import {
  clearLayer,
  clipToLanes,
  contentTop,
  isLaneVisible,
  lineWidth,
  type PlotScene,
  TOGGLE_FILL_ALPHA,
  toDevice,
  voltsToY,
} from "./plot_geometry";
import type { AnalogLane, PlotDisplayMode } from "./plot_types";
import { analogPen, PixelColours, TraceImage } from "./trace_image";

/** Toggling narrower than this is one solid edge; wider areas are filled between two lines. */
const SOLID_TOGGLE_WIDTH = 3;
/** Bins narrower than this cannot be told apart as separate bars. */
const MIN_AGENT_BAR_WIDTH = 4;

/** Draws the signal of one frame. Owns the reusable arrays; create one per plot. */
export class TracePainter {
  private readonly map = new ColumnMap();
  private readonly image = new TraceImage();
  private readonly colours = new PixelColours();
  private readonly masks = new ColumnMasks();
  /** Begin and end column of the wide toggle areas of one row. */
  private toggles = new Int32Array(0);

  /** Draws `frame`, and over it `detail` where that covers. */
  draw(
    ctx: CanvasRenderingContext2D,
    scene: PlotScene,
    frame: PlotFrame | null,
    detail: PlotFrame | null,
    mode: PlotDisplayMode,
  ): void {
    clearLayer(ctx);
    const { layout, view } = scene;
    const left = toDevice(scene, layout.plotLeft);
    const columns = toDevice(scene, layout.plotRight) - left;
    if (frame === null || view === null || columns <= 0) {
      return;
    }
    ctx.save();
    clipToLanes(ctx, scene);
    let begin = 0;
    let end = 0;
    if (detail !== null) {
      this.map.update(detail, view, columns);
      ({ begin, end } = this.map);
    }
    const alone = detail?.standsAlone === true;
    if (!alone && (begin > 0 || end < columns)) {
      this.drawFrame(ctx, scene, frame, mode, left, columns);
    }
    if (detail !== null && end > begin) {
      const top = toDevice(scene, layout.lanesTop);
      ctx.beginPath();
      ctx.rect(left + begin, top, end - begin, toDevice(scene, layout.lanesBottom) - top);
      ctx.clip();
      ctx.clearRect(left + begin, 0, end - begin, ctx.canvas.height);
      this.drawFrame(ctx, scene, detail, mode, left, columns);
    }
    ctx.restore();
    this.drawClippedBadges(ctx, scene, alone ? detail : frame);
  }

  private drawFrame(
    ctx: CanvasRenderingContext2D,
    scene: PlotScene,
    frame: PlotFrame,
    mode: PlotDisplayMode,
    left: number,
    columns: number,
  ): void {
    const { layout, lanes, view } = scene;
    if (view === null) {
      return;
    }
    this.map.update(frame, view, columns);
    if (this.map.end === this.map.begin) {
      return;
    }
    const asBars =
      mode === "agent" && this.map.columnsPerBin >= toDevice(scene, MIN_AGENT_BAR_WIDTH);
    const clipTop = toDevice(scene, layout.lanesTop);
    const clipBottom = toDevice(scene, layout.lanesBottom);
    for (let index = 0; index < lanes.analog.length; index++) {
      const lane = lanes.analog[index] as AnalogLane;
      const box = layout.analog[index] as LaneBox;
      const trace = frame.analog.find((candidate) => candidate.channel === lane.channel);
      if (trace === undefined || !isLaneVisible(scene, box)) {
        continue;
      }
      const pen = asBars ? lineWidth(scene) : analogPen(scene.scale);
      const volts = voltsToY(scene, lane, box, pen);
      const y = {
        ...volts,
        scale: volts.scale * trace.voltsPerUnit,
        offset: volts.offset + volts.scale * trace.offsetVolts,
      };
      const colour = scene.tokens.channels[lane.channel];
      if (asBars) {
        ctx.fillStyle = colour;
        drawAgentAnalog(ctx, scene, this.map, trace.minMax, y, left, columns);
      } else {
        this.image.draw(
          ctx,
          this.map,
          trace.minMax,
          y,
          pen,
          this.colours.get(ctx, colour),
          left,
          columns,
          clipTop,
          clipBottom,
        );
      }
    }

    if (frame.digital !== null && lanes.digital.length > 0) {
      const { mask, lowHighToggle } = frame.digital;
      ctx.fillStyle = scene.tokens.digital;
      if (!asBars) {
        this.masks.update(this.map, lowHighToggle);
      }
      for (let index = 0; index < lanes.digital.length; index++) {
        const bit = lanes.digital[index]?.bit ?? 0;
        const box = layout.digital[index] as LaneBox;
        if (((mask >> bit) & 1) === 0 || !isLaneVisible(scene, box)) {
          continue;
        }
        if (asBars) {
          drawAgentDigital(ctx, scene, this.map, lowHighToggle, bit, box, left, columns);
        } else {
          this.drawDigitalRow(ctx, scene, bit, box, left);
        }
      }
    }
  }

  /** From the whole frame, so that the badge does not come and go while zooming. */
  private drawClippedBadges(
    ctx: CanvasRenderingContext2D,
    scene: PlotScene,
    frame: PlotFrame,
  ): void {
    const { layout, lanes } = scene;
    ctx.save();
    clipToLanes(ctx, scene);
    for (let index = 0; index < lanes.analog.length; index++) {
      const lane = lanes.analog[index] as AnalogLane;
      const box = layout.analog[index] as LaneBox;
      const trace = frame.analog.find((candidate) => candidate.channel === lane.channel);
      if (trace?.clipped && isLaneVisible(scene, box)) {
        drawClippedBadge(ctx, scene, lane, box);
      }
    }
    ctx.restore();
  }

  private drawDigitalRow(
    ctx: CanvasRenderingContext2D,
    scene: PlotScene,
    bit: number,
    box: LaneBox,
    left: number,
  ): void {
    const { low, high } = this.masks;
    const { begin, end } = this.map;
    const pen = lineWidth(scene);
    const highY = toDevice(scene, contentTop(scene) + box.signalTop);
    const lowY = toDevice(scene, contentTop(scene) + box.signalBottom) - pen;
    const fullHeight = lowY + pen - highY;
    const solidWidth = toDevice(scene, SOLID_TOGGLE_WIDTH);
    if (this.toggles.length < end + 2) {
      this.toggles = new Int32Array(end + 2);
    }
    let toggleCount = 0;

    // Level per column: 0 no data, 1 low, 2 high, 3 both.
    const levelAt = (c: number): number =>
      (((low[c] as number) >> bit) & 1) | ((((high[c] as number) >> bit) & 1) << 1);
    let runStart = begin;
    let level = levelAt(begin);
    let previous = 0;
    for (let c = begin + 1; c <= end; c++) {
      const next = c < end ? levelAt(c) : -1;
      if (next === level) {
        continue;
      }
      const x = left + runStart;
      const width = c - runStart;
      if (level === 3 && width <= solidWidth) {
        ctx.fillRect(Math.min(x, left + end - pen), highY, Math.max(width, pen), fullHeight);
      } else {
        if ((level & 1) !== 0) {
          ctx.fillRect(x, lowY, width, pen);
        }
        if ((level & 2) !== 0) {
          ctx.fillRect(x, highY, width, pen);
        }
        if (level === 3) {
          this.toggles[toggleCount++] = runStart;
          this.toggles[toggleCount++] = c;
        } else if (previous !== 0 && previous !== 3 && level !== 0) {
          ctx.fillRect(Math.min(x, left + end - pen), highY, pen, fullHeight);
        }
      }
      previous = level;
      level = next;
      runStart = c;
    }

    if (toggleCount > 0) {
      ctx.globalAlpha = TOGGLE_FILL_ALPHA;
      for (let i = 0; i < toggleCount; i += 2) {
        const from = this.toggles[i] as number;
        ctx.fillRect(left + from, highY, (this.toggles[i + 1] as number) - from, fullHeight);
      }
      ctx.globalAlpha = 1;
    }
  }
}

/** A framed word next to the tag, so that clipping does not depend on seeing a colour. */
function drawClippedBadge(
  ctx: CanvasRenderingContext2D,
  scene: PlotScene,
  lane: AnalogLane,
  box: LaneBox,
): void {
  const { charWidth, tokens, layout } = scene;
  const text = "CLIPPED";
  const line = lineWidth(scene);
  const x =
    toDevice(scene, layout.plotLeft) + tagTextWidth(scene, lane.tag) + Math.round(3 * charWidth);
  const y = toDevice(scene, contentTop(scene) + box.top + 1);
  const width = Math.round((text.length + 1.5) * charWidth);
  const height = toDevice(scene, TAG_BAND_HEIGHT - 3);
  ctx.fillStyle = tokens.warning;
  ctx.fillRect(x, y, width, height);
  ctx.fillStyle = tokens.background;
  ctx.fillRect(x + line, y + line, width - 2 * line, height - 2 * line);
  ctx.fillStyle = tokens.warning;
  ctx.font = scene.font;
  ctx.textAlign = "center";
  ctx.textBaseline = "middle";
  ctx.fillText(text, x + Math.round(width / 2), y + Math.round(height / 2) + 1);
}
