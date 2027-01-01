import { onCleanup } from "solid-js";

/**
 * For controls that move into the `…` menu when the window changes: if one of them has the focus,
 * the button of the menu gets it, so that keyboard users are not thrown back to the start.
 */
export function focusMovesToMenu(element: () => Element | undefined): void {
  onCleanup(() => {
    if (element()?.contains(document.activeElement)) {
      // The menu button may only appear with this same change.
      queueMicrotask(() =>
        document.querySelector<HTMLElement>('header [aria-haspopup="menu"]')?.focus(),
      );
    }
  });
}
