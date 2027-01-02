// @vitest-environment happy-dom

import { describe, expect, it, vi } from "vitest";
import { apiError, type Call, deferred } from "../contract/fakes";
import { button, plot, press, settle, text, wait } from "./app_page";
import {
  APPLY,
  applied,
  barShown,
  barText,
  choose,
  control,
  errorOf,
  fixture,
  foreign,
  key,
  lab,
  lease,
  level,
  marker,
  open,
  puts,
  slider,
  toggle,
  type,
  useLab,
  withExtSource,
} from "./config_page";

vi.mock("../../src/ui-kit/plot/index", () => import("./plot_stub"));
useLab();

const CHANGED = "The settings changed meanwhile. Your changes are kept.";
const LEAVE = "Apply or discard your changes before you leave Manual.";

describe("draft", () => {
  it("is read-only in Observe, with a way to Manual", async () => {
    await open({}, false);
    expect(text()).toContain("You are watching.");
    expect(control("Sample rate").closest("fieldset")?.disabled).toBe(true);
    expect(barShown()).toBe(false);
    await press("Switch to Manual");
    expect(control("Sample rate").closest("fieldset")?.disabled).toBe(false);
    expect(text()).not.toContain("You are watching.");
  });

  it("says who holds the lock, with the button off", async () => {
    await open({}, false);
    await lease("claude");
    expect(text()).toContain("“claude” holds Manual control. Wait until it is released.");
    expect(button("Switch to Manual").disabled).toBe(true);
  });

  it("counts changes; an edit back to the active value is none", async () => {
    await open();
    await choose("Channel A range", 5000);
    expect(barText()).toContain("1 change");
    await toggle("Channel B");
    expect(barText()).toContain("2 changes");
    await choose("Channel A range", 2000);
    await toggle("Channel B");
    expect(barShown()).toBe(false);
  });

  it("sends the whole configuration with the revision and then is gone", async () => {
    await open();
    await choose("Channel A coupling", "AC");
    await press("Apply", ".scope-unsaved");
    const body = puts(false)[0]?.body;
    expect(body?.["expected_config_revision"]).toBe(3);
    expect(applied().channels[0]?.coupling).toBe("AC");
    // What the form does not offer goes back unchanged.
    expect(applied().pre_trigger_ratio).toBe(0.1);
    expect(barShown()).toBe(false);
    expect(text()).toContain("Settings applied");
  });

  const toast = (): string => document.querySelector(".scope-toast")?.textContent ?? "";

  it("takes the message of success away as soon as the form changes again", async () => {
    await open();
    await choose("Channel A coupling", "AC");
    await press("Apply", ".scope-unsaved");
    expect(toast()).toBe("Settings applied");
    await choose("Channel A range", 5000);
    expect(toast()).toBe("");
  });

  it("takes the message away when a new Apply starts, and when one fails", async () => {
    await open();
    await choose("Channel A coupling", "AC");
    const held = deferred();
    lab.page.daemon.routes[APPLY] = () => held.promise;
    await press("Apply", ".scope-unsaved");
    // Another message may come while an Apply is under way.
    for (const [path, hardware_state] of [
      ["release", "released"],
      ["acquire", "ready"],
    ]) {
      lab.page.daemon.routes[`POST /api/v1/hardware/${path}`] = () => ({
        body: { hardware_state, released: path === "release", message: "" },
      });
    }
    await press("Release USB", "header");
    await press("Release USB", "dialog");
    expect(toast()).toBe("USB released");
    held.resolve(apiError("QueueFull", 503));
    await settle();
    expect(toast()).toBe("");

    await press("Acquire USB", ".scope-banners");
    expect(toast()).toBe("USB acquired");
    lab.page.daemon.routes[APPLY] = () => deferred().promise;
    await press("Apply", ".scope-unsaved");
    expect(toast()).toBe("");
  });

  it("ignores a second press while applying", async () => {
    const held = deferred();
    await open();
    await choose("Channel A coupling", "AC");
    lab.page.daemon.routes[APPLY] = () => held.promise;
    const apply = button("Apply", ".scope-unsaved");
    apply.click();
    apply.click();
    // Enter does not go through the button.
    await key(control("Samples"), "Enter");
    expect(apply.getAttribute("aria-busy")).toBe("true");
    expect(control("Sample rate").closest("fieldset")?.disabled).toBe(true);
    expect(puts(false)).toHaveLength(1);
    held.resolve({
      body: { config_revision: 4, applied: true, config: lab.server.config, warnings: ["Slow."] },
    });
    await settle();
    expect(text()).toContain("Applied with warnings.");
    expect(text()).toContain("Slow.");
  });

  it("follows others, keeps its own fields, and says so", async () => {
    await open();
    await choose("Channel A range", 5000);
    await foreign((config) => {
      config.num_samples = 500;
      (config.channels[0] as { range_mv: number }).range_mv = 1000;
    });
    expect(control("Samples").value).toBe("500");
    expect(control<HTMLSelectElement>("Channel A range").value).toBe("5000");
    expect(barText()).toContain(CHANGED);
    await press("Apply", ".scope-unsaved");
    expect(puts(false)[0]?.body?.["expected_config_revision"]).toBe(4);
    expect(applied().num_samples).toBe(500);
  });

  it("drops an edit that someone else made too, without a word", async () => {
    await open();
    await choose("Channel A range", 5000);
    await foreign((config) => {
      (config.channels[0] as { range_mv: number }).range_mv = 5000;
    });
    expect(barShown()).toBe(false);
    await choose("Channel A coupling", "AC");
    expect(barText()).not.toContain(CHANGED);
  });

  it("keeps the edits after a revision mismatch", async () => {
    await open();
    await choose("Channel A range", 5000);
    // The daemon moved on and the page has not heard of it yet.
    lab.server = { ...lab.server, config_revision: 7 };
    lab.server.config.num_samples = 700;
    await press("Apply", ".scope-unsaved");
    expect(barText()).toContain("Not applied.");
    expect(barText()).toContain(CHANGED);
    expect(control("Samples").value).toBe("700");
    await press("Apply", ".scope-unsaved");
    expect(barShown()).toBe(false);
  });

  it("keeps the edits read-only when Manual is lost, and applies them after it is back", async () => {
    await open();
    await choose("Channel A range", 5000);
    await lease(null);
    expect(barText()).toContain("You no longer have Manual control.");
    expect(button("Apply", ".scope-unsaved").disabled).toBe(true);
    expect(control("Sample rate").closest("fieldset")?.disabled).toBe(true);
    expect(control<HTMLSelectElement>("Channel A range").value).toBe("5000");
    await press("Manual", "header");
    await press("Apply", ".scope-unsaved");
    expect(applied().channels[0]?.range_mv).toBe(5000);
  });

  it("refuses to leave Manual with changes, also from the menu", async () => {
    await open({ size: [800, 480] }, false);
    await press("Inspector", "header");
    await press("Switch to Manual");
    await choose("Channel A range", 5000);
    await press("More", "header");
    const item = [...document.querySelectorAll<HTMLElement>('[role="menuitem"]')].find(
      (entry) => entry.textContent === "Switch to Observe",
    );
    item?.click();
    await settle();
    expect(barText()).toContain(LEAVE);
    expect(
      lab.page.daemon.calls.filter((call) => call.body?.["action"] === "release"),
    ).toHaveLength(0);
    await press("Observe", "header");
    expect(barText()).toContain(LEAVE);
    await press("Discard", ".scope-unsaved");
    await press("Observe", "header");
    expect(text()).toContain("You are watching.");
  });

  it("asks the browser to warn before closing only with changes", async () => {
    await open();
    const asks = (): boolean => {
      const event = new Event("beforeunload", { cancelable: true });
      window.dispatchEvent(event);
      return event.defaultPrevented;
    };
    expect(asks()).toBe(false);
    await choose("Channel A range", 5000);
    expect(asks()).toBe(true);
    await press("Discard", ".scope-unsaved");
    expect(asks()).toBe(false);
  });

  it("applies on Enter in a field, and does not discard on Escape", async () => {
    await open();
    const samples = await type("Samples", "200");
    await key(samples, "Escape");
    expect(barShown()).toBe(true);
    await key(samples, "Enter");
    expect(applied().num_samples).toBe(200);
  });

  it("does not apply on Enter in a browser-only field", async () => {
    await open();
    await choose("Channel A range", 5000);
    await key(control("Wait for Single"), "Enter");
    expect(puts(false)).toHaveLength(0);
  });
});

