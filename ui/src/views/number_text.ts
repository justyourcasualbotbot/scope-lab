import { type Accessor, createSignal } from "solid-js";

/** Numbers typed as text: what is usable, and what happens to text that is not. */

export interface NumberRule {
  readonly min?: number | undefined;
  readonly max?: number | undefined;
  readonly integer?: boolean;
  /** The limit itself is not allowed. */
  readonly exclusiveMin?: boolean;
  readonly exclusiveMax?: boolean;
  /** Taken as typed: not rounded, with a sign or an exponent where the limits allow it. */
  readonly exact?: boolean;
  /** Empty is allowed, and means null. */
  readonly optional?: boolean;
  /** Typed number per stored value, such as 100 for a ratio typed in percent. Limits are typed ones. */
  readonly factor?: number;
  /** How limits are written in messages. */
  readonly write?: (value: number) => string;
}

export type ParsedNumber = { readonly value: number | null } | { readonly error: string };

/** The finest step of any number field; shown numbers are rounded to it. */
const FINEST = 1e-6;

/** Rounded to the decimals of a step, so that no `0.30000000000000004` is sent. */
export function roundTo(value: number, step: number): number {
  const decimals = Math.max(0, -Math.floor(Math.log10(step) + 1e-9));
  // `+ 0` turns -0 into 0.
  return Number(value.toFixed(Math.min(12, decimals))) + 0;
}

export const writeNumber = (value: number | null, exact = false): string =>
  value === null ? "" : String(exact ? value : roundTo(value, FINEST));

/** What is wrong with a number that lies outside its limits; null if it does not. */
export function limitProblem(value: number, rule: NumberRule): string | null {
  const { min, max, write = String, exclusiveMin, exclusiveMax } = rule;
  const low = min === undefined || (exclusiveMin ? value > min : value >= min);
  const high = max === undefined || (exclusiveMax ? value < max : value <= max);
  if (low && high) return null;
  if (min !== undefined && max !== undefined) {
    const between = exclusiveMin || exclusiveMax ? ", not equal to either" : "";
    return `Between ${write(min)} and ${write(max)}${between}.`;
  }
  if (min !== undefined) return `${exclusiveMin ? "More than" : "At least"} ${write(min)}.`;
  return `${exclusiveMax ? "Less than" : "At most"} ${write(max as number)}.`;
}

const TOO_LARGE = "This number is too large.";
const isUsable = (value: number, rule: NumberRule): boolean =>
  rule.integer ? Number.isSafeInteger(value) : Number.isFinite(value);

function parseExact(plain: string, rule: NumberRule): ParsedNumber {
  const signed = rule.min === undefined || rule.min < 0;
  if (rule.integer && !(signed ? /^[+-]?\d+$/ : /^\d+$/).test(plain)) {
    return { error: "Type a whole number without separators." };
  }
  if (!/^[+-]?(\d+(\.\d*)?|\.\d+)([eE][+-]?\d+)?$/.test(plain)) {
    return { error: "Enter a number." };
  }
  const value = Number(plain) + 0;
  if (!isUsable(value, rule)) return { error: TOO_LARGE };
  const error = limitProblem(value, rule);
  return error === null ? { value } : { error };
}

/** Accepts `,` and `.` for decimals, and the long minus sign that the page itself writes. */
export function parseNumber(text: string, rule: NumberRule): ParsedNumber {
  const plain = text.trim().replace("−", "-").replace(",", ".");
  if (plain === "") return rule.optional ? { value: null } : { error: "Enter a number." };
  if (rule.exact) return parseExact(plain, rule);
  // In a whole number a separator would mean thousands to some and decimals to others. A number
  // below the limits is told the limits.
  const below = /^-\d+$/.test(plain) && limitProblem(Number(plain), rule) !== null;
  if (rule.integer && !below && !/^\d+$/.test(plain)) {
    return { error: "Type a whole number without separators." };
  }
  if (!/^[+-]?(\d+(\.\d*)?|\.\d+)$/.test(plain)) return { error: "Enter a number." };
  const typed = Number(plain);
  if (!isUsable(typed, rule)) return { error: TOO_LARGE };
  // Before rounding: a number beyond its limit must not be rounded into it.
  const error = limitProblem(typed, rule);
  if (error !== null) return { error };
  const value = roundTo(typed, FINEST);
  // Finer than what can be typed, so that 7 % is 0.07 and not 0.07000000000000002.
  return { value: rule.factor === undefined ? value : roundTo(value / rule.factor, 1e-8) };
}

/** One number and the text typed for it. The owner outlives the field on the screen. */
export interface NumberBinding {
  readonly rule: Accessor<NumberRule>;
  /** In the units that are typed. */
  readonly value: Accessor<number | null>;
  /** Text that is not usable, and so did not become the value; null if there is none. */
  readonly refused: Accessor<string | null>;
  /** The user enters the field: what is typed from now on is one new text. */
  readonly begin: () => void;
  readonly type: (text: string) => void;
  /** A value that is known to be usable, from the arrow keys. */
  readonly set: (value: number) => void;
}

/** A number that stands alone, such as a choice of this browser. It blocks nothing else. */
export function createNumber(options: {
  readonly rule: NumberRule;
  readonly value: Accessor<number | null>;
  readonly set: (value: number | null) => void;
}): NumberBinding {
  const [refused, setRefused] = createSignal<string | null>(null);
  /** From before typing began: the usable beginning of a refused text was never meant. */
  let before: { readonly value: number | null } | null = null;
  return {
    rule: () => options.rule,
    value: options.value,
    refused,
    begin() {
      if (refused() === null) before = null;
    },
    type(text) {
      before ??= { value: options.value() };
      const parsed = parseNumber(text, options.rule);
      setRefused("error" in parsed ? text : null);
      options.set("error" in parsed ? before.value : parsed.value);
    },
    set(value) {
      before = null;
      setRefused(null);
      options.set(value);
    },
  };
}
