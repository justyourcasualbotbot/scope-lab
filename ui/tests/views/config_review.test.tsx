// @vitest-environment happy-dom

import { describe, expect, it, vi } from "vitest";
import type { AcquisitionConfig } from "../../src/views/config_fields";
import { apiError } from "../contract/fakes";
import { hardwareConfig, press, settle, text, wait } from "./app_page";
import {
  APPLY,
  applied,
  bar,
  barShown,
  barText,
  type Config,
  choose,
  control,
  errorOf,
  foreign,
  key,
  lab,
  level,
  open,
  puts,
  slider,
  toggle,
  type,
  useLab,
  withExtSource,
} from "./config_page";

vi.mock("../../src/ui-kit/plot/index", () => import("./plot_stub"));

const LEVEL = "Trigger level in volts";
const BAR = ".scope-unsaved";
const COMBINATION = "does not take this combination";

useLab();

describe("An Apply that arrived without an answer", () => {
  const unanswered = (): void => {
    lab.page.daemon.routes[APPLY] = (call) => {
      if (call.query.get("dry_run") === "true") return { body: {} };
      lab.server = { config_revision: 4, config: call.body?.["config"] as Config };
      return apiError("RequestTimeout", 504);
    };
  };

  it("leaves no level behind that comes back with a wider range", async () => {
    await open();
    await type(LEVEL, "15");
    control(LEVEL).blur();
    await choose("Channel A range", 1000);
    expect(level()).toBe("10");
    unanswered();
    await press("Apply", BAR);
    expect(barShown()).toBe(false);
    expect(text()).not.toContain("the nearest level that this range allows");
    await choose("Channel A range", 5000);
    expect(level()).toBe("10");
  });
});

describe("Numbers", () => {
  it("are refused when they are too large to be one", async () => {
    await open({ prepare: withExtSource });
    await choose("Source", "EXT");
    await type(LEVEL, `1${"0".repeat(309)}`);
    expect(errorOf(LEVEL)).toContain("too large");
  });

  it("are not rounded into their limits", async () => {
    await open();
    await choose("Channel A range", 2000);
    await type(LEVEL, "20.0000004");
    expect(errorOf(LEVEL)).toContain("Between");
  });

  it("show what Enter sends", async () => {
    await open();
    await choose("Channel A range", 2000);
    const field = await type(LEVEL, "1.12345678");
    await key(field, "Enter");
    expect(applied().trigger.threshold_v).toBe(1.123457);
    expect(level()).toBe("1.123457");
  });

  it("can be the limit that the message names", async () => {
    await open();
    await foreign((config) => {
      const [a] = config.channels;
      if (a) Object.assign(a, { range_mv: 1000, offset_v: 0.1234566, probe_attenuation: 1 });
    });
    await type(LEVEL, "5");
    const limit = /and ([\d.]+) V/.exec(errorOf(LEVEL))?.[1] ?? "";
    await type(LEVEL, limit);
    expect(errorOf(LEVEL)).toBe("");
    await press("Apply", BAR);
    expect(applied().trigger.threshold_v).toBeLessThanOrEqual(1.1234566);
  });

  it("leave the arrow keys with a modifier to the browser", async () => {
    await open();
    const field = await type(LEVEL, "0.5");
    const event = new KeyboardEvent("keydown", {
      key: "ArrowUp",
      metaKey: true,
      bubbles: true,
      cancelable: true,
    });
    field.dispatchEvent(event);
    await settle();
    expect(event.defaultPrevented).toBe(false);
    expect(level()).toBe("0.5");
  });

  it("do not apply while an input method composes", async () => {
    await open();
    const field = await type(LEVEL, "0.5");
    field.dispatchEvent(
      new KeyboardEvent("keydown", { key: "Enter", isComposing: true, bubbles: true }),
    );
    await settle();
    expect(puts(false)).toHaveLength(0);
  });
});

describe("Problems that the page knows by itself", () => {
  it("are not asked about, and not explained twice", async () => {
    await open();
    lab.refuse = () => "ConfigInvalid";
    await choose("Source", "B");
    await wait(2000);
    expect(puts(true)).toHaveLength(0);
    expect(errorOf("Source")).toContain("Channel B is off");
    expect(barText()).not.toContain(COMBINATION);
  });

  it("are named after a refused Apply without any input", async () => {
    await open();
    lab.refuse = () => "ConfigInvalid";
    await toggle("Channel A");
    for (const box of document.querySelectorAll<HTMLInputElement>(
      '.scope-form input[type="checkbox"]:checked',
    )) {
      box.click();
    }
    await settle();
    // The source is off as well: only the inputs are of interest here.
    await choose("Mode", "none");
    await press("Apply", BAR);
    expect(barText()).toContain("Switch on at least one channel");
    expect(barText()).not.toContain(COMBINATION);
  });
});

