import type { Page } from "@playwright/test";

/**
 * Text and control outlines with too little contrast on what is on screen, computed from the
 * colours that the browser uses. WCAG 2.2: 4.5:1 for text, 3:1 for large text, for the outline
 * of a field, and for an icon that stands alone. Controls that are off are exempt.
 */
export const contrastFaults = (page: Page): Promise<string[]> =>
  page.evaluate(() => {
    const canvas = document.createElement("canvas");
    canvas.width = canvas.height = 1;
    const paint = canvas.getContext("2d", { willReadFrequently: true });
    if (paint === null) throw new Error("no canvas");

    /** The colour of the top one of `layers`, painted over each other, as red, green and blue. */
    const mix = (layers: readonly string[]): number[] => {
      for (const colour of ["#fff", ...layers]) {
        paint.fillStyle = colour;
        paint.fillRect(0, 0, 1, 1);
      }
      return [...paint.getImageData(0, 0, 1, 1).data.slice(0, 3)];
    };
    const backgrounds = (element: Element): string[] => {
      const layers: string[] = [];
      for (let at: Element | null = element; at !== null; at = at.parentElement) {
        layers.unshift(getComputedStyle(at).backgroundColor);
      }
      return layers;
    };
    const luminance = (rgb: number[]): number => {
      const [r = 0, g = 0, b = 0] = rgb.map((value) => {
        const share = value / 255;
        return share <= 0.04045 ? share / 12.92 : ((share + 0.055) / 1.055) ** 2.4;
      });
      return 0.2126 * r + 0.7152 * g + 0.0722 * b;
    };
    const ratio = (a: number[], b: number[]): number => {
      const [high, low] = [luminance(a), luminance(b)].sort((x, y) => y - x) as [number, number];
      return (high + 0.05) / (low + 0.05);
    };

    const faults = new Set<string>();
    const check = (
      element: Element,
      what: string,
      colour: string,
      under: string[],
      min: number,
    ) => {
      const found = ratio(mix([...under, colour]), mix(under));
      if (found < min) {
        const name = element.getAttribute("aria-label") ?? element.textContent?.trim().slice(0, 30);
        faults.add(`${what} of <${element.localName}> "${name}": ${found.toFixed(2)} < ${min}`);
      }
    };

    for (const element of document.body.querySelectorAll<HTMLElement>("*")) {
      if (!element.checkVisibility({ visibilityProperty: true, opacityProperty: true })) continue;
      const box = element.getBoundingClientRect();
      // Also not what is only there for screen readers.
      if (box.width <= 1 || box.height <= 1) continue;
      if (element.closest(":disabled, [aria-disabled=true], [data-unavailable]") !== null) continue;
      const style = getComputedStyle(element);
      const text = [...element.childNodes].some(
        (node) => node.nodeType === Node.TEXT_NODE && node.textContent?.trim() !== "",
      );
      if (text) {
        const size = Number.parseFloat(style.fontSize);
        const large = size >= 24 || (size >= 18.66 && Number(style.fontWeight) >= 700);
        check(element, "text", style.color, backgrounds(element), large ? 3 : 4.5);
      }
      const field = element.matches(
        "select, textarea, input:not([type=range], [type=checkbox], [type=radio])",
      );
      if (field && element.parentElement !== null) {
        check(element, "outline", style.borderTopColor, backgrounds(element.parentElement), 3);
        // What a field or a list shows is not a text node of its own.
        check(element, "value", style.color, backgrounds(element), 4.5);
        if (element.getAttribute("placeholder")) {
          const { color } = getComputedStyle(element, "::placeholder");
          check(element, "placeholder", color, backgrounds(element), 4.5);
        }
      }
      if (element.matches("button") && element.textContent?.trim() === "") {
        check(element, "icon", style.color, backgrounds(element), 3);
      }
    }
    return [...faults];
  });

/** The outline of the focused element against what really lies under its top edge. */
export const focusRingRatio = (page: Page): Promise<number | null> =>
  page.evaluate(() => {
    const element = document.activeElement;
    if (element === null || element === document.body) return null;
    const style = getComputedStyle(element);
    if (style.outlineStyle === "none") return 0;
    const paint = document.createElement("canvas").getContext("2d", { willReadFrequently: true });
    if (paint === null) throw new Error("no canvas");
    // The ring is drawn `offset` outside the box, or inside it where the offset is negative.
    const box = element.getBoundingClientRect();
    const offset = Number.parseFloat(style.outlineOffset);
    const width = Number.parseFloat(style.outlineWidth);
    const y = Math.max(0, box.top - offset - width / 2);
    // Elements that lie over one another, not only parents: the resize line floats over panels.
    const layers = document
      .elementsFromPoint(box.left + box.width / 3, y)
      .map((under) => getComputedStyle(under).backgroundColor)
      .reverse();
    const luminance = (colours: string[]): number => {
      for (const colour of ["#fff", ...colours]) {
        paint.fillStyle = colour;
        paint.fillRect(0, 0, 1, 1);
      }
      const [r = 0, g = 0, b = 0] = [...paint.getImageData(0, 0, 1, 1).data.slice(0, 3)].map((v) =>
        v <= 10.3 ? v / 255 / 12.92 : ((v / 255 + 0.055) / 1.055) ** 2.4,
      );
      return 0.2126 * r + 0.7152 * g + 0.0722 * b;
    };
    const [high, low] = [luminance([...layers, style.outlineColor]), luminance(layers)].sort(
      (a, b) => b - a,
    ) as [number, number];
    return (high + 0.05) / (low + 0.05);
  });
