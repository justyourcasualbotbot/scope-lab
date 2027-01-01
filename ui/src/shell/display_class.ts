import { type Accessor, createSignal, onCleanup } from "solid-js";
import type { DisplayClass } from "../views/index";

/** Blueprint section 2 and `docs/web_ui_tech_spec.md` D22. Every size has exactly one class. */
export function displayClassFor(width: number, height: number): DisplayClass {
  const landscape = width >= height;
  if (landscape && height <= 500) return "5";
  if (width < 640) return "4";
  if (!landscape || width < 900) return "3b";
  if (width < 1280) return "3a";
  return width < 1600 ? "2" : "1";
}

/** Follows the window, and marks phones on the root element for the touch sizes in `tokens.css`. */
export function createDisplayClass(): Accessor<DisplayClass> {
  const read = (): DisplayClass => displayClassFor(window.innerWidth, window.innerHeight);
  const [current, setCurrent] = createSignal(read());
  const update = (): void => {
    const next = setCurrent(read());
    document.documentElement.dataset["touch"] = String(next === "4" || next === "5");
  };
  update();
  window.addEventListener("resize", update);
  onCleanup(() => window.removeEventListener("resize", update));
  return current;
}
