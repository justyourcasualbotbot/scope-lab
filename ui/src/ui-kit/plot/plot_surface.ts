import { LAYER_NAMES, type LayerName } from "./plot_stats";

export interface SurfaceSize {
  /** CSS pixels. */
  readonly width: number;
  readonly height: number;
  /** Exact canvas size in device pixels. */
  readonly deviceWidth: number;
  readonly deviceHeight: number;
  readonly pixelRatio: number;
}

const FADE_HEIGHT = 32;

/** Canvases grow in steps of this many device pixels, and shrink when half of them is unused. */
const CAPACITY_STEP = 256;

/**
 * DOM of the plot: a scroll container with a sticky stack of canvases that always fills it, and
 * a spacer that adds the scroll distance. Only the canvases' content moves when scrolling.
 */
export class PlotSurface {
  readonly scroller: HTMLElement;
  readonly stack: HTMLElement;
  readonly contexts: Readonly<Record<LayerName, CanvasRenderingContext2D>>;
  private readonly spacer: HTMLElement;
  /** A fade at the lower edge of the lanes: more follows. Some browsers hide scroll bars. */
  private readonly more: HTMLElement;
  /** Lies on top of the plot; the style sheet outlines it while the plot has the focus. */
  private readonly focusRing: HTMLElement;
  private readonly observer: ResizeObserver;
  private reportedWidth = 0;
  private reportedHeight = 0;

  constructor(host: HTMLElement, onResize: (size: SurfaceSize) => void) {
    const document = host.ownerDocument;
    this.scroller = document.createElement("div");
    this.scroller.tabIndex = 0;
    this.scroller.setAttribute("role", "group");
    Object.assign(this.scroller.style, {
      position: "absolute",
      inset: "0",
      overflowX: "hidden",
      overflowY: "auto",
      overscrollBehavior: "contain",
      // The browser would shift the rows by the change of height when the plot is resized.
      overflowAnchor: "none",
      scrollbarWidth: "thin",
      scrollbarColor: "var(--scope-border-control) transparent",
      // The canvases cover it, so `focusRing` below shows the same outline on top.
      outlineOffset: "-2px",
      userSelect: "none",
      contain: "layout paint",
      background: "var(--scope-plot-bg)",
    });
    this.scroller.dataset["plotScroller"] = "";

    this.stack = document.createElement("div");
    Object.assign(this.stack.style, {
      position: "sticky",
      top: "0",
      height: "100%",
      overflow: "hidden",
    });
    const createLayer = (name: LayerName): CanvasRenderingContext2D => {
      const canvas = document.createElement("canvas");
      canvas.dataset["plotLayer"] = name;
      canvas.setAttribute("aria-hidden", "true");
      Object.assign(canvas.style, {
        position: "absolute",
        inset: "0",
        maxWidth: "none",
        pointerEvents: "none",
      });
      this.stack.append(canvas);
      const context = canvas.getContext("2d", { alpha: name !== "grid" });
      if (context === null) {
        throw new Error("This browser cannot create a 2D canvas.");
      }
      return context;
    };
    this.contexts = {
      grid: createLayer("grid"),
      traces: createLayer("traces"),
      overlay: createLayer("overlay"),
    };

    this.spacer = document.createElement("div");
    this.spacer.style.height = "0px";
    this.scroller.append(this.stack, this.spacer);

    this.more = document.createElement("div");
    this.more.dataset["plotMore"] = "";
    this.more.setAttribute("aria-hidden", "true");
    this.more.hidden = true;
    Object.assign(this.more.style, {
      position: "absolute",
      left: "0",
      right: "0",
      height: `${FADE_HEIGHT}px`,
      pointerEvents: "none",
      // Darker than the plot, so that it shows over an empty stretch too.
      background: "linear-gradient(transparent, var(--scope-bg-canvas))",
    });
    this.focusRing = document.createElement("div");
    this.focusRing.dataset["plotFocus"] = "";
    this.focusRing.setAttribute("aria-hidden", "true");
    host.append(this.scroller, this.more, this.focusRing);

    this.observer = new ResizeObserver((entries) => {
      const entry = entries.at(-1);
      if (entry !== undefined) {
        this.reportedWidth = this.stack.clientWidth;
        this.reportedHeight = this.stack.clientHeight;
        onResize(measure(entry));
      }
    });
    try {
      // The only way to get the exact size with fractional pixel ratios.
      this.observer.observe(this.stack, { box: "device-pixel-content-box" });
    } catch {
      this.observer.observe(this.stack);
    }
  }

  /**
   * Makes room for the new size. The canvases are a little larger than the visible part, because
   * allocating them again in every step of a resize costs more than drawing. When that does
   * happen it clears them: draw in the same frame.
   */
  resize(size: SurfaceSize): void {
    const { canvas } = this.contexts.grid;
    const width = capacityFor(canvas.width, size.deviceWidth);
    const height = capacityFor(canvas.height, size.deviceHeight);
    for (const name of LAYER_NAMES) {
      const layer = this.contexts[name].canvas;
      if (layer.width !== width) layer.width = width;
      if (layer.height !== height) layer.height = height;
      layer.style.width = `${width / size.pixelRatio}px`;
      layer.style.height = `${height / size.pixelRatio}px`;
    }
  }

  /**
   * True when the plot has a size that was not reported yet. In a display frame this means that
   * the report follows before the browser paints.
   */
  resizePending(): boolean {
    const { clientWidth, clientHeight } = this.stack;
    return clientWidth !== this.reportedWidth || clientHeight !== this.reportedHeight;
  }

  setOverflow(height: number): void {
    this.spacer.style.height = `${height}px`;
  }

  /** `bottom`: where the lanes end while more of them can be scrolled into view. */
  setMoreBelow(bottom: number | null): void {
    this.more.hidden = bottom === null;
    if (bottom !== null) {
      this.more.style.top = `${bottom - FADE_HEIGHT}px`;
    }
  }

  dispose(): void {
    this.observer.disconnect();
    this.scroller.remove();
    this.more.remove();
    this.focusRing.remove();
  }
}

function capacityFor(current: number, needed: number): number {
  return needed > current || needed < current / 2
    ? Math.ceil(needed / CAPACITY_STEP) * CAPACITY_STEP
    : current;
}

function measure(entry: ResizeObserverEntry): SurfaceSize {
  const { width, height } = entry.contentRect;
  // Missing in Safari, although the type says otherwise.
  const exact = entry.devicePixelContentBoxSize?.[0];
  return {
    width,
    height,
    deviceWidth: devicePixels(width, exact?.inlineSize),
    deviceHeight: devicePixels(height, exact?.blockSize),
    pixelRatio: devicePixelRatio,
  };
}

/**
 * The exact size differs from the calculated one only by rounding. Browsers that emulate another
 * pixel ratio (developer tools, tests) report it unscaled, which would blur the plot.
 */
function devicePixels(css: number, exact: number | undefined): number {
  const calculated = css * devicePixelRatio;
  return exact !== undefined && Math.abs(exact - calculated) < 2 ? exact : Math.round(calculated);
}
