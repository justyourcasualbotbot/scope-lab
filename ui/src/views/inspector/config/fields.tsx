import { createEffect, createUniqueId, For, type JSX, Show, splitProps } from "solid-js";
import "./config.css";

/** The parts that every group of the settings form is built from. */

export const CONTROL =
  "h-control min-w-0 rounded-control border border-border-control bg-bg-canvas text-input text-text-primary " +
  "disabled:cursor-not-allowed disabled:opacity-60 aria-invalid:border-problem";

export function Group(props: {
  readonly title: string;
  readonly disabled?: boolean;
  readonly problem?: string | undefined;
  readonly children: JSX.Element;
}): JSX.Element {
  const problemId = createUniqueId();
  return (
    <fieldset
      class="scope-group mb-5 min-w-0"
      disabled={props.disabled}
      aria-describedby={props.problem === undefined ? undefined : problemId}
    >
      <legend class="mb-1.5 font-semibold">{props.title}</legend>
      <div class="flex flex-col gap-control-gap">{props.children}</div>
      <Problem id={problemId} text={props.problem} />
    </fieldset>
  );
}

/** Stays in the page, so that a new message is announced. */
export function Problem(props: {
  readonly id: string;
  readonly text: string | null | undefined;
  readonly tone?: "problem" | "note";
}): JSX.Element {
  return (
    <p
      id={props.id}
      aria-live="polite"
      class={`text-xs ${props.tone === "note" ? "text-warning" : "text-problem"} ${props.text ? "mt-1" : ""}`}
    >
      {props.text}
    </p>
  );
}

/** A name on the left, its control on the right, and what is wrong with it below. */
export function Row(props: {
  readonly name: string;
  readonly for?: string;
  readonly problem?: string | undefined;
  readonly problemId?: string;
  readonly children: JSX.Element;
}): JSX.Element {
  return (
    <div class="min-w-0">
      <div class="flex min-h-control flex-wrap items-center justify-between gap-x-3">
        <Show when={props.for} fallback={<span class="text-text-secondary">{props.name}</span>}>
          <label class="text-text-secondary" for={props.for}>
            {props.name}
          </label>
        </Show>
        <div class="flex min-w-0 items-center gap-2">{props.children}</div>
      </div>
      <Show when={props.problemId}>{(id) => <Problem id={id()} text={props.problem} />}</Show>
    </div>
  );
}

type Choice = string | number;

export interface SelectProps<T extends Choice>
  extends Omit<JSX.SelectHTMLAttributes<HTMLSelectElement>, "value" | "onChange" | "children"> {
  readonly value: T;
  readonly options: readonly T[];
  readonly text?: (option: T) => string;
  readonly onChange: (value: T) => void;
}

export function Select<T extends Choice>(props: SelectProps<T>): JSX.Element {
  const [own, rest] = splitProps(props, ["value", "options", "text", "onChange", "class"]);
  let select: HTMLSelectElement | undefined;
  // After the options are there: a value set earlier would not find its option.
  createEffect(() => {
    const value = String(own.value);
    if (own.options.length > 0 && select !== undefined) select.value = value;
  });
  return (
    <select
      ref={select}
      {...rest}
      class={`${CONTROL} pr-1 pl-2 ${own.class ?? ""}`}
      onChange={(event) => {
        const chosen = own.options.find((option) => String(option) === event.currentTarget.value);
        if (chosen !== undefined) own.onChange(chosen);
        // What was not taken, or is asked about first, does not stay chosen.
        event.currentTarget.value = String(own.value);
      }}
    >
      <For each={own.options}>
        {(option) => <option value={String(option)}>{own.text?.(option) ?? String(option)}</option>}
      </For>
    </select>
  );
}

/** A checkbox whose whole label can be pressed. */
export function Check(props: {
  readonly checked: boolean;
  readonly onChange: (checked: boolean) => void;
  readonly label?: string;
  readonly disabled?: boolean;
  /** The ID of the text that says what is wrong with it, if something is. */
  readonly problemId?: string | undefined;
  readonly children: JSX.Element;
}): JSX.Element {
  return (
    <label class="flex min-h-control min-w-control cursor-pointer items-center gap-2 has-disabled:cursor-not-allowed">
      <input
        type="checkbox"
        class="size-4 flex-none accent-(--scope-accent)"
        aria-label={props.label}
        aria-invalid={props.problemId !== undefined}
        aria-describedby={props.problemId}
        checked={props.checked}
        disabled={props.disabled}
        onChange={(event) => props.onChange(event.currentTarget.checked)}
      />
      {props.children}
    </label>
  );
}
