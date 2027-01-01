import type { ApiWire } from "../types/index";

/** Colours and font for canvas drawing, resolved from the CSS custom properties. */
export interface CanvasTokens {
  readonly background: string;
  readonly text: string;
  readonly grid: string;
  readonly gridZero: string;
  readonly cursor: string;
  readonly cursorText: string;
  readonly agent: string;
  readonly agentText: string;
  readonly warning: string;
  readonly channels: Readonly<Record<ApiWire.AnalogChannelId, string>>;
  readonly digital: string;
  readonly fontFamily: string;
}

/** Reads the tokens once. This forces a style calculation: never call it per frame. */
export function readCanvasTokens(element: Element): CanvasTokens {
  const style = getComputedStyle(element);
  const read = (name: string): string => style.getPropertyValue(name).trim();
  return {
    background: read("--scope-plot-bg"),
    text: read("--scope-plot-text"),
    grid: read("--scope-plot-grid"),
    gridZero: read("--scope-plot-grid-zero"),
    cursor: read("--scope-plot-cursor"),
    cursorText: read("--scope-plot-cursor-text"),
    agent: read("--scope-plot-agent"),
    agentText: read("--scope-plot-agent-text"),
    warning: read("--scope-plot-warning"),
    channels: {
      A: read("--scope-ch-a"),
      B: read("--scope-ch-b"),
      C: read("--scope-ch-c"),
      D: read("--scope-ch-d"),
    },
    digital: read("--scope-digital"),
    fontFamily: read("--scope-font-mono") || "monospace",
  };
}

/**
 * Calls `onChange` with fresh tokens when `data-theme` changes on the root element or
 * a web font finishes loading. Returns a function that stops watching.
 */
export function watchCanvasTokens(
  element: Element,
  onChange: (tokens: CanvasTokens) => void,
): () => void {
  const update = (): void => onChange(readCanvasTokens(element));
  const observer = new MutationObserver(update);
  observer.observe(element.ownerDocument.documentElement, {
    attributes: true,
    attributeFilter: ["data-theme"],
  });
  const fonts = element.ownerDocument.fonts;
  fonts.addEventListener("loadingdone", update);
  return () => {
    observer.disconnect();
    fonts.removeEventListener("loadingdone", update);
  };
}
