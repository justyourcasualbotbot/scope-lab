import { batch, createSignal, createUniqueId, type JSX, Show } from "solid-js";
import {
  limitProblem,
  type NumberBinding,
  parseNumber,
  roundTo,
  writeNumber,
} from "../../number_text";
import { CONTROL, Problem, Row } from "./fields";

export interface NumberFieldProps {
  readonly name: string;
  /** The number, its limits, and the text that was refused. */
  readonly number: NumberBinding;
  /** Of the arrow keys; Shift takes ten. */
  readonly step: number;
  readonly unit?: string | undefined;
  readonly placeholder?: string;
  /** What is wrong with a usable number. */
  readonly problem?: string | undefined;
  /** ID of a note beside the field, read with it. */
  readonly noteId?: string;
  /** Where the arrow keys start while the field is empty, such as the default that it shows. */
  readonly start?: number | undefined;
  /** Without the name in front, for a field that a row already names. */
  readonly bare?: boolean;
  readonly disabled?: boolean;
  readonly class?: string;
}

/**
 * A number typed as text, so that `,` works too and nothing changes under the cursor. Every usable
 * text is taken at once; other text stays, with a message, until it is corrected.
 */
export function NumberField(props: NumberFieldProps): JSX.Element {
  const id = createUniqueId();
  const problemId = `${id}-problem`;
  /** Usable text as it was typed: `2,50`. */
  const [typed, setTyped] = createSignal<string | null>(null);

  function shown(): string {
    const { refused, rule, value } = props.number;
    const text = refused();
    if (text !== null) return text;
    const own = typed();
    const { exact } = rule();
    const written = writeNumber(value(), exact);
    // Not after a change from elsewhere (slider, plot, daemon).
    const parsed = own === null ? null : parseNumber(own, rule());
    const same =
      parsed !== null &&
      "value" in parsed &&
      writeNumber(parsed.value === null ? null : parsed.value * (rule().factor ?? 1), exact) ===
        written;
    return own !== null && same ? own : written;
  }

  function step(direction: number): void {
    const { rule, value, set } = props.number;
    const { min, max } = rule();
    const moved = (value() ?? props.start ?? min ?? 0) + direction * props.step;
    const next = rule().exact ? Number(moved.toPrecision(12)) : roundTo(moved, 1e-6);
    const clamped = Math.min(max ?? next, Math.max(min ?? next, next));
    // A limit that is itself not allowed: the arrow stops in front of it.
    if (limitProblem(clamped, rule()) !== null) return;
    setTyped(null);
    set(clamped);
  }

  const refusal = (): string | undefined => {
    const text = props.number.refused();
    const parsed = text === null ? null : parseNumber(text, props.number.rule());
    return parsed !== null && "error" in parsed ? parsed.error : undefined;
  };
  /** The keyboard for decimals has no minus sign on some phones. */
  const keyboard = (): "numeric" | "decimal" | "text" => {
    const { integer, min, exact } = props.number.rule();
    if (integer) return exact && (min === undefined || min < 0) ? "text" : "numeric";
    return min !== undefined && min >= 0 ? "decimal" : "text";
  };
  const message = (): string | undefined => refusal() ?? props.problem;
  const field = (): JSX.Element => (
    <>
      <input
        id={id}
        type="text"
        inputmode={keyboard()}
        autocomplete="off"
        data-number=""
        class={`${CONTROL} px-2 text-right font-mono ${props.class ?? "w-28"}`}
        aria-label={props.bare ? props.name : undefined}
        aria-invalid={message() !== undefined}
        aria-describedby={message() === undefined ? props.noteId : problemId}
        placeholder={props.placeholder}
        disabled={props.disabled}
        value={shown()}
        onFocus={() => props.number.begin()}
        onInput={(event) => {
          const text = event.currentTarget.value;
          // Together: one alone would write the old value over the text and move the cursor.
          batch(() => {
            setTyped(text);
            props.number.type(text);
          });
        }}
        onBlur={() => setTyped(null)}
        onKeyDown={(event) => {
          const { key, ctrlKey, metaKey, altKey, isComposing } = event;
          // Enter applies: from now on the field shows the number as it is sent.
          if (key === "Enter" && !isComposing) setTyped(null);
          if (ctrlKey || metaKey || altKey) return;
          if (key === "ArrowUp" || key === "ArrowDown") {
            event.preventDefault();
            const tenfold = event.shiftKey ? 10 : 1;
            step((key === "ArrowUp" ? 1 : -1) * tenfold);
          }
        }}
      />
      <Show when={props.unit}>
        <span class="text-text-muted">{props.unit}</span>
      </Show>
    </>
  );

  return (
    <Show
      when={!props.bare}
      fallback={
        <div class="min-w-0">
          <div class="flex items-center gap-2">{field()}</div>
          <Problem id={problemId} text={message()} />
        </div>
      }
    >
      <Row name={props.name} for={id} problem={message()} problemId={problemId}>
        {field()}
      </Row>
    </Show>
  );
}