describe("number fields", () => {
  it("take a comma, keep what is typed, and name the limits", async () => {
    await open();
    const threshold = await type("PORT0 threshold in volts", "2,5");
    expect(threshold.value).toBe("2,5");
    await press("Apply", ".scope-unsaved");
    expect(applied().digital_ports[0]?.threshold_v).toBe(2.5);
    await type("PORT0 threshold in volts", "9");
    expect(errorOf("PORT0 threshold in volts")).toBe("Between −5 V and 5 V.");
    expect(control("PORT0 threshold in volts").getAttribute("aria-invalid")).toBe("true");
  });

  it("name the range for a number below zero, not a separator", async () => {
    await open();
    await type("Samples", "-5");
    expect(errorOf("Samples")).toMatch(/^Between /);
  });

  it("hold Apply back while a field is unusable", async () => {
    await open();
    await choose("Channel A range", 5000);
    const samples = await type("Samples", "10,000");
    expect(errorOf("Samples")).toBe("Type a whole number without separators.");
    expect(button("Apply", ".scope-unsaved").disabled).toBe(true);
    samples.blur();
    expect(samples.value).toBe("10,000");
    await press("Discard", ".scope-unsaved");
    expect(control("Samples").value).toBe("100");
    expect(errorOf("Samples")).toBe("");
  });

  it("step with the arrow keys and stay inside the limits", async () => {
    await open();
    const threshold = control("PORT0 threshold in volts");
    await key(threshold, "ArrowUp");
    expect(threshold.value).toBe("1.6");
    await key(threshold, "ArrowUp", true);
    expect(threshold.value).toBe("2.6");
    await key(threshold, "ArrowDown", true);
    await key(threshold, "ArrowDown");
    expect(barShown()).toBe(false);
  });
});

