import {
  formatClock,
  formatCount,
  formatExactTime,
  formatFrequency,
  formatLevel,
  formatMoment,
} from "../format";
import type { Request } from "./model";
import { optionText, own, paramLabel, paramUnit } from "./plugins";
import type { ParamValue } from "./schema";

/** The measurements of a plugin as words, numbers, and units. */

export interface Row {
  readonly name: string;
  readonly value: string;
  /** Why there is no value. */
  readonly why?: string | undefined;
}

export interface Table {
  readonly columns: readonly string[];
  readonly rows: readonly (readonly string[])[];
  /** Why a cell has no value. */
  readonly note?: string | undefined;
}

export interface Described {
  readonly rows: readonly Row[];
  readonly table: Table | null;
  /** Rows that are left to the raw result. */
  readonly more: number;
}

type Json = Readonly<Record<string, unknown>>;
type Write = (value: number) => string;

const NONE = "–";
const LONGEST_TEXT = 200;
const MOST_ROWS = 100;
const DEEP = "(too deeply nested to show)";

/** The minus sign that volts and times have. */
const signed = (text: string): string => text.replace(/^-/, "−");
/** Three or four digits, without a trailing exponent. */
const plain = (value: number): string => signed(String(Number(value.toPrecision(4))));
const percent: Write = (value) => `${plain(value)} %`;
const time: Write = (value) => formatMoment(value, "auto");
const degrees: Write = (value) => `${plain(value)}°`;

function anyText(value: unknown): string {
  if (value === null) return NONE;
  if (typeof value === "number") return signed(String(value));
  let text: string;
  try {
    text = typeof value === "object" ? JSON.stringify(value) : String(value);
  } catch {
    return DEEP;
  }
  return text.length > LONGEST_TEXT ? `${text.slice(0, LONGEST_TEXT)}…` : text;
}

interface Known {
  readonly field: string;
  readonly name: string;
  readonly write: Write;
  /** Why the plugin sends null. */
  readonly why?: string;
}

const known = (field: string, name: string, write: Write, why?: string): Known =>
  why === undefined ? { field, name, write } : { field, name, write, why };

const NO_PERIOD = "no complete period";
const NO_PAIR = "no rising edge on both channels";

const KNOWN: Readonly<Record<string, readonly Known[]>> = {
  basic_voltage: [
    known("v_pp", "Peak to peak", formatLevel),
    known("v_min", "Minimum", formatLevel),
    known("v_max", "Maximum", formatLevel),
    known("v_mean", "Mean", formatLevel),
    known("v_rms", "RMS", formatLevel),
    known("v_ac_rms", "AC RMS", formatLevel),
    known("clipped_samples", "Clipped samples", formatCount),
    known("sample_count", "Samples measured", formatCount),
  ],
  timing_edges: [
    known("frequency_hz", "Frequency", formatFrequency, NO_PERIOD),
    known("period_ns", "Period", time, NO_PERIOD),
    known("duty_cycle_pct", "Duty cycle", percent, NO_PERIOD),
    known("rise_time_ns", "Rise time", time, "no complete rising edge"),
    known("fall_time_ns", "Fall time", time, "no complete falling edge"),
    known("reference_channel", "Reference channel", anyText),
    known("delta_t_ns", "Delay to the reference", time, NO_PAIR),
    known("phase_deg", "Phase to the reference", degrees, `${NO_PAIR}, or ${NO_PERIOD}`),
    known("rising_edges", "Rising edges", formatCount),
    known("falling_edges", "Falling edges", formatCount),
    known("threshold_v", "Edge threshold", formatLevel),
    known("hysteresis_v", "Hysteresis", formatLevel),
    known("ref_threshold_v", "Reference threshold", formatLevel),
    known("low_pct", "Rise and fall from", percent),
    known("high_pct", "Rise and fall to", percent),
    known("sample_count", "Samples measured", formatCount),
  ],
  gpio_events: [known("sample_count", "Samples measured", formatCount)],
};

/** Fields that another part of the view already shows, or that mean nothing without a reference. */
const SILENT = new Set(["channel", "max_rle_events", "source", "channels"]);
const NEEDS_REFERENCE = new Set([
  "reference_channel",
  "delta_t_ns",
  "phase_deg",
  "ref_threshold_v",
]);

const record = (value: unknown): value is Json =>
  typeof value === "object" && value !== null && !Array.isArray(value);

const written = (value: unknown, write: Write): string =>
  typeof value === "number" ? write(value) : anyText(value);

const EDGE_COLUMNS = ["Edges", "High", "Shortest high", "Shortest low"] as const;

/** One line for each pin, or for the one analog channel. */
function edgeTable(channels: unknown): Table | null {
  if (!Array.isArray(channels) || !channels.every(record)) return null;
  const analog = channels.some((channel) => channel["pin"] === undefined);
  const missing = channels.some((channel) =>
    ["min_high_pulse_ns", "min_low_pulse_ns"].some((field) => channel[field] === null),
  );
  return {
    note: missing ? `${NONE}: no complete pulse` : undefined,
    columns: [analog ? "Channel" : "Pin", ...EDGE_COLUMNS],
    rows: channels.map((channel) => [
      anyText(channel["name"] ?? null),
      written(channel["total_edges"] ?? null, formatCount),
      written(channel["duty_cycle_pct"] ?? null, percent),
      written(channel["min_high_pulse_ns"] ?? null, time),
      written(channel["min_low_pulse_ns"] ?? null, time),
    ]),
  };
}

