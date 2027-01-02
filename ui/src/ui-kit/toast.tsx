import { type JSX, Show } from "solid-js";

/** A short message after something worked. Problems never use this. The page places it. */
export function Toast(props: { readonly message: string | null }): JSX.Element {
  return (
    <div role="status" class="scope-toasts pointer-events-none z-40">
      <Show when={props.message}>
        {(message) => (
          <p class="scope-toast rounded-control border border-l-3 border-border-control border-l-live bg-bg-surface px-3.5 py-2.5 [overflow-wrap:anywhere]">
            {message()}
          </p>
        )}
      </Show>
    </div>
  );
}
