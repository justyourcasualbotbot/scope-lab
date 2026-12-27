import type { NumberRule } from "../number_text";

/** The parts of a plugin's `params_schema` that the form understands. Other parts are left out. */

export type ParamValue = string | number | boolean | readonly number[];

interface FieldBase {
  readonly name: string;
  readonly help: string | null;
  readonly required: boolean;
  /** What the plugin takes while the user sets nothing. */
  readonly fallback: ParamValue | null;
}

export type ParamField = FieldBase &
  (
    | { readonly kind: "enum"; readonly options: readonly (string | number)[] }
    | { readonly kind: "number"; readonly rule: NumberRule }
    | { readonly kind: "boolean" }
    | { readonly kind: "pins"; readonly pins: readonly number[] }
  );

export const CHANNELS = ["A", "B", "C", "D"] as const;
const PIN_COUNT = 16;

type Json = Readonly<Record<string, unknown>>;

const record = (value: unknown): Json | null =>
  typeof value === "object" && value !== null && !Array.isArray(value) ? (value as Json) : null;

const finite = (value: unknown): number | undefined =>
  typeof value === "number" && Number.isFinite(value) ? value : undefined;

const isChoice = (value: unknown): value is string | number =>
  typeof value === "string" || finite(value) !== undefined;

function numberRule(part: Json, integer: boolean): NumberRule {
  const min = finite(part["minimum"]);
  const max = finite(part["maximum"]);
  const above = finite(part["exclusiveMinimum"]);
  const below = finite(part["exclusiveMaximum"]);
  return {
    min: above ?? min,
    max: below ?? max,
    exclusiveMin: above !== undefined,
    exclusiveMax: below !== undefined,
    integer,
    optional: true,
    exact: true,
  };
}

/** The pins of an array of pin numbers; null if it is another array. */
function pinsOf(part: Json): number[] | null {
  const items = record(part["items"]);
  const min = finite(items?.["minimum"]);
  const max = finite(items?.["maximum"]);
  if (items?.["type"] !== "integer" || min === undefined || max === undefined) return null;
  if (min < 0 || max >= PIN_COUNT || min > max) return null;
  return Array.from({ length: max - min + 1 }, (_, index) => min + index);
}

function field(name: string, part: Json, required: boolean): ParamField | null {
  const base = {
    name,
    required,
    help: typeof part["description"] === "string" ? part["description"] : null,
  };
  const given = part["default"];
  const fallback = isChoice(given) || typeof given === "boolean" ? given : null;
  const options = part["enum"];
  if (Array.isArray(options)) {
    return options.length > 0 && options.every(isChoice)
      ? { ...base, kind: "enum", options, fallback }
      : null;
  }
  switch (part["type"]) {
    case "number":
    case "integer":
      return {
        ...base,
        kind: "number",
        rule: numberRule(part, part["type"] === "integer"),
        fallback: finite(given) ?? null,
      };
    case "boolean":
      return { ...base, kind: "boolean", fallback };
    case "array": {
      const pins = pinsOf(part);
      return pins === null ? null : { ...base, kind: "pins", pins, fallback: null };
    }
    default:
      return null;
  }
}

export function parseSchema(schema: unknown): ParamField[] {
  const root = record(schema);
  const properties = record(root?.["properties"]);
  if (properties === null) return [];
  const required = Array.isArray(root?.["required"]) ? root["required"] : [];
  return Object.entries(properties).flatMap(([name, value]) => {
    const part = record(value);
    const parsed = part === null ? null : field(name, part, required.includes(name));
    return parsed === null ? [] : [parsed];
  });
}

/** A field whose choices are analog channels. The form offers those of the capture only. */
export const isChannelField = (param: ParamField): boolean =>
  param.kind === "enum" && param.options.every((o) => (CHANNELS as readonly unknown[]).includes(o));
