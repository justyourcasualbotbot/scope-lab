import type { ApiWire } from "../types/index";
import type { PlotCursors, VoltageCursors } from "../ui-kit/plot/index";
import { formatFrequency, formatLevel, formatMoment, formatPeakToPeak, NO_TIME_NS } from "./format";
import type { ChannelReading } from "./readings_data";

export interface Reading {
  readonly label: string;
  readonly value: string;
  /** For a reading of one channel. */
  readonly channel?: ApiWire.AnalogChannelId;
  /** Characters to keep free for the value, so that nothing moves while a cursor is dragged. */
  readonly room: number;
}

const ROOM = 10;
/** A chosen unit can need more: `−0.00000004000 s`. */
const TIME_ROOM: Record<ApiWire.UiRulerUnits, number> = {
  auto: ROOM,
  ns: 12,
  us: 12,
  ms: 14,
  s: 17,
};

/** The differences, which Zone B shows. */
export function differences(
  time: PlotCursors | null,
  voltage: VoltageCursors | null,
  units: ApiWire.UiRulerUnits,
): Reading[] {
  const readings: Reading[] = [];
  if (time !== null) {
    const delta = time.t2Ns - time.t1Ns;
    const none = Math.abs(delta) < NO_TIME_NS;
    readings.push(
      { label: "Δt", value: formatMoment(delta, units), room: TIME_ROOM[units] },
      { label: "1/Δt", value: none ? "–" : formatFrequency(1e9 / Math.abs(delta)), room: ROOM },
    );
  }
  if (voltage !== null) {
    const { channel } = voltage;
    const value = formatLevel(voltage.v2Volts - voltage.v1Volts);
    readings.push({ label: `ΔV ${channel}`, value, channel, room: ROOM });
  }
  return readings;
}

/** Every reading on screen and the places of the cursors, one per line. */
export function readingsText(
  channels: readonly ChannelReading[],
  time: PlotCursors | null,
  voltage: VoltageCursors | null,
  units: ApiWire.UiRulerUnits,
): string {
  const lines = channels.map(({ channel, probe, peakToPeakVolts, clipped }) => {
    const value = peakToPeakVolts === null ? "–" : formatPeakToPeak(peakToPeakVolts);
    return `${channel} ${probe}x: ${value}${clipped ? " clipped" : ""}`;
  });
  if (time !== null) {
    lines.push(`T1: ${formatMoment(time.t1Ns, units)}`, `T2: ${formatMoment(time.t2Ns, units)}`);
  }
  if (voltage !== null) {
    lines.push(
      `V1 ${voltage.channel}: ${formatLevel(voltage.v1Volts)}`,
      `V2 ${voltage.channel}: ${formatLevel(voltage.v2Volts)}`,
    );
  }
  lines.push(...differences(time, voltage, units).map(({ label, value }) => `${label}: ${value}`));
  // Spreadsheets do not read the typographic minus sign as part of a number.
  return lines.join("\n").replaceAll("−", "-");
}
