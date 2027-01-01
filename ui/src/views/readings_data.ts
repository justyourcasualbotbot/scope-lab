import type { ApiWire, PlotAnalogTrace, PlotFrame } from "../types/index";
import type { SignalSetup } from "./lanes";

export interface ChannelReading {
  readonly channel: ApiWire.AnalogChannelId;
  readonly probe: ApiWire.ProbeAttenuation;
  /** Null: the frame does not contain this channel yet. */
  readonly peakToPeakVolts: number | null;
  /** The signal leaves the range, so the real value is larger. */
  readonly clipped: boolean;
}

function peakToPeak(trace: PlotAnalogTrace): number {
  let min = Number.POSITIVE_INFINITY;
  let max = Number.NEGATIVE_INFINITY;
  const { minMax } = trace;
  for (let index = 0; index + 1 < minMax.length; index += 2) {
    min = Math.min(min, minMax[index] ?? min);
    max = Math.max(max, minMax[index + 1] ?? max);
  }
  return max >= min ? (max - min) * Math.abs(trace.voltsPerUnit) : 0;
}

/** Reads every bin of every channel once: call it a few times per second, not per frame. */
export function readChannels(setup: SignalSetup, frame: PlotFrame | null): ChannelReading[] {
  return setup.analog.map(({ channel, probe }) => {
    const trace = frame?.analog.find((candidate) => candidate.channel === channel);
    return {
      channel,
      probe,
      peakToPeakVolts: trace === undefined ? null : peakToPeak(trace),
      clipped: trace?.clipped ?? false,
    };
  });
}
