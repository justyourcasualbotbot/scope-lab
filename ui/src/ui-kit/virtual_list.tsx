import { createVirtualizer } from "@tanstack/solid-virtual";
import { createEffect, createMemo, For, type JSX, on, Show } from "solid-js";

export interface VirtualListProps<T> {
  readonly label: string;
  readonly items: readonly T[];
  /** Stays the same for one item, so that its row and the focus in it survive new entries. */
  readonly itemKey: (item: T) => string;
  /** Same height for every row, in pixels. */
  readonly rowHeight: number;
  /** `item` is a function: the row stays while the values of its item change. */
  readonly children: (item: () => T) => JSX.Element;
}

/** A scrolling list that only creates the rows on screen, so long lists stay fast. */
export function VirtualList<T>(props: VirtualListProps<T>): JSX.Element {
  let scroller: HTMLDivElement | undefined;
  const rows = createVirtualizer<HTMLDivElement, HTMLDivElement>({
    get count() {
      return props.items.length;
    },
    getScrollElement: () => scroller ?? null,
    estimateSize: () => props.rowHeight,
    overscan: 6,
    initialRect: { width: 0, height: 600 },
  });

  /** The rows on screen by the key of their item. */
  const shown = createMemo(() => {
    const byKey = new Map<string, { item: T; index: number; start: number }>();
    for (const { index, start } of rows.getVirtualItems()) {
      const item = props.items[index];
      if (item !== undefined) {
        byKey.set(props.itemKey(item), { item, index, start });
      }
    }
    return byKey;
  });

  // Whoever has scrolled down keeps reading the same rows while entries arrive above them. This
  // runs after the list has its new height.
  createEffect(
    on(
      () => props.items,
      (items, before) => {
        if (scroller === undefined || before === undefined || scroller.scrollTop <= 0) {
          return;
        }
        const first = Math.floor(scroller.scrollTop / props.rowHeight);
        const item = before[first];
        if (item === undefined) {
          return;
        }
        const key = props.itemKey(item);
        const next = items.findIndex((other) => props.itemKey(other) === key);
        if (next >= 0) {
          scroller.scrollTop += (next - first) * props.rowHeight;
        }
      },
    ),
  );

  return (
    <div
      ref={scroller}
      class="min-h-0 flex-1 overflow-y-auto overscroll-contain [overflow-anchor:none] [scrollbar-gutter:stable] [scrollbar-width:thin]"
    >
      {/* biome-ignore lint/a11y/useSemanticElements: a <ul> cannot hold absolutely placed rows well. */}
      <div
        role="list"
        aria-label={props.label}
        class="relative"
        style={{ height: `${rows.getTotalSize()}px` }}
      >
        <For each={[...shown().keys()]}>
          {(key) => (
            <Show when={shown().get(key)}>
              {(row) => (
                // biome-ignore lint/a11y/useSemanticElements: see above.
                <div
                  role="listitem"
                  aria-setsize={props.items.length}
                  aria-posinset={row().index + 1}
                  class="absolute inset-x-0 top-0"
                  style={{
                    height: `${props.rowHeight}px`,
                    transform: `translateY(${row().start}px)`,
                  }}
                >
                  {props.children(() => row().item)}
                </div>
              )}
            </Show>
          )}
        </For>
      </div>
    </div>
  );
}
