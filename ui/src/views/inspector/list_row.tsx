import type { JSX } from "solid-js";

/** Fits two lines of text and a touch-sized button. */
export const ROW_HEIGHT = 56;

export function ListRow(props: {
  readonly title: JSX.Element;
  readonly subtitle: JSX.Element;
  /** The one on screen now. */
  readonly current?: boolean;
  readonly children: JSX.Element;
}): JSX.Element {
  return (
    <div
      class={`flex h-full items-center gap-2.5 border-b border-b-border-subtle border-l-3 pr-3 pl-[17px] ${props.current ? "border-l-accent bg-accent/12" : "border-l-transparent"}`}
      aria-current={props.current ? "true" : undefined}
    >
      <div class="min-w-0 flex-1">
        <p class="truncate">{props.title}</p>
        <p class="truncate text-xs text-text-muted">{props.subtitle}</p>
      </div>
      {props.children}
    </div>
  );
}
