import type { ApiWire } from "../types/index";
import { formatTime } from "../ui-kit/plot/index";

/** Local wall clock of a Unix time in nanoseconds: `14:02:18`. */
export function formatClock(timestampNs: number): string {
  const date = new Date(timestampNs / 1e6);
  return [date.getHours(), date.getMinutes(), date.getSeconds()]
    .map((part) => String(part).padStart(2, "0"))
    .join(":");
}

const MONTHS = ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"];

/**
 * For lists that reach back over days: the clock, with the date before it if that is not today
 * (`29 Dec 14:03:22`), and with the year if it is not this year.
 */
export function formatWhen(timestampNs: number): string {
  const date = new Date(timestampNs / 1e6);
  const now = new Date();
  const clock = formatClock(timestampNs);
  if (date.toDateString() === now.toDateString()) return clock;
  const day = `${date.getDate()} ${MONTHS[date.getMonth()]}`;
  const year = date.getFullYear() === now.getFullYear() ? "" : ` ${date.getFullYear()}`;
  return `${day}${year} ${clock}`;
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

/** Differences below these are what is left over from adding steps, not something measured. */
export const NO_TIME_NS = 1e-3;
const NO_LEVEL_VOLTS = 1e-9;

/** Four digits, with a real minus sign: `−12.34`. */
function fourDigits(value: number): string {
  // Rounded first: 9.9996 has two digits before the point, not one.
  const rounded = Number(value.toPrecision(4));
  const size = Math.abs(rounded);
  const decimals = size === 0 ? 0 : Math.min(14, Math.max(0, 3 - Math.floor(Math.log10(size))));
  const text = size.toFixed(decimals);
  return rounded < 0 ? `−${text}` : text;
}

/** In the largest unit that the value reaches; tiny values in the smallest one. */
function inUnit(value: number, units: readonly (readonly [string, number])[]): string {
  const rounded = Number(value.toPrecision(4));
  // The tolerance keeps 999.99999999 of a smaller unit out of it.
  const [name, size] = units.find(([, size]) => Math.abs(rounded) >= size * 0.99995) ??
    units.at(-1) ?? ["", 1];
  return `${fourDigits(rounded / size)} ${name}`;
}

const TIME_UNITS = { s: ["s", 1e9], ms: ["ms", 1e6], us: ["µs", 1e3], ns: ["ns", 1] } as const;

/** A time or a time difference, in the unit of the `ruler_units` setting. */
export function formatMoment(ns: number, units: ApiWire.UiRulerUnits): string {
  const measured = Math.abs(ns) < NO_TIME_NS ? 0 : ns;
  if (units !== "auto") {
    const [name, size] = TIME_UNITS[units];
    return `${fourDigits(measured / size)} ${name}`;
  }
  return measured === 0 ? "0 ns" : inUnit(measured, Object.values(TIME_UNITS));
}

export function formatFrequency(hz: number): string {
  return inUnit(hz, [
    ["GHz", 1e9],
    ["MHz", 1e6],
    ["kHz", 1e3],
    ["Hz", 1],
  ]);
}

/** A setting in volts to the microvolt, without padding zeros: `1.5 V`, `−20 V`, `0.0014 V`. */
export function formatVoltSetting(volts: number): string {
  return `${String(Number(volts.toFixed(6))).replace("-", "−")} V`;
}

export function formatLevel(volts: number): string {
  if (Math.abs(volts) < NO_LEVEL_VOLTS) return "0 V";
  return inUnit(volts, [
    ["V", 1],
    ["mV", 1e-3],
    ["µV", 1e-6],
  ]);
}

/** A whole number of nanoseconds with every digit: `12.3456 ms`. */
export function formatExactTime(ns: number): string {
  const size = Math.abs(ns);
  const [unit, factor, decimals] =
    size >= 1e9
      ? (["s", 1e9, 9] as const)
      : size >= 1e6
        ? (["ms", 1e6, 6] as const)
        : size >= 1e3
          ? (["µs", 1e3, 3] as const)
          : (["ns", 1, 0] as const);
  const text = (size / factor).toFixed(decimals).replace(/\.?0+$/, "");
  return `${ns < 0 ? "−" : ""}${decimals === 0 ? size : text} ${unit}`;
}
