import { type Accessor, createSignal, onCleanup, onMount } from "solid-js";

/** The plot under which the inspector sits: the height it would like, and the least it gets. */
const PLOT_PREFERRED = 182;
const PLOT_FLOOR = 122;
/** The inspector gives way to the plot down to this. */
export const INSPECTOR_FLOOR = 160;

/** Heights of a stacked workspace in pixels. */
export interface Room {
  /** For the plot zone and the inspector together. */
  readonly free: number;
  /** Of the plot zone, what is not the plot: readings, view bar, and margins. */
  readonly around: number;
}

/**
 * How high the inspector below the plot is. Short of room, it gives way first, so that the plot
 * stays readable; a height that the user chose only gives way to the plot's least height.
 */
export function stackedHeight(room: Room, wanted: number, chosen: boolean): number {
  const forInspector = room.free - room.around;
  const given = chosen ? wanted : Math.max(INSPECTOR_FLOOR, forInspector - PLOT_PREFERRED);
  return Math.max(0, Math.min(wanted, given, forInspector - PLOT_FLOOR));
}

/** The unsaved bar with one line, on a phone. */
const BAR = 54;

/**
 * The least height of the inspector beside the unsaved bar, which takes its room from it. One line
 * of the bar moves nothing; for more lines the plot gives way too, so that the form stays usable.
 */
export function inspectorFloor(size: number): number {
  return Math.min(size, Math.max(80, Math.min(INSPECTOR_FLOOR, size) - BAR));
}

/** Measures the workspace; null until it has a size. None of it depends on the inspector's height. */
export function createRoom(workspace: Accessor<HTMLElement | undefined>): Accessor<Room | null> {
  const [room, setRoom] = createSignal<Room | null>(null, {
    equals: (a, b) => a?.free === b?.free && a?.around === b?.around,
  });
  onMount(() => {
    const root = workspace();
    if (root === undefined) return;
    let frame = 0;
    // In the next frame: a change made inside the observer would make the browser report a loop.
    const later = (): void => {
      cancelAnimationFrame(frame);
      frame = requestAnimationFrame(measure);
    };
    const observer = new ResizeObserver(later);
    // The border box, so that a change of padding alone counts.
    const watch = (part: Element): void => observer.observe(part, { box: "border-box" });
    watch(root);
    // Margins change with the display class, and not every such change resizes a part. Parts go
    // and come, for example around a full-screen plot.
    const changes = new MutationObserver(later);
    changes.observe(root, { attributeFilter: ["data-class"], childList: true });
    const main = root.querySelector("main");
    if (main) changes.observe(main, { childList: true });

    function measure(): void {
      if (!root || !main || root.clientHeight === 0) return;
      let free = root.clientHeight;
      let around = 0;
      // Parts come and go with the display class; observing one twice does nothing.
      for (const part of root.querySelectorAll<HTMLElement>(".scope-top, .scope-seam")) {
        watch(part);
        free -= part.offsetHeight;
      }
      for (const part of main.children as HTMLCollectionOf<HTMLElement>) {
        // The inspector's height must not depend on banners: only the plot gives way to them.
        if (part.classList.contains("scope-banners")) continue;
        const style = getComputedStyle(part);
        around += parseFloat(style.marginTop) + parseFloat(style.marginBottom);
        // Of the plot only the margins count: it takes what is left, on every step of the seam.
        if (part.classList.contains("scope-plot-box")) continue;
        watch(part);
        around += part.offsetHeight;
      }
      setRoom({ free, around });
    }

    measure();
    onCleanup(() => {
      cancelAnimationFrame(frame);
      observer.disconnect();
      changes.disconnect();
    });
  });
  return room;
}
