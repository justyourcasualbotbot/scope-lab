import type { ApiWire } from "../types/index";
import {
  type AcquisitionConfig,
  copyConfig,
  type Edits,
  type FieldPath,
  type FieldValue,
  firstPin,
  levelLimits,
  readField,
  settingRule,
  writeField,
} from "./config_fields";
import { parseNumber } from "./number_text";

/**
 * What the form shows and Apply sends: the active configuration, the user's edits on top, and what
 * follows from both. Only edits are stored; everything else is worked out again on each change, so
 * nothing that the form moved by itself can be mistaken for a choice of the user.
 */

export const LEVEL = "trigger.threshold_v";
export const SOURCE = "trigger.source";
export const PIN = "trigger.digital_pin";
const AUTO = "trigger.auto_trigger_ms";

export interface Effective {
  readonly config: AcquisitionConfig;
  /** The range did not hold the wanted level, so the nearest one stands in for it. */
  readonly levelMoved: boolean;
}

/** Whether an edit means anything here: a pin of another port, for example, does not. */
function applies(config: AcquisitionConfig, path: FieldPath, value?: FieldValue): boolean {
  const first = firstPin(config.trigger.source);
  if (path === PIN) {
    return first !== null && typeof value === "number" && value >= first && value < first + 8;
  }
  if (path === LEVEL) return first === null;
  if (path === AUTO) return config.trigger.mode === "auto";
  return readField(config, path) !== undefined;
}

export function effectiveConfig(active: AcquisitionConfig, edits: Edits): Effective {
  const config = copyConfig(active);
  for (const [path, value] of edits) {
    if (path !== PIN && path !== LEVEL && path !== AUTO) writeField(config, path, value);
  }
  const { trigger } = config;
  if (edits.has(AUTO) && applies(config, AUTO)) writeField(config, AUTO, edits.get(AUTO));

  // Source and pin are one choice: the daemon refuses a pin of another port.
  const first = firstPin(trigger.source);
  const pin = edits.get(PIN);
  if (applies(config, PIN, pin)) {
    writeField(config, PIN, pin);
  } else if (edits.has(SOURCE) && !applies(config, PIN, trigger.digital_pin)) {
    writeField(config, PIN, first ?? undefined);
  }

  // The level has to fit whatever the user changed about it. Otherwise it stays as it is active.
  const input = `channels.${trigger.source as ApiWire.AnalogChannelId}` as const;
  const touched = [LEVEL, SOURCE, `${input}.range_mv`, `${input}.probe_attenuation`] as const;
  if (first !== null || !touched.some((path) => edits.has(path))) {
    return { config, levelMoved: false };
  }
  const wanted = (edits.get(LEVEL) as number | undefined) ?? active.trigger.threshold_v;
  const limits = levelLimits(config);
  const level = limits === null ? wanted : Math.min(limits.max, Math.max(limits.min, wanted));
  trigger.threshold_v = level;
  return { config, levelMoved: level !== wanted };
}

export interface RefusedText {
  readonly text: string;
  /** The edit from before typing began; undefined: there was none. */
  readonly before: FieldValue;
}

export interface DraftState {
  readonly edits: Edits;
  /** Typed text that is no usable value. It is shown, but the value is another one. */
  readonly refused: ReadonlyMap<FieldPath, RefusedText>;
}

export const NO_CHANGES: DraftState = { edits: new Map(), refused: new Map() };

export const isEmpty = (state: DraftState): boolean => state.edits.size + state.refused.size === 0;

/**
 * Checks edits and refused texts against a configuration or limits that changed. Edits that are
 * active now are done. `dropped` names what no longer means anything.
 */
export function reconcile(
  active: AcquisitionConfig,
  caps: ApiWire.CapabilitiesResponse | null,
  state: DraftState,
): DraftState & { readonly dropped: readonly FieldPath[] } {
  const edits = new Map(
    [...state.edits].filter(([path, value]) => readField(active, path) !== value),
  );
  const refused = new Map<FieldPath, RefusedText>();
  const dropped = new Set<FieldPath>();
  const now = (): AcquisitionConfig => effectiveConfig(active, edits).config;

  for (const [path, entry] of state.refused) {
    const config = now();
    const rule = settingRule(path, config, caps);
    const off = path === LEVEL && config.trigger.mode === "none";
    if (rule === null || off || !applies(config, path)) {
      dropped.add(path);
      continue;
    }
    const parsed = parseNumber(entry.text, rule);
    if ("error" in parsed) {
      // What it would go back to is active by now, and so no edit any more.
      const done = entry.before !== undefined && entry.before === readField(active, path);
      refused.set(path, done ? { ...entry, before: undefined } : entry);
    } else if (parsed.value === readField(active, path)) edits.delete(path);
    else edits.set(path, parsed.value ?? undefined);
  }

  const config = now();
  for (const [path, value] of [...edits]) {
    if (!applies(config, path, value)) {
      edits.delete(path);
      dropped.add(path);
    }
  }
  return { edits, refused, dropped: [...dropped] };
}
