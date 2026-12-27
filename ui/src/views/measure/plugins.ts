import type { ParamValue } from "./schema";

/** What the form knows about the plugins that come with scoped. Others work from their schema. */

export interface KnownPlugin {
  readonly name: string;
  /** The inputs that a normal user needs, in this order; the rest is under "More options". */
  readonly first: readonly string[];
  /** False for an input that the plugin refuses with the present choices. */
  readonly takes?: (param: string, value: (name: string) => ParamValue | null) => boolean;
}

const ANALOG_ONLY = new Set(["channel", "v_low", "v_high"]);

export const KNOWN_PLUGINS: Readonly<Record<string, KnownPlugin>> = {
  basic_voltage: { name: "Voltage", first: ["channel"] },
  timing_edges: { name: "Timing", first: ["channel"] },
  gpio_events: {
    name: "Digital edges",
    first: ["source", "pins", "channel", "v_low", "v_high"],
    takes(param, value) {
      const analog = value("source") === "analog";
      if (param === "pins") return !analog;
      return ANALOG_ONLY.has(param) ? analog : true;
    },
  },
};

/** A look-up by a name from the daemon, which may be one that every object has. */
export const own = <T>(table: Readonly<Record<string, T>>, key: string): T | undefined =>
  Object.hasOwn(table, key) ? table[key] : undefined;

export const pluginName = (id: string): string => own(KNOWN_PLUGINS, id)?.name ?? id;

const LABELS: Readonly<Record<string, string>> = {
  channel: "Channel",
  reference_channel: "Reference channel",
  threshold_v: "Threshold",
  ref_threshold_v: "Reference threshold",
  hysteresis_v: "Hysteresis",
  low_pct: "Rise and fall from",
  high_pct: "Rise and fall to",
  source: "Read from",
  pins: "Pins",
  v_low: "Lower threshold",
  v_high: "Upper threshold",
  max_rle_events: "Longest event list",
};

export const paramLabel = (name: string): string => own(LABELS, name) ?? name;

export const paramUnit = (name: string): string | undefined => {
  if (name.endsWith("_v") || name === "v_low" || name === "v_high") return "V";
  if (name.endsWith("_pct")) return "%";
  if (name.endsWith("_ns")) return "ns";
  return name.endsWith("_hz") ? "Hz" : undefined;
};

/** Choices in words. */
export const optionText = (param: string, option: string | number): string => {
  if (param === "source" && option === "digital") return "Digital pins";
  if (param === "source" && option === "analog") return "Analog channel";
  return String(option);
};
