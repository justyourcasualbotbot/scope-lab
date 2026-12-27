import { createSignal, createUniqueId, Index, type JSX, onCleanup, Show } from "solid-js";
import { IconButton } from "./button";

export interface MenuItem {
  readonly label: string;
  readonly onSelect: () => void;
  readonly disabled?: boolean;
  /** Set for choices: marks the current one. */
  readonly checked?: boolean;
  /** A checked item that is switched on or off by itself, not one choice of several. */
  readonly toggle?: boolean;
  /** A line below the item, for everyone to read: why it, and those above it, are disabled. */
  readonly note?: string | undefined;
}

export interface MenuProps {
  readonly label: string;
  readonly icon: JSX.Element;
  readonly items: readonly MenuItem[];
}

/** A button that opens a list of actions below it. */
export function Menu(props: MenuProps): JSX.Element {
  const id = createUniqueId();
  const [open, setOpen] = createSignal(false);
  /** Where the list starts: banners can push the button down, and the list must end on screen. */
  const [top, setTop] = createSignal(0);
  let root: HTMLDivElement | undefined;
  let list: HTMLDivElement | undefined;

  const items = (): HTMLElement[] => [
    ...(list?.querySelectorAll<HTMLElement>("button:not(:disabled)") ?? []),
  ];

  function onOutside(event: Event): void {
    if (event.target instanceof Node && root?.contains(event.target) !== true) {
      show(false);
    }
  }

  function show(value: boolean): void {
    if (value) {
      setTop(root?.getBoundingClientRect().bottom ?? 0);
    }
    setOpen(value);
    if (value) {
      document.addEventListener("pointerdown", onOutside);
      document.addEventListener("focusin", onOutside);
      items()[0]?.focus();
    } else {
      document.removeEventListener("pointerdown", onOutside);
      document.removeEventListener("focusin", onOutside);
    }
  }
  onCleanup(() => show(false));

  function close(): void {
    show(false);
    root?.querySelector("button")?.focus();
  }

  function onKeyDown(event: KeyboardEvent): void {
    if (!open()) {
      return;
    }
    const all = items();
    const index = all.indexOf(document.activeElement as HTMLElement);
    const target = {
      ArrowDown: (index + 1) % all.length,
      ArrowUp: (index - 1 + all.length) % all.length,
      Home: 0,
      End: all.length - 1,
    }[event.key];
    if (event.key === "Escape") {
      event.stopPropagation();
      close();
    } else if (event.key === "Tab") {
      show(false);
      return;
    } else if (target === undefined) {
      return;
    } else {
      all[target]?.focus();
    }
    event.preventDefault();
  }

  return (
    // biome-ignore lint/a11y/noStaticElementInteractions: keys come from the button and the items.
    <div ref={root} class="relative flex-none" onKeyDown={onKeyDown}>
      <IconButton
        variant="ghost"
        label={props.label}
        aria-haspopup="menu"
        aria-expanded={open()}
        aria-controls={id}
        onClick={() => (open() ? close() : show(true))}
      >
        {props.icon}
      </IconButton>
      <Show when={open()}>
        <div
          ref={list}
          id={id}
          role="menu"
          aria-label={props.label}
          style={{ "max-height": `calc(100dvh - ${Math.ceil(top()) + 8}px)` }}
          class="absolute top-full right-0 z-30 mt-0.5 flex w-max min-w-48 flex-col gap-px overflow-y-auto overscroll-contain rounded-control border border-border-control bg-bg-surface p-1"
        >
          {/* By position: a new list of items must not replace the button that has the focus. */}
          <Index each={props.items}>
            {(item) => [
              <button
                type="button"
                {...(item().checked === undefined
                  ? { role: "menuitem" as const }
                  : {
                      role: item().toggle
                        ? ("menuitemcheckbox" as const)
                        : ("menuitemradio" as const),
                      "aria-checked": item().checked,
                    })}
                tabindex="-1"
                disabled={item().disabled}
                class="flex h-[max(36px,var(--scope-control-size))] flex-none cursor-pointer items-center rounded-control px-3 text-left hover:bg-text-muted/15 focus-visible:-outline-offset-2! disabled:cursor-not-allowed disabled:opacity-50 aria-checked:font-semibold aria-checked:text-accent aria-checked:underline aria-checked:decoration-2 aria-checked:underline-offset-4"
                onClick={() => {
                  const { onSelect } = item();
                  close();
                  onSelect();
                }}
              >
                {item().label}
              </button>,
              <Show when={item().note}>
                <p class="max-w-56 flex-none px-3 pb-1.5 text-xs text-text-muted">{item().note}</p>
              </Show>,
            ]}
          </Index>
        </div>
      </Show>
    </div>
  );
}