describe("trigger", () => {
  it("has its level in volts at the probe tip, in slider, field, and marker alike", async () => {
    await open();
    // A: 2 V at the input with a 10x probe.
    expect([slider().min, slider().max, slider().step]).toEqual(["-20", "20", "any"]);
    await type("Trigger level in volts", "3,2");
    expect(slider().value).toBe("3.2");
    expect(slider().getAttribute("aria-valuetext")).toBe("3.2 V");
    expect(marker()).toMatchObject({ channel: "A", levelVolts: 3.2, unsaved: true });
    control("Trigger level in volts").blur();
    slider().value = "-4";
    slider().dispatchEvent(new Event("input", { bubbles: true }));
    await settle();
    expect(level()).toBe("-4");
    plot.dragTrigger(7.0000000001);
    await settle();
    expect([level(), slider().value]).toEqual(["7", "7"]);
    await press("Apply", ".scope-unsaved");
    expect(applied().trigger.threshold_v).toBe(7);
    expect(marker()).toMatchObject({ levelVolts: 7, unsaved: false });
  });

  it("moves a level that no longer fits and brings it back with the range", async () => {
    await open();
    await choose("Channel A probe", 100);
    expect([slider().min, slider().max]).toEqual(["-200", "200"]);
    await type("Trigger level in volts", "150");
    control("Trigger level in volts").blur();
    await choose("Channel A probe", 10);
    expect(level()).toBe("20");
    expect(text()).toContain("Moved to 20 V, the nearest level that this range allows.");
    await choose("Channel A probe", 100);
    expect(level()).toBe("150");
    expect(text()).not.toContain("Moved to");
  });

  it("offers a pin for a port, a number for EXT, and nothing for mode None", async () => {
    await open({ prepare: withExtSource });
    await choose("Source", "PORT0");
    await choose("Pin", 3);
    expect(marker()).toMatchObject({ kind: "digital", bit: 3 });
    expect(document.querySelector('[aria-label="Trigger level"]')).toBeNull();
    await press("Apply", ".scope-unsaved");
    expect(applied().trigger).toMatchObject({ source: "PORT0", digital_pin: 3 });
    await choose("Source", "EXT");
    expect(document.querySelector('[aria-label="Trigger level"]')).toBeNull();
    await type("Trigger level in volts", "50");
    expect(errorOf("Trigger level in volts")).toBe("");
    await press("Apply", ".scope-unsaved");
    expect(applied().trigger).not.toHaveProperty("digital_pin");
    await choose("Mode", "none");
    expect(control("Edge").disabled).toBe(true);
    expect(control("Trigger level in volts").disabled).toBe(true);
    expect(text()).not.toContain("Trigger by itself after");
    expect(marker()).toBeNull();
  });

  it("locks the marker in Observe and says why", async () => {
    await open({}, false);
    expect(marker()).toMatchObject({ locked: true, levelVolts: 0 });
    expect(marker()).toMatchObject({ note: expect.stringContaining("Switch to Manual") });
  });
});

