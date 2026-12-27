import { type Accessor, createSignal } from "solid-js";

/** Numbers typed as text: what is usable, and what happens to text that is not. */

export interface NumberRule {
  readonly min?: number | undefined;
  readonly max?: number | undefined;
  readonly integer?: boolean;
  /** Empty is allowed, and means null. */
  readonly optional?: boolean;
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

export const writeNumber = (value: number | null): string =>
  value === null ? "" : String(roundTo(value, FINEST));

/** What is wrong with a number that lies outside its limits; null if it does not. */
export function limitProblem(value: number, rule: NumberRule): string | null {
  const { min, max, write = String } = rule;
  if ((min === undefined || value >= min) && (max === undefined || value <= max)) return null;
  if (min !== undefined && max !== undefined) return `Between ${write(min)} and ${write(max)}.`;
  return min !== undefined ? `At least ${write(min)}.` : `At most ${write(max as number)}.`;
}

/** Accepts `,` and `.` for decimals, and the long minus sign that the page itself writes. */
export function parseNumber(text: string, rule: NumberRule): ParsedNumber {
  const plain = text.trim().replace("−", "-").replace(",", ".");
  if (plain === "") return rule.optional ? { value: null } : { error: "Enter a number." };
  // In a whole number a separator would mean thousands to some and decimals to others.
  if (rule.integer && !/^\d+$/.test(plain)) {
    return { error: "Type a whole number without separators." };
  }
  if (!/^[+-]?(\d+(\.\d*)?|\.\d+)$/.test(plain)) return { error: "Enter a number." };
  const value = roundTo(Number(plain), FINEST);
  const error = limitProblem(value, rule);
  return error === null ? { value } : { error };
}

/** One number and the text typed for it. The owner outlives the field on the screen. */
export interface NumberBinding {
  readonly rule: Accessor<NumberRule>;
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
