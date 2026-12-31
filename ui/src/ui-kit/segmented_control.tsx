import { For, type JSX, Show } from "solid-js";

export interface SegmentOption<T extends string> {
  readonly value: T;
  readonly label: string;
  /** Follows the label, for example a countdown. Screen readers do not read it. */
  readonly suffix?: string | undefined;
}

export interface SegmentedControlProps<T extends string> {
  /** Name of the group for screen readers. */
  readonly label: string;
  readonly options: readonly SegmentOption<T>[];
  readonly value: T;
  readonly onSelect: (value: T) => void;
  readonly disabled?: boolean | undefined;
  /** Why it is disabled; shown as a tooltip. */
  readonly title?: string | undefined;
  /** Set while it cannot act: see `Button`. */
  readonly unavailable?: (() => void) | undefined;
}

const SEGMENT =
  "relative inline-flex h-control min-w-(--scope-control-size) items-center justify-center gap-1.5 px-2 whitespace-nowrap " +
  "cursor-pointer text-text-secondary not-disabled:hover:text-text-primary " +
  "disabled:cursor-not-allowed disabled:opacity-50 " +
  "data-unavailable:cursor-not-allowed data-unavailable:opacity-50 " +
  "aria-pressed:font-semibold aria-pressed:text-accent aria-pressed:not-disabled:hover:text-accent " +
  // The selection mark: colour alone is not enough.
  "after:absolute after:inset-x-2 after:bottom-[3px] after:h-0.5 aria-pressed:after:bg-accent " +
  "not-first:before:absolute not-first:before:left-0 not-first:before:h-2/5 not-first:before:border-l not-first:before:border-text-muted/60";

export interface ToggleButtonProps {
  readonly pressed: boolean;
  readonly onToggle: () => void;
  /** Set while it cannot act: see `Button`. */
  readonly unavailable?: (() => void) | undefined;
  readonly title: string;
  readonly children: JSX.Element;
}

/** One choice that is on or off, marked like a chosen segment. */
export function ToggleButton(props: ToggleButtonProps): JSX.Element {
  return (
    <button
      type="button"
      class={`${SEGMENT} flex-none`}
      aria-pressed={props.pressed}
      aria-disabled={props.unavailable ? "true" : undefined}
      data-unavailable={props.unavailable ? "" : undefined}
      title={props.title}
      onClick={() => (props.unavailable ?? props.onToggle)()}
    >
      {props.children}
    </button>
  );
}

/** Flat group without a box, with thin separators between the choices. */
export function SegmentedControl<T extends string>(props: SegmentedControlProps<T>): JSX.Element {
  return (
    // biome-ignore lint/a11y/useSemanticElements: a fieldset would need a visible legend.
    <div role="group" aria-label={props.label} class="inline-flex flex-none">
      <For each={props.options.map((option) => option.value)}>
        {(value) => {
          const option = () => props.options.find((candidate) => candidate.value === value);
          return (
            <button
              type="button"
              class={SEGMENT}
              aria-pressed={props.value === value}
              disabled={props.disabled}
              title={props.title}
              aria-disabled={props.unavailable ? "true" : undefined}
              data-unavailable={props.unavailable ? "" : undefined}
              onClick={() => (props.unavailable ? props.unavailable() : props.onSelect(value))}
            >
              {option()?.label}
              <Show when={option()?.suffix}>
                {(suffix) => (
                  <span class="font-mono" aria-hidden="true">
                    {suffix()}
                  </span>
                )}
              </Show>
            </button>
          );
        }}
      </For>
    </div>
  );
}
