import type { JSX } from "solid-js";

/** Fits a line of text above a touch-sized button. */
export const ROW_HEIGHT = 72;

export function ListRow(props: {
  /** Gets the whole width: a date and a time must stay readable beside marks and buttons. */
  readonly title: JSX.Element;
  readonly subtitle: JSX.Element;
  /** The one on screen now. */
  readonly current?: boolean;
  readonly children: JSX.Element;
}): JSX.Element {
  return (
    <div
      class={`grid h-full grid-cols-[minmax(0,1fr)_auto] content-center items-center gap-x-2.5 border-b border-b-border-subtle border-l-3 pr-3 pl-[17px] ${props.current ? "border-l-accent bg-accent/12" : "border-l-transparent"}`}
      aria-current={props.current ? "true" : undefined}
    >
      <p class="col-span-2 truncate">{props.title}</p>
      <div class="min-w-0 truncate text-xs text-text-muted">{props.subtitle}</div>
      <div class="flex items-center gap-2.5">{props.children}</div>
    </div>
  );
}
