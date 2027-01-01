// @vitest-environment happy-dom

import { describe, expect, it, vi } from "vitest";
import { press, settle, text } from "./app_page";
import {
  applied,
  bar,
  barShown,
  barText,
  control,
  errorOf,
  foreign,
  key,
  open,
  puts,
  toggle,
  type,
  useLab,
} from "./config_page";

/** Trigger position and digital thresholds: their fields and sliders. */

vi.mock("../../src/ui-kit/plot/index", () => import("./plot_stub"));
useLab();

const POSITION = "Trigger position in percent";
const THRESHOLD = "PORT0 threshold in volts";
const position = () => control("Trigger position");
const threshold = () => control("PORT0 threshold");
const apply = async (): Promise<void> => press("Apply", ".scope-unsaved");

/** What a drag or a click on the track does. */
async function drag(input: HTMLInputElement, value: string): Promise<void> {
  input.value = value;
  input.dispatchEvent(new Event("input", { bubbles: true }));
  await settle();
}

describe("trigger position", () => {
  it("is typed and dragged in percent, and sent as a ratio", async () => {
    await open();
    expect([control(POSITION).value, position().value]).toEqual(["10", "10"]);
    expect(position().getAttribute("aria-valuetext")).toBe(
      "10 % of the capture is before the trigger",
    );
    await type(POSITION, "7");
    expect([position().value, barText()]).toEqual(["7", expect.stringContaining("1 change")]);
    await apply();
    expect(applied().pre_trigger_ratio).toBe(0.07);
  });

  it("takes a comma, and whole percents from the pointer", async () => {
    await open();
    await type(POSITION, "12,5");
    expect([control(POSITION).value, position().value]).toEqual(["12,5", "12.5"]);
    await drag(position(), "33.4");
    expect([control(POSITION).value, position().value]).toEqual(["33", "33"]);
    await apply();
    expect(applied().pre_trigger_ratio).toBe(0.33);
  });

  it("moves by keys within 0 and 100", async () => {
    await open();
    await key(position(), "ArrowRight");
    expect(control(POSITION).value).toBe("11");
    await key(position(), "ArrowDown", true);
    expect(control(POSITION).value).toBe("1");
    await key(position(), "PageDown");
    expect([control(POSITION).value, position().value]).toEqual(["0", "0"]);
    await key(position(), "End");
    await key(position(), "PageUp");
    expect(control(POSITION).value).toBe("100");
    await key(control(POSITION), "ArrowUp");
    expect(control(POSITION).value).toBe("100");
  });

  it("names a value outside its limits, and is no change when it is back", async () => {
    await open();
    await type(POSITION, "101");
    expect(errorOf(POSITION)).toBe("Between 0 % and 100 %.");
    expect(barText()).toContain("Correct “Trigger position” first.");
    expect(position().value).toBe("10");
    await type(POSITION, "20");
    await drag(position(), "10");
    expect(barShown()).toBe(false);
  });

  it("shows a ratio of another client in short, and leaves it as it is", async () => {
    await open();
    await foreign((config) => {
      config.pre_trigger_ratio = 1 / 3;
    });
    expect(control(POSITION).value).toBe("33.333333");
    await type("Samples", "500");
    await apply();
    expect(applied().pre_trigger_ratio).toBe(1 / 3);
  });

  it("follows another client while the slider has the focus", async () => {
    await open();
    position().focus();
    await foreign((config) => {
      config.pre_trigger_ratio = 0.8;
    });
    expect([position().value, document.activeElement]).toEqual(["80", position()]);
  });

  it("comes back with Discard, and is off without control", async () => {
    await open();
    await drag(position(), "60");
    await press("Discard", ".scope-unsaved");
    expect([control(POSITION).value, position().value]).toEqual(["10", "10"]);
    await press("Observe", "header");
    expect(position().closest("fieldset")?.disabled).toBe(true);
    expect(puts(false)).toHaveLength(0);
  });

  it("stays usable without a trigger, and says where time zero then is", async () => {
    await open();
    await foreign((config) => {
      Object.assign(config.trigger as object, { mode: "none" });
    });
    expect(position().disabled).toBe(false);
    expect(text(".scope-form")).toContain("10 % of the capture is before time zero");
  });
});

describe("digital threshold", () => {
  it("is dragged in steps of 0.1 V within the limits of the oscilloscope", async () => {
    await open();
    expect([threshold().min, threshold().max, threshold().value]).toEqual(["-5", "5", "1.5"]);
    await drag(threshold(), "-2.3333");
    expect([control(THRESHOLD).value, threshold().value]).toEqual(["-2.3", "-2.3"]);
    expect(threshold().getAttribute("aria-valuetext")).toBe("−2.3 V");
    await apply();
    expect(applied().digital_ports[0]?.threshold_v).toBe(-2.3);
  });

  it("moves by keys, ten times as far with Shift", async () => {
    await open();
    await key(threshold(), "ArrowUp");
    expect(control(THRESHOLD).value).toBe("1.6");
    await key(threshold(), "ArrowUp", true);
    expect(control(THRESHOLD).value).toBe("2.6");
    await key(threshold(), "Home");
    expect(control(THRESHOLD).value).toBe("-5");
    await key(threshold(), "End");
    expect(control(THRESHOLD).value).toBe("5");
  });

  it("follows typing, and keeps the usable value under a refused text", async () => {
    await open();
    await type(THRESHOLD, "0,8");
    expect(threshold().value).toBe("0.8");
    await type(THRESHOLD, "9");
    expect(errorOf(THRESHOLD)).toBe("Between −5 V and 5 V.");
    expect(threshold().value).toBe("1.5");
    expect(bar().hidden).toBe(false);
  });

  it("works for a port that is off, and follows another client while focused", async () => {
    await open();
    await toggle("PORT0 D0–D7");
    expect(threshold().disabled).toBe(false);
    threshold().focus();
    await foreign((config) => {
      Object.assign(config.digital_ports[0] as object, { threshold_v: 3.3 });
    });
    expect([threshold().value, document.activeElement]).toEqual(["3.3", threshold()]);
  });

  it("has no slider without the limits of the oscilloscope", async () => {
    await open({
      prepare(page) {
        page.daemon.routes["GET /api/v1/capabilities"] = () => ({ status: 500, body: {} });
      },
    });
    expect(control(THRESHOLD).value).toBe("1.5");
    expect(document.querySelector('[aria-label="PORT0 threshold"]')).toBeNull();
  });
});

