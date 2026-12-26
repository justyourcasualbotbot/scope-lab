import type { JSX } from "solid-js";

export interface BadgeProps {
  readonly children: JSX.Element;
  /** `outline` is dashed and in the warning colour, for example for simulated signals. */
  readonly variant?: "solid" | "outline";
  readonly title?: string;
  readonly class?: string;
}

export function Badge(props: BadgeProps): JSX.Element {
  const look = (): string =>
    props.variant === "outline"
      ? "border border-dashed border-warning text-warning"
      : "border border-transparent bg-text-muted/20 text-text-secondary";
  return (
    <span
      class={`inline-block flex-none whitespace-nowrap rounded-[3px] px-1.5 text-[10.5px] leading-[18px] font-semibold tracking-wide ${look()} ${props.class ?? ""}`}
      title={props.title}
    >
      {props.children}
    </span>
  );
}
