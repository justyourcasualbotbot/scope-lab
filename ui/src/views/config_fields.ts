import type { ApiWire, CommonWire } from "../types/index";
import { formatVoltSetting } from "./format";
import { type NumberRule, roundTo } from "./number_text";

/**
 * The settings as a flat list of fields, so that the form can keep single edits on top of whatever
 * configuration is active. Also the rules that follow from the settings alone.
 */

export type AcquisitionConfig = CommonWire.AcquisitionConfig;

/** `channels.A.range_mv`, `digital_ports.PORT0.enabled`, `trigger.source`, `num_samples`. */
export type FieldPath =
  | `channels.${ApiWire.AnalogChannelId}.${keyof CommonWire.ChannelConfig}`
  | `digital_ports.${ApiWire.DigitalPortId}.${keyof CommonWire.DigitalPortConfig}`
  | `trigger.${keyof CommonWire.TriggerConfig}`
  | "sample_rate_hz"
  | "num_samples"
  | "resolution_bits"
  | "pre_trigger_ratio";

export type FieldValue = string | number | boolean | undefined;
/** What the user chose, by field. */
export type Edits = ReadonlyMap<FieldPath, FieldValue>;

/** The object that a path lies in, and its key there. */
function locate(
  config: AcquisitionConfig,
  path: FieldPath,
): { target: Record<string, FieldValue> | undefined; key: string } {
  const [head = "", second = "", third = ""] = path.split(".");
  if (head === "trigger") {
    return { target: config.trigger as unknown as Record<string, FieldValue>, key: second };
  }
  if (head === "channels" || head === "digital_ports") {
    const target =
      head === "channels"
        ? config.channels.find((entry) => entry.channel === second)
        : config.digital_ports.find((entry) => entry.port === second);
    return { target: target as Record<string, FieldValue> | undefined, key: third };
  }
  return { target: config as unknown as Record<string, FieldValue>, key: head };
}

export function readField(config: AcquisitionConfig, path: FieldPath): FieldValue {
  const { target, key } = locate(config, path);
  return target?.[key];
}

export function writeField(config: AcquisitionConfig, path: FieldPath, value: FieldValue): void {
  const { target, key } = locate(config, path);
  if (target === undefined) return;
  if (value === undefined) delete target[key];
  else target[key] = value;
}

export function copyConfig(config: AcquisitionConfig): AcquisitionConfig {
  return {
    ...config,
    channels: config.channels.map((channel) => ({ ...channel })),
    digital_ports: config.digital_ports.map((port) => ({ ...port })),
    trigger: { ...config.trigger },
  };
}

function pathsOf(config: AcquisitionConfig): FieldPath[] {
  const { channels, digital_ports: ports, trigger, ...rest } = config;
  return [
    ...Object.keys(rest),
    ...Object.keys(trigger).map((key) => `trigger.${key}`),
    ...channels.flatMap((entry) =>
      Object.keys(entry).map((key) => `channels.${entry.channel}.${key}`),
    ),
    ...ports.flatMap((entry) =>
      Object.keys(entry).map((key) => `digital_ports.${entry.port}.${key}`),
    ),
  ] as FieldPath[];
}

/** The fields in which two configurations differ. */
export function differences(a: AcquisitionConfig, b: AcquisitionConfig): FieldPath[] {
  const paths = new Set([...pathsOf(a), ...pathsOf(b)]);
  return [...paths].filter((path) => readField(a, path) !== readField(b, path));
}

const NAMES: Readonly<Record<string, string>> = {
  sample_rate_hz: "Sample rate",
  num_samples: "Samples",
  resolution_bits: "Resolution",
  "trigger.source": "Trigger source",
  "trigger.mode": "Trigger mode",
  "trigger.direction": "Trigger edge",
  "trigger.threshold_v": "Trigger level",
  "trigger.digital_pin": "Trigger pin",
  "trigger.auto_trigger_ms": "Trigger by itself after",
  pre_trigger_ratio: "Trigger position",
  range_mv: "range",
  coupling: "coupling",
  probe_attenuation: "probe",
  threshold_v: "threshold",
};

/** What the form calls a field, for messages away from it: `Channel A range`. */
export function fieldName(path: FieldPath): string {
  const [head = "", id = "", key = ""] = path.split(".");
  const whole = NAMES[path];
  if (whole !== undefined) return whole;
  return `${head === "channels" ? `Channel ${id}` : id} ${NAMES[key] ?? ""}`.trim();
}

/** The first of the eight pins of a port; null for any other source. */
export const firstPin = (source: CommonWire.TriggerSource): number | null =>
  source === "PORT0" ? 0 : source === "PORT1" ? 8 : null;

export interface LevelLimits {
  readonly min: number;
  readonly max: number;
}

export const isAnalog = (source: CommonWire.TriggerSource): source is ApiWire.AnalogChannelId =>
  source === "A" || source === "B" || source === "C" || source === "D";

