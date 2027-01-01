import type { JSX } from "solid-js";

/** Scrolling area of a tab. */
export function TabBody(props: { readonly children: JSX.Element }): JSX.Element {
  return (
    <div
      data-tab-body=""
      // A scrolling area must be reachable by keyboard.
      tabindex="0"
      class="flex min-h-0 flex-1 flex-col overflow-y-auto overscroll-contain pr-4 pl-5 pt-2.5 pb-5 [scrollbar-gutter:stable] [scrollbar-width:thin] focus-visible:-outline-offset-2!"
    >
      {props.children}
    </div>
  );
}
