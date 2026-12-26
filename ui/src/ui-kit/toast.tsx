import { type JSX, Show } from "solid-js";

/** A short message after something worked. Problems never use this. */
export function Toast(props: { readonly message: string | null }): JSX.Element {
  return (
    <div
      role="status"
      class="pointer-events-none fixed right-4 bottom-4 z-40 max-w-[calc(100vw-32px)]"
    >
      <Show when={props.message}>
        {(message) => (
          <p class="rounded-control border border-l-3 border-border-control border-l-live bg-bg-surface px-3.5 py-2.5">
            {message()}
          </p>
        )}
      </Show>
    </div>
  );
}