export function describeMeasurements(plugin: string, measurements: Json): Described {
  const fields = own(KNOWN, plugin) ?? [];
  const table = plugin === "gpio_events" ? edgeTable(measurements["channels"]) : null;
  const alone = measurements["reference_channel"] === null;
  const rows: Row[] = [];
  for (const { field, name, write, why } of fields) {
    const value = measurements[field];
    if (value === undefined || (alone && NEEDS_REFERENCE.has(field))) continue;
    rows.push({
      name,
      value: written(value, write),
      why: value === null ? why : undefined,
    });
  }
  const shown = new Set(fields.map(({ field }) => field));
  for (const [field, value] of Object.entries(measurements)) {
    const silent =
      (fields.length > 0 && SILENT.has(field) && (field !== "channels" || table !== null)) ||
      (field === "clipped" && plugin === "basic_voltage") ||
      (alone && NEEDS_REFERENCE.has(field));
    if (!shown.has(field) && !silent) {
      rows.push({ name: field, value: anyText(value) });
    }
  }
  return { rows: rows.slice(0, MOST_ROWS), table, more: Math.max(0, rows.length - MOST_ROWS) };
}

/** The daemon's warnings, in words for everyone. Others stay as they are. */
const PLAIN: readonly (readonly [RegExp, (...parts: string[]) => string])[] = [
  [
    /^Channel (\w) clipped on (\d+) of (\d+) samples/,
    (channel, clipped, all) =>
      `Channel ${channel} leaves its range in ${clipped} of ${all} samples, so the voltages may be wrong. Choose a larger range and capture again.`,
  ],
  [/^Signal is constant/, () => "The signal does not change, so there are no edges."],
  [/^Insufficient samples/, () => "Too few samples to find edges."],
  [
    /^Insufficient edges/,
    () => "Fewer than two edges of one direction: no period, frequency, or duty cycle.",
  ],
  [/^No complete rising edge/, () => "No complete rising edge, so there is no rise time."],
  [/^No complete falling edge/, () => "No complete falling edge, so there is no fall time."],
  [
    /^Cannot compute delta_t_ns/,
    () => "No rising edge on both channels, so there is no delay or phase.",
  ],
];

const CUT_LIST =
  /^RLE summary for (?:channel )?(\w+) truncated to max_rle_events \((\d+)\); total events: \d+/;

/**
 * A shortened event list is no warning: counts and times are complete. Those are named in one quiet
 * line beside the raw result; the rest stays.
 */
export function sortWarnings(all: readonly string[]): {
  readonly warnings: readonly string[];
  readonly cut: string | null;
} {
  const names: string[] = [];
  const warnings = all.filter((warning) => {
    const name = CUT_LIST.exec(warning)?.[1];
    if (name !== undefined) names.push(name);
    return name === undefined;
  });
  const which = names.length === 1 ? "The event list" : "The event lists";
  const cut =
    names.length === 0
      ? null
      : `${which} of ${names.join(", ")} ${names.length === 1 ? "stops" : "stop"} early here; counts and times cover everything.`;
  return { warnings, cut };
}

export function plainWarning(warning: string): string {
  for (const [pattern, say] of PLAIN) {
    const found = pattern.exec(warning);
    if (found !== null) return say(...found.slice(1));
  }
  return warning;
}

function paramText(name: string, value: ParamValue): string {
  if (Array.isArray(value)) return value.map((pin) => `D${pin}`).join(", ");
  if (typeof value === "boolean") return value ? "yes" : "no";
  if (typeof value === "number") {
    const unit = paramUnit(name);
    return `${signed(String(value))}${unit === undefined ? "" : ` ${unit}`}`;
  }
  return optionText(name, value as string);
}

/** What was measured: the capture and its window, then every input that was sent. */
export function describeRequest(request: Request): readonly [string, string] {
  const { window, params, plugin } = request;
  const range =
    window === null
      ? "whole capture"
      : `${formatExactTime(window.tStartNs)} to ${formatExactTime(window.tEndNs)}`;
  const inputs = Object.entries(params)
    // The channel first: it says most.
    .sort(([a], [b]) => Number(b === "channel") - Number(a === "channel"))
    .map(([name, value]) => `${paramLabel(name)} ${paramText(name, value)}`);
  if (plugin === "gpio_events" && params["source"] !== "analog" && params["pins"] === undefined) {
    inputs.push("All captured pins");
  }
  const capture = `Capture ${formatClock(request.capturedAtNs)} ${request.captureId}, ${range}`;
  return [capture, inputs.join(" · ")];
}

/** The result as text for a report. */
export function resultText(
  heading: readonly string[],
  { rows, table, more }: Described,
  warnings: readonly string[],
): string {
  const lines = heading.filter(Boolean);
  lines.push(...rows.map((row) => `${row.name}: ${row.value}${row.why ? ` (${row.why})` : ""}`));
  if (more > 0) lines.push(`${more} more fields in the raw result`);
  if (table !== null) {
    lines.push(...[table.columns, ...table.rows].map((cells) => cells.join("\t")));
    if (table.note !== undefined) lines.push(table.note);
  }
  lines.push(...warnings.map((warning) => `Warning: ${plainWarning(warning)}`));
  // Spreadsheets do not read the typographic minus sign as part of a number.
  return lines.join("\n").replaceAll("−", "-");
}

const LONGEST_LIST = 20;

/** JSON as text; null if it is nested too deeply to be written. */
export function writtenJson(value: unknown, short = false): string | null {
  const cut = (_key: string, part: unknown): unknown =>
    Array.isArray(part) && part.length > LONGEST_LIST
      ? [...part.slice(0, LONGEST_LIST), `… ${part.length - LONGEST_LIST} more`]
      : part;
  try {
    // Long lists are cut in the page, and whole in the copy.
    return JSON.stringify(value, short ? cut : undefined, 2);
  } catch {
    return null;
  }
}
