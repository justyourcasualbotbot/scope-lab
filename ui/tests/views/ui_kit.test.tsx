// @vitest-environment happy-dom
import { createSignal, type JSX, Show } from "solid-js";
import { render } from "solid-js/web";
import { afterEach, describe, expect, it, vi } from "vitest";
import {
  Banner,
  Dialog,
  FourState,
  ResizeSeam,
  type ViewPhase,
  VirtualList,
} from "../../src/ui-kit/index";
import { layoutLanes } from "../../src/ui-kit/plot/lane_layout";
import type { PlotScene } from "../../src/ui-kit/plot/plot_geometry";
import { PlotHandles } from "../../src/ui-kit/plot/plot_handles";

let dispose = (): void => {};
afterEach(() => {
  dispose();
  vi.restoreAllMocks();
});

function show(view: () => JSX.Element): HTMLElement {
  const root = document.createElement("div");
  document.body.replaceChildren(root);
  dispose = render(view, root);
  return root;
}

const press = (target: Element | null, key: string, init: KeyboardEventInit = {}): boolean =>
  target?.dispatchEvent(
    new KeyboardEvent("keydown", { key, bubbles: true, cancelable: true, ...init }),
  ) ?? true;

describe("FourState", () => {
  it("shows exactly the state it is told", () => {
    const [phase, setPhase] = createSignal<ViewPhase>("loading");
    const root = show(() => (
      <FourState phase={phase()} loading="Loading it" empty="Nothing" error="Broken">
        Content
      </FourState>
    ));
    const seen = (["loading", "empty", "error", "data"] as const).map((next) => {
      setPhase(next);
      return root.textContent;
    });
    expect(seen).toEqual(["Loading it", "Nothing", "Broken", "Content"]);
  });
});

describe("Banner", () => {
  it("keeps technical details closed until asked", () => {
    const root = show(() => (
      <Banner tone="problem" title="Lost." details="Correlation ID: c-1">
        Text
      </Banner>
    ));
    const details = root.querySelector("details");
    expect(details?.open).toBe(false);
    expect(details?.querySelector("pre")?.textContent).toBe("Correlation ID: c-1");
  });

  it("keeps the focus, open details and the reading order when its layout changes", () => {
    const [first, setFirst] = createSignal(false);
    const root = show(() => (
      <Banner
        tone="problem"
        title="Lost."
        details="c-1"
        buttonsFirst={first()}
        actions={<button type="button">Try now</button>}
        onDismiss={() => {}}
      >
        Text
      </Banner>
    ));
    const details = root.querySelector("details") as HTMLDetailsElement;
    details.open = true;
    const dismiss = root.querySelector<HTMLElement>('[aria-label="Dismiss"]');
    dismiss?.focus();
    setFirst(true);
    expect(document.activeElement).toBe(dismiss);
    expect(root.querySelector("details")).toBe(details);
    expect(details.open).toBe(true);
    expect(root.textContent).toMatch(/^Lost\.\s+Text.*Try now$/);
  });
});

describe("Dialog", () => {
  it("asks to close on Esc and gives the focus back", () => {
    const [open, setOpen] = createSignal(false);
    const root = show(() => (
      <>
        <button type="button" onClick={() => setOpen(true)}>
          Open
        </button>
        <Show when={open()}>
          <Dialog title="Sure?" onClose={() => setOpen(false)}>
            <input />
          </Dialog>
        </Show>
      </>
    ));
    const opener = root.querySelector("button");
    opener?.focus();
    opener?.click();
    const dialog = root.querySelector("dialog");
    expect(dialog?.open).toBe(true);
    dialog?.querySelector("input")?.focus();

    // The browser must not close it by itself: the owner decides.
    expect(press(dialog, "Escape")).toBe(false);
    expect(root.querySelector("dialog")).toBeNull();
    expect(document.activeElement).toBe(opener);
  });
});

