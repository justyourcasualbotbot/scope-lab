// @vitest-environment happy-dom

import { createRoot } from "solid-js";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { createRoom, type Room } from "../../src/shell/stacked_height";

/** Only says what was observed and lets a test report a change of size. */
const observed = new Map<Element, string | undefined>();

beforeEach(() => {
  observed.clear();
  vi.useFakeTimers();
  vi.stubGlobal("requestAnimationFrame", (run: () => void) => setTimeout(run, 0));
  vi.stubGlobal("cancelAnimationFrame", (id: number) => clearTimeout(id));
  vi.stubGlobal(
    "ResizeObserver",
    class {
      observe(element: Element, options?: ResizeObserverOptions): void {
        observed.set(element, options?.box);
      }
      disconnect(): void {}
    },
  );
});
afterEach(() => {
  vi.unstubAllGlobals();
  vi.useRealTimers();
});

const sized = <T extends HTMLElement>(element: T, height: number): T => {
  Object.defineProperty(element, "offsetHeight", { value: height });
  return element;
};

describe("the room of a stacked workspace", () => {
  it("is measured again when parts go and come, and watches padding too", async () => {
    const root = document.createElement("div");
    Object.defineProperty(root, "clientHeight", { value: 800 });
    const main = document.createElement("main");
    const top = sized(document.createElement("div"), 50);
    top.className = "scope-top";
    const bar = sized(document.createElement("div"), 40);
    // The test DOM has no margins of its own.
    bar.style.margin = "0px";
    root.append(top, main);
    main.append(bar);
    document.body.append(root);

    let room: () => Room | null = () => null;
    const dispose = createRoot((stop) => {
      room = createRoom(() => root);
      return stop;
    });
    await vi.advanceTimersByTimeAsync(0);
    expect(room()).toEqual({ free: 750, around: 40 });
    expect(observed.get(bar)).toBe("border-box");
    expect(observed.get(top)).toBe("border-box");

    top.remove();
    await vi.advanceTimersByTimeAsync(20);
    expect(room()).toEqual({ free: 800, around: 40 });
    bar.remove();
    await vi.advanceTimersByTimeAsync(20);
    expect(room()).toEqual({ free: 800, around: 0 });
    dispose();
    root.remove();
  });
});
