import type { PlotLanes } from "./plot_types";

/** Vertical extent of one lane or row, in CSS pixels from the top of the scrolled content. */
export interface LaneBox {
  readonly top: number;
  readonly height: number;
  /** Where the signal may be drawn. For analog lanes this starts below the tag band. */
  readonly signalTop: number;
  readonly signalBottom: number;
}

/** All values in CSS pixels. `lanesTop`..`lanesBottom` is the scrolling part of the plot. */
export interface PlotLayout {
  readonly width: number;
  readonly height: number;
  readonly compact: boolean;
  readonly plotLeft: number;
  readonly plotRight: number;
  readonly lanesTop: number;
  readonly lanesBottom: number;
  readonly agentBandTop: number;
  readonly axisTop: number;
  readonly analog: readonly LaneBox[];
  readonly digital: readonly LaneBox[];
  /** Height that does not fit and has to be scrolled. */
  readonly overflow: number;
}

export const TAG_BAND_HEIGHT = 18;
const FLAG_BAND_HEIGHT = 26;
const AGENT_BAND_HEIGHT = 18;
const AXIS_HEIGHT = 24;
/** Digital labels get their own column, so a label never covers the signal. */
const LABEL_COLUMN_WIDTH = 32;
const PLAIN_LEFT_MARGIN = 10;
/** Room for the trigger marker. */
const RIGHT_MARGIN = 20;
const GROUP_GAP = 8;

const DIGITAL_ROW_MAX = 34;
const DIGITAL_ONLY_ROW_MAX = 48;
/** Digital rows give up height until analog lanes have this much. */
const ANALOG_COMFORT = 120;

export function minimumLaneHeights(compact: boolean): { analog: number; digital: number } {
  return compact ? { analog: 48, digital: 18 } : { analog: 60, digital: 20 };
}

export function layoutLanes(
  width: number,
  height: number,
  lanes: PlotLanes,
  compact: boolean,
): PlotLayout {
  const analogCount = lanes.analog.length;
  const digitalCount = lanes.digital.length;
  const minimum = minimumLaneHeights(compact);

  const axisTop = Math.max(0, height - AXIS_HEIGHT);
  const agentBandTop = Math.max(0, axisTop - AGENT_BAND_HEIGHT);
  const lanesTop = Math.min(FLAG_BAND_HEIGHT, agentBandTop);
  const available = agentBandTop - lanesTop;
  const gap = analogCount > 0 && digitalCount > 0 ? GROUP_GAP : 0;

  let rowHeight = 0;
  if (digitalCount > 0) {
    const share = (available - gap - analogCount * ANALOG_COMFORT) / digitalCount;
    const maximum = analogCount > 0 ? DIGITAL_ROW_MAX : DIGITAL_ONLY_ROW_MAX;
    rowHeight = Math.floor(Math.min(Math.max(share, minimum.digital), maximum));
  }
  const digitalHeight = digitalCount * rowHeight + gap;
  const laneHeight =
    analogCount > 0
      ? Math.max(minimum.analog, Math.floor((available - digitalHeight) / analogCount))
      : 0;

  const analog = lanes.analog.map((_, index): LaneBox => {
    const top = index * laneHeight;
    return {
      top,
      height: laneHeight,
      signalTop: top + TAG_BAND_HEIGHT,
      signalBottom: top + laneHeight - 3,
    };
  });
  const digitalTop = analogCount * laneHeight + gap;
  const inset = Math.max(2, Math.round(rowHeight * 0.13));
  const digital = lanes.digital.map((_, index): LaneBox => {
    const top = digitalTop + index * rowHeight;
    return {
      top,
      height: rowHeight,
      signalTop: top + inset,
      signalBottom: top + rowHeight - inset,
    };
  });

  const plotLeft = Math.min(width, digitalCount > 0 ? LABEL_COLUMN_WIDTH : PLAIN_LEFT_MARGIN);
  return {
    width,
    height,
    compact,
    plotLeft,
    plotRight: Math.max(plotLeft, width - RIGHT_MARGIN),
    lanesTop,
    lanesBottom: agentBandTop,
    agentBandTop,
    axisTop,
    analog,
    digital,
    overflow: Math.max(0, analogCount * laneHeight + digitalHeight - available),
  };
}