describe("ResizeSeam", () => {
  it("resizes with the arrow keys within its limits, and hides the panel", () => {
    const resize = vi.fn();
    const collapse = vi.fn();
    const root = show(() => (
      <ResizeSeam
        orientation="vertical"
        panel="inspector"
        size={390}
        min={340}
        max={400}
        collapsed={false}
        onResize={resize}
        onCollapsedChange={collapse}
      />
    ));
    const separator = root.querySelector('[role="separator"]');
    press(separator, "ArrowRight");
    press(separator, "ArrowLeft");
    press(separator, "ArrowRight", { shiftKey: true });
    // The panel is on the right, so moving the line left makes it larger.
    expect(resize.mock.calls.flat()).toEqual([374, 400, 340]);

    // Dragging the pill moves the line; only a press without movement collapses the panel.
    const pill = root.querySelector("button") as HTMLButtonElement;
    pill.setPointerCapture = () => {};
    const pointer = (type: string, clientX: number): void => {
      pill.dispatchEvent(new PointerEvent(type, { bubbles: true, pointerId: 1, clientX }));
    };
    const click = (): void => {
      pill.dispatchEvent(new MouseEvent("click", { bubbles: true, detail: 1 }));
    };
    resize.mockClear();
    pointer("pointerdown", 100);
    pointer("pointermove", 95);
    pointer("lostpointercapture", 95);
    click();
    expect(resize).toHaveBeenLastCalledWith(395);
    expect(collapse).not.toHaveBeenCalled();
    pointer("pointerdown", 100);
    pointer("pointermove", 101);
    pointer("lostpointercapture", 101);
    click();
    expect(collapse).toHaveBeenCalledWith(true);
  });
});

describe("VirtualList", () => {
  it("keeps the focus and the place while entries arrive above", async () => {
    // The test DOM has no layout, and the list renders the rows that fit its height.
    vi.spyOn(HTMLElement.prototype, "clientHeight", "get").mockReturnValue(100);
    const [items, setItems] = createSignal([{ id: "b" }, { id: "a" }]);
    const root = show(() => (
      <VirtualList label="List" items={items()} itemKey={(item) => item.id} rowHeight={20}>
        {(item) => <button type="button">{item().id}</button>}
      </VirtualList>
    ));
    const named = (id: string) =>
      [...root.querySelectorAll("button")].find((button) => button.textContent === id);
    const focused = named("a");
    focused?.focus();

    setItems([{ id: "c" }, ...items()]);
    expect(named("a")).toBe(focused);
    expect(document.activeElement).toBe(focused);

    // At the top, new entries are wanted; scrolled down, the same rows stay in view.
    const scroller = root.firstElementChild as HTMLElement;
    scroller.scrollTop = 30;
    setItems([{ id: "d" }, ...items()]);
    expect(scroller.scrollTop).toBe(50);
    // A list that was read again holds new objects for the same entries.
    setItems(items().map((item) => ({ ...item })));
    expect(document.activeElement).toBe(focused);
    expect(scroller.scrollTop).toBe(50);
  });
});

describe("PlotHandles", () => {
  it("names the new trigger channel, also when the marker does not move", () => {
    const handles = new PlotHandles(document.createElement("div"));
    const show = (channel: "A" | "B"): void => {
      const lanes = {
        analog: [{ channel, tag: channel, minVolts: -1, maxVolts: 1 }],
        digital: [],
      };
      const scene = {
        layout: layoutLanes(800, 400, lanes, false),
        lanes,
        scale: 1,
        deviceWidth: 800,
        deviceHeight: 400,
        scrollTop: 0,
        view: { tStartNs: 0, tEndNs: 1000 },
      } as unknown as PlotScene;
      handles.update(scene, {
        cursors: null,
        voltage: null,
        trigger: { kind: "analog", channel, levelVolts: 0, locked: false },
        showTriggerLevel: false,
      });
    };
    show("A");
    show("B");
    expect(handles.elements.trigger.getAttribute("aria-valuetext")).toContain("channel B");
  });
});
