import type { ApiWire } from "./generated/index";

/**
 * One analog channel of a PlotFrame.
 * Volts = value * voltsPerUnit + offsetVolts.
 */
export interface PlotAnalogTrace {
  readonly channel: ApiWire.AnalogChannelId;
  /** Interleaved [min, max] pairs, 2 * binCount values: ADC counts live, volts for captures. */
  readonly minMax: Int16Array | Float32Array;
  readonly voltsPerUnit: number;
  readonly offsetVolts: number;
  readonly probeAttenuation: ApiWire.ProbeAttenuation;
  readonly clipped: boolean;
}

/** Digital pins of a PlotFrame. Bit k of every mask is pin Dk. */
export interface PlotDigitalTrace {
  /** Pins present in this frame. */
  readonly mask: number;
  /** Interleaved [low, high, toggle] masks, 3 * binCount values. */
  readonly lowHighToggle: Uint16Array;
}

/**
 * One picture of the signal, from a live preview frame or a capture envelope.
 * Times are nanoseconds relative to the trigger (t = 0).
 */
export interface PlotFrame {
  readonly tStartNs: number;
  readonly tEndNs: number;
  readonly binCount: number;
  readonly triggerFired: boolean;
  readonly analog: readonly PlotAnalogTrace[];
  readonly digital: PlotDigitalTrace | null;
}

/** Visible time range. It may differ from the range a PlotFrame covers. */
export interface TimeWindow {
  readonly tStartNs: number;
  readonly tEndNs: number;
}