describe("checking before Apply", () => {
  it("shows a bad combination next to the field, without a banner", async () => {
    await open();
    lab.refuse = (config) =>
      config.sample_rate_hz > 5e6 ? ["ConfigInvalid", "sample_rate_hz"] : null;
    await choose("Sample rate", 1e7);
    await wait(400);
    expect(errorOf("Sample rate")).toContain("Too fast for this many channels");
    expect(document.querySelector(".scope-banners")?.textContent).toBe("");
    // It blocks nothing.
    expect(button("Apply", ".scope-unsaved").disabled).toBe(false);
    await choose("Sample rate", 2e6);
    await wait(400);
    expect(errorOf("Sample rate")).toBe("");
  });

  it("names the field that a refused Apply was about", async () => {
    await open();
    lab.refuse = (config) =>
      config.channels[0]?.range_mv === 5000 ? ["ConfigInvalid", "channels[0].range_mv"] : null;
    await choose("Channel A range", 5000);
    await press("Apply", ".scope-unsaved");
    expect(errorOf("Channel A range")).toContain("does not take this value");
    expect(errorOf("Channel B range")).toBe("");
    expect(barText()).toContain("Not applied. Correct “Channel A range”.");
    // The draft stays.
    expect(control<HTMLSelectElement>("Channel A range").value).toBe("5000");
  });

  it("asks once for quick edits and drops an older answer", async () => {
    await open();
    await type("Samples", "2000");
    await type("Samples", "3000");
    await wait(400);
    expect(puts(true)).toHaveLength(1);
    const held = deferred();
    const route = lab.page.daemon.routes[APPLY] as (call: Call) => never;
    lab.page.daemon.routes[APPLY] = () => held.promise;
    await type("Samples", "4000");
    await wait(400);
    lab.page.daemon.routes[APPLY] = route;
    await type("Samples", "5000");
    await wait(400);
    const asked = puts(true).length;
    held.resolve(apiError("ConfigInvalid", 400));
    await settle();
    expect([errorOf("Samples"), errorOf("Sample rate")]).toEqual(["", ""]);
    expect(puts(true)).toHaveLength(asked);
  });

  it("says at once that the source is off", async () => {
    await open();
    await choose("Source", "B");
    expect(errorOf("Source")).toBe("Channel B is off. Switch it on, or choose another source.");
  });
});

describe("this browser only", () => {
  const stored = () => JSON.parse(lab.page.storage.values.get("scope-lab.view") ?? "{}");

  it("acts at once, also in Observe", async () => {
    await open({}, false);
    await type("Wait for Single", "2,5");
    expect(stored().singleTimeoutMs).toBe(2500);
    await type("Wait for Single", "");
    expect(stored().singleTimeoutMs).toBeNull();
    const pin = [...document.querySelectorAll("label")].find((l) => l.textContent === "D3");
    pin?.querySelector("input")?.click();
    await settle();
    expect(stored().hiddenDigitalMask).toBe(8);
    await press("None");
    expect(stored().hiddenDigitalMask).toBe(0xffff);
    await press("All");
    expect(stored().hiddenDigitalMask).toBe(0);
    expect(puts(false)).toHaveLength(0);
    expect(barShown()).toBe(false);
  });

  it("builds its choices from the capabilities", async () => {
    await open({
      prepare: ({ daemon }) => {
        daemon.routes["GET /api/v1/capabilities"] = () => ({
          body: {
            ...fixture("capabilities.json"),
            voltage_ranges_mv: [2000, 4000],
            max_sample_rate_hz: 2000,
          },
        });
      },
    });
    const options = (name: string) =>
      [...control<HTMLSelectElement>(name).options].map((option) => option.textContent);
    expect(options("Channel A range")).toEqual(["±20 V", "±40 V"]);
    // The present rate stays a choice.
    expect(options("Sample rate")).toEqual(["1 kS/s", "2 kS/s", "1 MS/s"]);
  });
});
