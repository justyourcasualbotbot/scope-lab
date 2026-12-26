import type { ApiWire } from "../types/index";
import { formatTime } from "../ui-kit/plot/index";

/** Local wall clock of a Unix time in nanoseconds: `14:02:18`. */
export function formatClock(timestampNs: number): string {
  const date = new Date(timestampNs / 1e6);
  return [date.getHours(), date.getMinutes(), date.getSeconds()]
    .map((part) => String(part).padStart(2, "0"))
    .join(":");
}

/** Remaining seconds as `4:07`. */
export function formatCountdown(seconds: number): string {
  const whole = Math.ceil(seconds);
  return `${Math.floor(whole / 60)}:${String(whole % 60).padStart(2, "0")}`;
}

/** Three digits without a trailing exponent or zeros: 1, 2.5, 12.5, 500. */
const short = (value: number): string => String(Number(value.toPrecision(3)));

/** The range at the probe tip, like every other voltage on the page: `±20 V` for 2000 mV at 10x. */
export function formatRange(inputRangeMv: number, probe: ApiWire.ProbeAttenuation): string {
  const rangeMv = inputRangeMv * probe;
  return rangeMv >= 1000 ? `±${short(rangeMv / 1000)} V` : `±${short(rangeMv)} mV`;
}

/** Three digits, so that the width stays the same while a live value moves. */
export function formatPeakToPeak(volts: number): string {
  const digits = (value: number): string =>
    value.toFixed(value >= 99.95 ? 0 : value >= 9.995 ? 1 : 2);
  return volts >= 0.9995 ? `${digits(volts)} Vpp` : `${digits(volts * 1000)} mVpp`;
}

export function formatSampleRate(hz: number): string {
  if (hz >= 1e9) return `${short(hz / 1e9)} GS/s`;
  if (hz >= 1e6) return `${short(hz / 1e6)} MS/s`;
  if (hz >= 1e3) return `${short(hz / 1e3)} kS/s`;
  return `${short(hz)} S/s`;
}

export function formatCount(value: number): string {
  return value.toLocaleString("en-US");
}

/** A length of time with three digits: `500 µs`, `1.25 ms`. */
export function formatDuration(ns: number): string {
  const size = ns > 0 ? 10 ** (Math.floor(Math.log10(ns)) - 2) : 1;
  const [value = "0", unit = "ns"] = formatTime(ns, size).split(" ");
  return `${value.includes(".") ? String(Number(value)) : value} ${unit}`;
}

/** `10x ±20 V`, as in the tag of a lane. */
export function formatChannelScale(probe: ApiWire.ProbeAttenuation, rangeMv: number): string {
  return `${probe}x ${formatRange(rangeMv, probe)}`;
}
