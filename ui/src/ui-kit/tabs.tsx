import { createEffect, createUniqueId, For, type JSX } from "solid-js";

export interface TabItem<T extends string> {
  readonly id: T;
  readonly label: string;
}

export interface TabsProps<T extends string> {
  readonly label: string;
  readonly items: readonly TabItem<T>[];
  readonly selected: T;
  readonly onSelect: (id: T) => void;
  /** Content of the selected tab. It fills the remaining height and scrolls by itself. */
  readonly children: JSX.Element;
  /** Extra classes of the tab row, for example room for a close button. */
  readonly listClass?: string;
  /** Follows the tabs in the page and in the tab order, for example that close button. */
  readonly afterTabs?: JSX.Element;
}

// In a narrow panel the tabs move together, so that all of them stay in sight.
const TAB =
  "min-w-(--scope-control-size) @max-[380px]:px-1 @max-[380px]:after:inset-x-1 relative h-[max(36px,var(--scope-control-size))] flex-none cursor-pointer px-2 whitespace-nowrap text-text-secondary " +
  "hover:text-text-primary aria-selected:font-semibold aria-selected:text-accent " +
  "after:absolute after:inset-x-2 after:bottom-[3px] after:h-0.5 aria-selected:after:bg-accent " +
  "focus-visible:-outline-offset-2!";

export function Tabs<T extends string>(props: TabsProps<T>): JSX.Element {
  const base = createUniqueId();
  let list: HTMLDivElement | undefined;

  const tabOf = (id: T): HTMLElement | null | undefined =>
    list?.querySelector<HTMLElement>(`[data-tab="${id}"]`);
  // The row can scroll: a tab chosen from elsewhere must be in sight.
  createEffect(() => {
    const id = props.selected;
    queueMicrotask(() => tabOf(id)?.scrollIntoView?.({ block: "nearest", inline: "nearest" }));
  });

  function onKeyDown(event: KeyboardEvent): void {
    const { items } = props;
    const index = items.findIndex((item) => item.id === props.selected);
    const target = {
      ArrowRight: (index + 1) % items.length,
      ArrowLeft: (index - 1 + items.length) % items.length,
      Home: 0,
      End: items.length - 1,
    }[event.key];
    const item = target === undefined ? undefined : items[target];
    if (item === undefined) {
      return;
    }
    event.preventDefault();
    props.onSelect(item.id);
    tabOf(item.id)?.focus();
  }

  return (
    <div class="@container flex min-h-0 flex-1 flex-col">
      <div
        ref={list}
        role="tablist"
        aria-label={props.label}
        class={`relative z-2 flex flex-none overflow-x-auto px-3 @max-[380px]:px-1 [scrollbar-width:none] ${props.listClass ?? ""}`}
        onKeyDown={onKeyDown}
      >
        <For each={props.items}>
          {(item) => (
            <button
              type="button"
              role="tab"
              id={`${base}-${item.id}`}
              data-tab={item.id}
              aria-selected={props.selected === item.id}
              aria-controls={`${base}-panel`}
              tabindex={props.selected === item.id ? 0 : -1}
              class={TAB}
              onClick={() => props.onSelect(item.id)}
            >
              {item.label}
            </button>
          )}
        </For>
      </div>
      {props.afterTabs}
      <div
        role="tabpanel"
        id={`${base}-panel`}
        aria-labelledby={`${base}-${props.selected}`}
        class="flex min-h-0 flex-1 flex-col"
      >
        {props.children}
      </div>
    </div>
  );
}