describe("The background check", () => {
  it("keeps what it found through a refused Apply", async () => {
    await open();
    lab.refuse = (config) =>
      config.sample_rate_hz > 1000 ? ["ConfigInvalid", "sample_rate_hz"] : null;
    await choose("Channel A range", 5000);
    await wait(2000);
    const asked = puts(true).length;
    expect(asked).toBeGreaterThan(0);
    await press("Apply", BAR);
    expect(puts(false)).toHaveLength(1);
    expect(barText()).toContain("Not applied. Correct “Sample rate”.");
    await wait(2000);
    expect(puts(true)).toHaveLength(asked);
  });
});

describe("A refused text", () => {
  it("does not bring back an edit that became active meanwhile", async () => {
    await open();
    await type(LEVEL, "5");
    control(LEVEL).blur();
    await type(LEVEL, "25");
    await foreign((config) => {
      config.trigger.threshold_v = 5;
    });
    await foreign((config) => {
      config.trigger.threshold_v = 1;
    });
    expect(Number(slider().value)).toBe(1);
    await type(LEVEL, "250");
    expect(Number(slider().value)).toBe(1);
  });
});

describe("Half-typed numbers", () => {
  it("are not taken for a choice when someone else changes the settings", async () => {
    await open();
    await type(LEVEL, "1");
    await foreign((config) => {
      config.num_samples = 500;
    });
    await type(LEVEL, "1x");
    expect(Number(slider().value)).toBe(0);
  });
});

describe("An Apply with a broken answer", () => {
  it("reads the settings again", async () => {
    await open();
    await choose("Channel A range", 5000);
    lab.page.daemon.routes[APPLY] = (call) => {
      if (call.query.get("dry_run") !== "true") {
        lab.server = { config_revision: 4, config: call.body?.["config"] as Config };
      }
      return { body: "not the answer" };
    };
    await press("Apply", BAR);
    await wait(100);
    expect(barShown()).toBe(false);
    expect(text()).toContain("The settings did arrive and are active.");
    expect(bar().hidden).toBe(true);
  });
});

describe("A mark of the check", () => {
  const RANGE = "Channel A range";

  async function marked(field = "channels[0].range_mv"): Promise<void> {
    await open();
    lab.refuse = (config) =>
      config.channels[0]?.range_mv === 20000 ? ["ConfigInvalid", field] : null;
    await choose(RANGE, 20000);
    await wait(2000);
  }

  it("stays while another field changes, and goes with its own value", async () => {
    await marked();
    await type("Samples", "200");
    expect(errorOf(RANGE)).toContain("does not take this value");
    await choose(RANGE, 5000);
    expect(errorOf(RANGE)).toBe("");
  });

  it("gives way to what Apply was told", async () => {
    await marked();
    lab.refuse = () => ["ConfigInvalid", "sample_rate_hz"];
    await press("Apply", BAR);
    expect(barText()).toContain("Not applied. Correct “Sample rate”.");
    expect(errorOf(RANGE)).toBe("");
  });
});

describe("A refused field that is not on screen", () => {
  it.each([
    ["trigger.auto_trigger_ms", { mode: "normal" }],
    ["trigger.digital_pin", { source: "A" }],
    ["trigger.threshold_v", { source: "PORT0" }],
  ] as const)("is not marked: %s", async (path, trigger) => {
    // Loaded here: at the top it would pull in the plot before its stand-in is ready.
    const { refusedField } = await import("../../src/views/config_fields");
    const { config } = hardwareConfig();
    Object.assign(config.trigger, trigger);
    expect(refusedField(config as unknown as AcquisitionConfig, path)).toEqual({});
  });
});

describe("A refused channel or port", () => {
  it("is said by its checkbox too, with an ID of its own", async () => {
    await open();
    for (const [field, name] of [
      ["channels[1].enabled", "Channel B"],
      ["digital_ports[0].enabled", "PORT0 D0–D7"],
    ] as const) {
      lab.refuse = () => ["ConfigInvalid", field];
      await toggle(name);
      await wait(2000);
      expect(control(name).getAttribute("aria-invalid"), name).toBe("true");
      expect(errorOf(name), name).toContain("does not take this value");
      await press("Discard", BAR);
      expect(control(name).getAttribute("aria-invalid"), name).toBe("false");
    }
    const id = control("PORT0 D0–D7").closest("fieldset")?.querySelector("p[id]")?.id;
    expect(id).not.toBe("digital-PORT0-problem");
  });
});