/** A finger on a slider: the browser moves the thumb to it at once, scroll or not. */
describe("touch", () => {
  const finger = async (input: HTMLInputElement, kind: string, x = 100, y = 100) => {
    input.dispatchEvent(
      new PointerEvent(kind, { pointerType: "touch", clientX: x, clientY: y, bubbles: true }),
    );
    await settle();
  };

  it.each(["Trigger level", "Trigger position", "PORT0 threshold"])(
    "%s does not move when the touch becomes a scroll",
    async (name) => {
      await open();
      const input = control(name);
      const before = input.value;
      await finger(input, "pointerdown");
      await drag(input, "0.5");
      await finger(input, "pointermove", 110, 80);
      await finger(input, "pointercancel");
      expect([input.value, barShown()]).toEqual([before, false]);
    },
  );

  // At the end of the form nothing scrolls, so the browser cancels nothing.
  it("does not take a swipe that could not scroll any further", async () => {
    await open();
    await finger(position(), "pointerdown");
    await drag(position(), "60");
    await finger(position(), "pointermove", 101, 140);
    await drag(position(), "61");
    await finger(position(), "pointermove", 130, 145);
    await finger(position(), "pointerup", 130, 145);
    expect([control(POSITION).value, position().value, barShown()]).toEqual(["10", "10", false]);

    await finger(position(), "pointerdown");
    await drag(position(), "60");
    await finger(position(), "pointerup");
    expect(control(POSITION).value).toBe("60");
  });

  it("takes a tap when the finger lifts", async () => {
    await open();
    await finger(position(), "pointerdown");
    await drag(position(), "60");
    expect(control(POSITION).value).toBe("10");
    await finger(position(), "pointerup");
    expect([control(POSITION).value, position().value]).toEqual(["60", "60"]);
  });

  it("follows a finger that moves sideways", async () => {
    await open();
    await finger(position(), "pointerdown");
    await drag(position(), "60");
    await finger(position(), "pointermove", 112, 101);
    expect(control(POSITION).value).toBe("60");
    await drag(position(), "70");
    expect(control(POSITION).value).toBe("70");
  });

  // Firefox sends one more `input` after the finger has lifted.
  it.each(["before", "only after"])(
    "takes a tap with its value %s the lift, once",
    async (when) => {
      await open();
      await finger(position(), "pointerdown");
      if (when === "before") await drag(position(), "60");
      await finger(position(), "pointerup");
      await drag(position(), "60");
      expect([control(POSITION).value, position().value]).toEqual(["60", "60"]);
      await drag(position(), "80");
      expect([control(POSITION).value, position().value]).toEqual(["60", "60"]);
    },
  );

  it("is not changed by an input after a drag", async () => {
    await open();
    await finger(position(), "pointerdown");
    await drag(position(), "60");
    await finger(position(), "pointermove", 112, 101);
    await drag(position(), "70");
    await finger(position(), "pointerup", 112, 101);
    await drag(position(), "30");
    expect([control(POSITION).value, position().value]).toEqual(["70", "70"]);
  });

  it.each(["pointerup", "pointercancel"])(
    "is not changed by an input after a scroll that ends in %s",
    async (end) => {
      await open();
      await finger(position(), "pointerdown");
      await drag(position(), "60");
      await finger(position(), "pointermove", 101, 140);
      await finger(position(), end, 101, 140);
      await drag(position(), "60");
      expect([control(POSITION).value, position().value, barShown()]).toEqual(["10", "10", false]);
    },
  );

  // They change the value without a pointer or a key.
  it.each(["pointerup", "pointercancel"])(
    "leaves a later input of a screen reader alone after %s",
    async (end) => {
      await open();
      await finger(position(), "pointerdown");
      await finger(position(), "pointermove", 101, 140);
      await finger(position(), end, 101, 140);
      const event = new Event("input", { bubbles: true });
      Object.defineProperty(event, "timeStamp", { value: performance.now() + 1000 });
      position().value = "40";
      position().dispatchEvent(event);
      await settle();
      expect(control(POSITION).value).toBe("40");
    },
  );

  it("leaves the keys and the next input alone", async () => {
    await open();
    await finger(position(), "pointerdown");
    await finger(position(), "pointercancel");
    await key(position(), "ArrowRight");
    await drag(position(), "40");
    expect(control(POSITION).value).toBe("40");

    await finger(position(), "pointerdown");
    await drag(position(), "60");
    await finger(position(), "pointerup");
    position().dispatchEvent(new Event("change", { bubbles: true }));
    await drag(position(), "70");
    expect(control(POSITION).value).toBe("70");
  });
});
