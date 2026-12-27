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

/** V1 and V2. They belong to one analog channel and are drawn in its lane only. */
export interface VoltageCursors {
  readonly channel: AnalogChannelId;
  readonly v1Volts: number;
  readonly v2Volts: number;
}

export type TimeCursorId = "T1" | "T2";
export type VoltageCursorId = "V1" | "V2";
export type CursorId = TimeCursorId | VoltageCursorId;

/** Marker `T`. `levelVolts` can be dragged unless `locked`; a digital source has no level. */
export type TriggerMarker =
  | {
      readonly kind: "analog";
      readonly channel: AnalogChannelId;
      readonly levelVolts: number;
      readonly locked: boolean;
      /** A level that is not applied yet: its line and voltage stay on screen. */
      readonly unsaved?: boolean | undefined;
      /** Its name if it is more than a marker: why it is locked, for example. */
      readonly note?: string | undefined;
    }
  | {
      readonly kind: "digital";
      readonly bit: number;
      readonly note?: string | undefined;
    };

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

/** User actions and sizes. Each fires at most once per display frame, with the newest value. */
export interface PlotCallbacks {
  readonly onViewChange?: ((view: TimeWindow) => void) | undefined;
  /** `value` is a time in ns for T1 and T2, and volts for V1 and V2. */
  readonly onCursorMove?: ((cursor: CursorId, value: number) => void) | undefined;
  readonly onTriggerLevelChange?: ((levelVolts: number) => void) | undefined;
  /** The time between two grid lines changed; null: no time axis. */
  readonly onGridStepChange?: ((stepNs: number | null) => void) | undefined;
  /** Width of the time axis in device pixels: how many bins a picture can show. */
  readonly onColumnsChange?: ((columns: number) => void) | undefined;
}
