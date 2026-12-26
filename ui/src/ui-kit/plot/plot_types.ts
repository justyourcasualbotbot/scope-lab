import type { ApiWire, TimeWindow } from "../../types/index";

export type AnalogChannelId = ApiWire.AnalogChannelId;

/** One enabled analog channel. Lanes are drawn in array order, above the digital rows. */
export interface AnalogLane {
  readonly channel: AnalogChannelId;
  /** Text in the tag band, for example `A 10x ±20 V`. */
  readonly tag: string;
  /** Volts at the bottom and top of the lane; anything outside is drawn at the edge. */
  readonly minVolts: number;
  readonly maxVolts: number;
}

/** One visible digital row. `bit` is the bit in the PlotFrame masks (bit k = pin Dk). */
export interface DigitalRow {
  readonly bit: number;
  readonly label: string;
}

export interface PlotLanes {
  readonly analog: readonly AnalogLane[];
  readonly digital: readonly DigitalRow[];
}

export interface PlotCursors {
  readonly t1Ns: number;
  readonly t2Ns: number;
}

export type CursorId = "T1" | "T2";

/** Marker `T`. `levelVolts` can be dragged unless `locked`; a digital source has no level. */
export type TriggerMarker =
  | {
      readonly kind: "analog";
      readonly channel: AnalogChannelId;
      readonly levelVolts: number;
      readonly locked: boolean;
    }
  | { readonly kind: "digital"; readonly bit: number };

export interface AgentWindow extends TimeWindow {
  /** For example `AGENT timing_edges`. */
  readonly label: string;
}

/**
 * `full` draws a continuous envelope. `agent` draws every bin of the frame as a separate bar;
 * bins too narrow to be told apart are drawn as in `full`.
 */
export type PlotDisplayMode = "full" | "agent";

export interface ViewLimits {
  /** Zooming out and panning stop here. `null`: no limit. */
  readonly bounds: TimeWindow | null;
  /** Smallest visible span, for example a few sample intervals. */
  readonly minSpanNs: number;
}

/** User actions and the grid step. Each fires at most once per display frame, with the newest value. */
export interface PlotCallbacks {
  readonly onViewChange?: ((view: TimeWindow) => void) | undefined;
  readonly onCursorMove?: ((cursor: CursorId, tNs: number) => void) | undefined;
  readonly onTriggerLevelChange?: ((levelVolts: number) => void) | undefined;
  /** The time between two grid lines changed; null: no time axis. */
  readonly onGridStepChange?: ((stepNs: number | null) => void) | undefined;
}
