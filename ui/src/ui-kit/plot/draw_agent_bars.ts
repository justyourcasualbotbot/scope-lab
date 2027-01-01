import type { ColumnMap, VerticalMapping } from "./columns";
import type { LaneBox } from "./lane_layout";
import {
  contentTop,
  lineWidth,
  type PlotScene,
  TOGGLE_FILL_ALPHA,
  toDevice,
} from "./plot_geometry";

/** Calls `draw` with each visible bin and its horizontal extent, leaving a gap between bins. */
function forEachBin(
  scene: PlotScene,
  map: ColumnMap,
  binCount: number,
  left: number,
  columns: number,
  draw: (bin: number, x: number, width: number) => void,
): void {
  const { origin, columnsPerBin } = map;
  const gap = lineWidth(scene);
  const firstBin = Math.max(0, Math.floor(-origin / columnsPerBin));
  const lastBin = Math.min(binCount - 1, Math.floor((columns - origin) / columnsPerBin));
  for (let bin = firstBin; bin <= lastBin; bin++) {
    const from = Math.max(0, Math.round(origin + bin * columnsPerBin));
    const to = Math.min(columns, Math.round(origin + (bin + 1) * columnsPerBin) - gap);
    if (to > from) {
      draw(bin, left + from, to - from);
    }
  }
}

export function drawAgentAnalog(
  ctx: CanvasRenderingContext2D,
  scene: PlotScene,
  map: ColumnMap,
  minMax: Int16Array | Float32Array,
  y: VerticalMapping,
  left: number,
  columns: number,
): void {
  const pen = lineWidth(scene);
  const toY = (value: number): number =>
    Math.min(y.bottom, Math.max(y.top, Math.round(value * y.scale + y.offset)));
  forEachBin(scene, map, minMax.length / 2, left, columns, (bin, x, width) => {
    const top = toY(minMax[2 * bin + 1] as number);
    const bottom = toY(minMax[2 * bin] as number);
    ctx.fillRect(x, top, width, bottom - top + pen);
  });
}

export function drawAgentDigital(
  ctx: CanvasRenderingContext2D,
  scene: PlotScene,
  map: ColumnMap,
  lowHighToggle: Uint16Array,
  bit: number,
  box: LaneBox,
  left: number,
  columns: number,
): void {
  const pen = lineWidth(scene);
  const highY = toDevice(scene, contentTop(scene) + box.signalTop);
  const lowY = toDevice(scene, contentTop(scene) + box.signalBottom) - pen;
  const isSet = (index: number): boolean => (((lowHighToggle[index] as number) >> bit) & 1) !== 0;
  forEachBin(scene, map, lowHighToggle.length / 3, left, columns, (bin, x, width) => {
    const toggles = isSet(3 * bin + 2);
    const low = toggles || isSet(3 * bin);
    const high = toggles || isSet(3 * bin + 1);
    if (low && high) {
      ctx.globalAlpha = TOGGLE_FILL_ALPHA;
      ctx.fillRect(x, highY, width, lowY + pen - highY);
      ctx.globalAlpha = 1;
    }
    if (low) ctx.fillRect(x, lowY, width, pen);
    if (high) ctx.fillRect(x, highY, width, pen);
  });
}