/**
 * The trigger levels that the range of the source channel holds, in volts at the probe tip.
 * Null for a source that is no analog channel.
 */
export function levelLimits(config: AcquisitionConfig): LevelLimits | null {
  const channel = config.channels.find((entry) => entry.channel === config.trigger.source);
  if (channel === undefined) return null;
  const probe = channel.probe_attenuation;
  const center = channel.offset_v * probe;
  const half = (channel.range_mv / 1000) * probe;
  // In whole microvolts, inwards, so that the limit that a message names can be typed. Without the
  // noise of the multiplication first, or a round limit would lose one.
  return {
    min: roundTo(Math.ceil(roundTo((center - half) * 1e6, 1e-3)) / 1e6, 1e-6),
    max: roundTo(Math.floor(roundTo((center + half) * 1e6, 1e-3)) / 1e6, 1e-6),
  };
}

/** What can be typed into a number field of the settings; null for a field that is no such one. */
export function settingRule(
  path: FieldPath,
  config: AcquisitionConfig,
  caps: ApiWire.CapabilitiesResponse | null,
): NumberRule | null {
  if (path === "num_samples") {
    return { integer: true, min: 1, max: caps?.max_samples_per_capture };
  }
  if (path === "trigger.auto_trigger_ms") {
    return { integer: true, min: 0, max: caps?.auto_trigger_ms_max };
  }
  if (path === "pre_trigger_ratio") {
    return { min: 0, max: 100, factor: 100, write: (percent) => `${percent} %` };
  }
  if (path === "trigger.threshold_v") {
    return { ...levelLimits(config), write: formatVoltSetting };
  }
  if (path.startsWith("digital_ports.") && path.endsWith(".threshold_v")) {
    return {
      min: caps?.digital_logic_threshold_min_v,
      max: caps?.digital_logic_threshold_max_v,
      write: formatVoltSetting,
    };
  }
  return null;
}

/** A field, or a group of fields, that a problem is shown next to. */
export type ProblemPlace = FieldPath | "inputs";
export type FieldProblems = Readonly<Partial<Record<ProblemPlace, string>>>;

/** What can be seen to be wrong without asking the daemon. */
export function localProblems(config: AcquisitionConfig): FieldProblems {
  const { channels, digital_ports: ports, trigger } = config;
  const problems: Partial<Record<ProblemPlace, string>> = {};
  if (!channels.some((entry) => entry.enabled) && !ports.some((entry) => entry.enabled)) {
    problems.inputs = "Switch on at least one channel or digital port.";
  }
  if (trigger.mode !== "none") {
    const input = isAnalog(trigger.source)
      ? channels.find((entry) => entry.channel === trigger.source)
      : ports.find((entry) => entry.port === trigger.source);
    if (input !== undefined && !input.enabled) {
      const name = isAnalog(trigger.source) ? `Channel ${trigger.source}` : trigger.source;
      problems["trigger.source"] = `${name} is off. Switch it on, or choose another source.`;
    }
  }
  return problems;
}

/** Where the form can mark what the daemon refused, by the end of the path. */
const MARKABLE =
  /^(sample_rate_hz|num_samples|resolution_bits|pre_trigger_ratio|trigger\.(source|mode|direction|threshold_v|digital_pin|auto_trigger_ms)|channels\.[A-D]\.(enabled|range_mv|coupling|probe_attenuation)|digital_ports\.PORT[01]\.(enabled|threshold_v))$/;

const REFUSED: Readonly<Record<string, string>> = {
  sample_rate_hz:
    "Too fast for this many channels and this resolution. Choose a lower sample rate.",
  num_samples: "Too many samples for the oscilloscope. Choose fewer.",
  "trigger.auto_trigger_ms": "Too long for the oscilloscope. Enter a shorter time.",
};

/** Fields that the form shows only for some trigger settings. */
function shown(trigger: CommonWire.TriggerConfig, path: string): boolean {
  if (path === "trigger.auto_trigger_ms") return trigger.mode === "auto";
  if (path === "trigger.digital_pin") return firstPin(trigger.source) !== null;
  if (path === "trigger.threshold_v") return firstPin(trigger.source) === null;
  return true;
}

/**
 * The problem of the field that the daemon named, for example `channels[1].range_mv` of the sent
 * configuration. Empty without a name, or for a field that the form does not show.
 */
export function refusedField(config: AcquisitionConfig, named: string | undefined): FieldProblems {
  const path = (named ?? "").replace(
    /^(channels|digital_ports)\[(\d+)\]/,
    (_, list: "channels" | "digital_ports", index: string) => {
      const entry =
        list === "channels"
          ? config.channels[Number(index)]?.channel
          : config.digital_ports[Number(index)]?.port;
      return `${list}.${entry}`;
    },
  );
  if (!MARKABLE.test(path) || !shown(config.trigger, path)) return {};
  return { [path]: REFUSED[path] ?? "The oscilloscope does not take this value." };
}
