import { createUniqueId, type JSX, onCleanup, onMount } from "solid-js";

export interface DialogProps {
  readonly title: string;
  readonly children: JSX.Element;
  /** Esc was pressed. The parent removes the dialog. */
  readonly onClose: () => void;
}

/**
 * Modal while it is mounted. The native element keeps the focus inside, makes the rest of the page
 * inert, and gives the focus back when it closes. Mark the first control with `autofocus`.
 */
export function Dialog(props: DialogProps): JSX.Element {
  const id = createUniqueId();
  let element: HTMLDialogElement | undefined;
  let mounted = true;
  onMount(() => {
    const before = document.activeElement;
    element?.showModal();
    onCleanup(() => {
      mounted = false;
      element?.close();
      if (before instanceof HTMLElement && before.isConnected) {
        before.focus();
      }
    });
  });
  return (
    <dialog
      ref={element}
      aria-labelledby={id}
      // Nearer to the top the smaller the screen, so that a screen keyboard does not cover it.
      class="mx-auto mt-[max(8px,calc(50dvh-300px))] max-h-[calc(100dvh-16px)] w-[min(420px,calc(100vw-32px))] overflow-y-auto overscroll-contain rounded-control border border-border-control bg-bg-surface p-5 text-text-primary backdrop:bg-black/65"
      onKeyDown={(event) => {
        // Browsers ignore a refused `cancel` when Esc is pressed twice, so the key is handled here.
        if (event.key === "Escape") {
          event.preventDefault();
          props.onClose();
        }
      }}
      onClose={() => {
        // Closed by the browser, for example with the back gesture of a phone.
        if (mounted) {
          props.onClose();
          queueMicrotask(() => {
            if (mounted && element?.open === false) {
              element.showModal();
            }
          });
        }
      }}
    >
      <h2 id={id} class="mb-2 text-[15px] font-semibold">
        {props.title}
      </h2>
      {props.children}
    </dialog>
  );
}
