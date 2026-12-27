// @vitest-environment happy-dom
import { beforeEach, describe, expect, it, vi } from "vitest";
import { PlotHandles } from "../../src/ui-kit/plot/plot_handles";
import type { InteractionTarget } from "../../src/ui-kit/plot/plot_interaction";
import { handleKey } from "../../src/ui-kit/plot/plot_keys";
import { PlotMarks } from "../../src/ui-kit/plot/plot_marks";

const lane = { channel: "A", tag: "A", minVolts: -2, maxVolts: 2 } as const;

let marks: PlotMarks;
let target: InteractionTarget;

beforeEach(() => {
  document.body.innerHTML = "";
  const scroller = document.createElement("div");
  document.body.append(scroller);
  marks = new PlotMarks(() => {});
  marks.setCursors({ t1Ns: 100, t2Ns: 200 });
  marks.setVoltage({ channel: "A", v1Volts: 0, v2Volts: 1 });
  target = {
    scroller,
    handles: new PlotHandles(scroller),
    timeScale: () => ({ view: { tStartNs: 0, tEndNs: 1000 }, left: 0, width: 500 }),
    cursorValue: (id) => marks.value(id),
    voltageLane: () => lane,
    moveCursor: (id, value) => marks.move(id, value),
  } as Partial<InteractionTarget> as InteractionTarget;
});

function key(id: "T1" | "V1" | "V2", name: string, shiftKey = false): boolean {
  const element = target.handles.elements[id];
  element.hidden = false;
  element.focus();
  return handleKey(target, new KeyboardEvent("keydown", { key: name, shiftKey }));
}

describe("keys on a cursor", () => {
  it("move V1 up and down in volts, ten steps with Shift, and stop at the range", () => {
    expect(key("V1", "ArrowUp")).toBe(true);
    expect(marks.value("V1")).toBeCloseTo(0.02);
    key("V1", "ArrowDown", true);
    expect(marks.value("V1")).toBeCloseTo(-0.18);
    key("V1", "End");
    expect(marks.value("V1")).toBe(2);
    key("V1", "ArrowUp");
    expect(marks.value("V1")).toBe(2);
    key("V2", "Home");
    expect(marks.value("V2")).toBe(-2);
  });

  it("move T1 in time and leave other keys to the browser", () => {
    expect(key("T1", "ArrowRight")).toBe(true);
    expect(marks.value("T1")).toBe(102);
    expect(key("T1", "a")).toBe(false);
  });

  it("keep both moves of one frame, although the page answers after the first one", () => {
    const seen = { t1Ns: 100, t2Ns: 200 };
    marks.move("T1", 110);
    marks.move("T2", 220);
    marks.report({
      // As the page does: it takes the value over and hands the pair back to the plot.
      onCursorMove: (id, value) => {
        seen[id === "T1" ? "t1Ns" : "t2Ns"] = value;
        marks.setCursors({ ...seen });
      },
    });
    expect(seen).toEqual({ t1Ns: 110, t2Ns: 220 });
    expect(marks.value("T2")).toBe(220);
  });

  it("report each moved cursor once per frame, with the newest value", () => {
    const moved = vi.fn();
    key("V1", "ArrowUp");
    key("V1", "ArrowUp");
    key("T1", "ArrowLeft");
    marks.report({ onCursorMove: moved });
    marks.report({ onCursorMove: moved });
    expect(moved.mock.calls).toEqual([
      ["V1", expect.closeTo(0.04)],
      ["T1", 98],
    ]);
  });
});
