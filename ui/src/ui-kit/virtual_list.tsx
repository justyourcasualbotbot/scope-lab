import { createVirtualizer } from "@tanstack/solid-virtual";
import { For, type JSX, Show } from "solid-js";

export interface VirtualListProps<T> {
  readonly label: string;
  readonly items: readonly T[];
  /** Same height for every row, in pixels. */
  readonly rowHeight: number;
  readonly children: (item: T) => JSX.Element;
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
  return (
    <div
      ref={scroller}
      class="min-h-0 flex-1 overflow-y-auto overscroll-contain [scrollbar-gutter:stable] [scrollbar-width:thin]"
    >
      {/* biome-ignore lint/a11y/useSemanticElements: a <ul> cannot hold absolutely placed rows well. */}
      <div
        role="list"
        aria-label={props.label}
        class="relative"
        style={{ height: `${rows.getTotalSize()}px` }}
      >
        <For each={rows.getVirtualItems()}>
          {(row) => (
            <Show when={props.items[row.index]} keyed>
              {(item) => (
                // biome-ignore lint/a11y/useSemanticElements: see above.
                <div
                  role="listitem"
                  aria-setsize={props.items.length}
                  aria-posinset={row.index + 1}
                  class="absolute inset-x-0 top-0"
                  style={{
                    height: `${props.rowHeight}px`,
                    transform: `translateY(${row.start}px)`,
                  }}
                >
                  {props.children(item)}
                </div>
              )}
            </Show>
          )}
        </For>
      </div>
    </div>
  );
}
