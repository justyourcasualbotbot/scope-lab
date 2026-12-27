// @vitest-environment happy-dom

import { describe, expect, it, vi } from "vitest";
import { apiError, deferred, type Route } from "../contract/fakes";
import {
  button,
  captureResponse,
  plot,
  press,
  serveCapture,
  setSize,
  settle,
  text,
  wait,
} from "./app_page";
import {
  APPLY,
  applied,
  barShown,
  barText,
  type Config,
  choose,
  control,
  errorOf,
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
} from "./config_page";

/** Apply sends what the form shows, and nothing that the user neither chose nor was told about. */

vi.mock("../../src/ui-kit/plot/index", () => import("./plot_stub"));
useLab();

const BAR = ".scope-unsaved";
const LEVEL = "Trigger level in volts";
const CHANGED = "The settings changed meanwhile. Your changes are kept.";
const COMBINATION = "The oscilloscope does not take this combination of settings.";
const applyOff = (): boolean => button("Apply", BAR).disabled;
const setTrigger = (trigger: Record<string, unknown>) => (config: Config) => {
  const { digital_pin: _pin, ...rest } = config.trigger as Record<string, unknown>;
  Object.assign(config, { trigger: { ...rest, ...trigger } });
};
const setA = (change: Partial<Config["channels"][number]>) => (config: Config) => {
  Object.assign(config.channels[0] as object, change);
};

describe("refused text", () => {
  it("holds Apply back from another tab, names the field, and is still there", async () => {
    await open();
    await type("Samples", "500000");
    await type("Samples", "5000000");
    await press("Captures");
    expect(barText()).toContain("Correct “Samples” first. Between 1 and 4000000.");
    expect(applyOff()).toBe(true);
    await press("HW Config");
    expect(control("Samples").value).toBe("5000000");
    expect(errorOf("Samples")).toBe("Between 1 and 4000000.");
    // The usable beginning was never meant.
    await type("Samples", "");
    expect(control("Samples").value).toBe("");
    await choose("Channel A coupling", "AC");
    expect(errorOf("Samples")).toBe("Enter a number.");
    await type("Samples", "200");
    await press("Apply", BAR);
    expect(applied().num_samples).toBe(200);
  });

  it("puts back the value from before typing, also an unsaved one", async () => {
    await open();
    await type(LEVEL, "5");
    control(LEVEL).blur();
    await type(LEVEL, "2");
    expect(slider().value).toBe("2");
    await type(LEVEL, "25");
    expect([slider().value, marker()]).toMatchObject(["5", { levelVolts: 5 }]);
    expect(level()).toBe("25");
    // A value from elsewhere wins over the text.
    plot.dragTrigger(7);
    await settle();
    expect([level(), errorOf(LEVEL)]).toEqual(["7", ""]);
  });

  it("is checked again when its limits change", async () => {
    await open();
    await type(LEVEL, "25");
    control(LEVEL).blur();
    await choose("Channel A coupling", "AC");
    expect(level()).toBe("25");
    await choose("Channel A range", 1000);
    expect(errorOf(LEVEL)).toBe("Between −10 V and 10 V.");
    expect(applyOff()).toBe(true);
    await choose("Channel A range", 5000);
    expect([level(), errorOf(LEVEL), slider().value]).toEqual(["25", "", "25"]);
    await press("Apply", BAR);
    expect(applied().trigger.threshold_v).toBe(25);
  });

  it("alone is an unsaved change: it can be discarded, and Manual is not left", async () => {
    await open();
    await type("Samples", "");
    expect(barShown()).toBe(true);
    expect(barText()).not.toContain("0 changes");
    await press("Observe", "header");
    expect(barText()).toContain("before you leave Manual");
    await press("Discard", BAR);
    expect(control("Samples").value).toBe("100");
    expect(barShown()).toBe(false);
  });

  it("goes with its field, when the mode hides that", async () => {
    await open();
    await type("Trigger by itself after", "90000");
    expect(errorOf("Trigger by itself after")).toBe("Between 0 and 60000.");
    expect(applyOff()).toBe(true);
    await choose("Mode", "normal");
    expect(applyOff()).toBe(false);
    await press("Apply", BAR);
    expect(applied().trigger).toMatchObject({ mode: "normal", auto_trigger_ms: 100 });
  });

  it("of a browser-only field never blocks Apply", async () => {
    await open();
    await choose("Channel A range", 5000);
    await type("Wait for Single", "50");
    await type("Wait for Single", "500");
    expect(errorOf("Wait for Single")).toBe("Between 0.1 and 300.");
    expect(applyOff()).toBe(false);
    // Not the usable beginning.
    expect(lab.page.app.ui.view().singleTimeoutMs).toBeNull();
    await press("Captures");
    await press("HW Config");
    expect(control("Wait for Single").value).toBe("500");
  });

  it("does not stay over a foreign value because its text was usable", async () => {
    await open();
    await type("Samples", "200");
    await type("Samples", "100");
    await foreign((config) => {
      config.num_samples = 5000;
    });
    expect([control("Samples").value, barShown()]).toEqual(["5000", false]);
  });

  it("takes a minus sign on phones where a value can be negative", async () => {
    await open();
    expect(control(LEVEL).inputMode).toBe("text");
    expect(control("PORT0 threshold in volts").inputMode).toBe("text");
    expect(control("Samples").inputMode).toBe("numeric");
    expect(control("Wait for Single").inputMode).toBe("decimal");
  });
});

describe("changes by others", () => {
  it("move an edited level into a smaller range, and say so", async () => {
    await open();
    await type(LEVEL, "15");
    control(LEVEL).blur();
    await foreign(setA({ range_mv: 200 }));
    expect([level(), slider().value]).toEqual(["2", "2"]);
    expect(text()).toContain("Moved to 2 V, the nearest level that this range allows.");
    await foreign(setA({ range_mv: 2000 }));
    expect(level()).toBe("15");
    expect(text()).not.toContain("Moved to");
  });

  it("reach the level while only the range is edited", async () => {
    lab.server.config.trigger.threshold_v = 15;
    await open();
    await choose("Channel A range", 1000);
    expect(level()).toBe("10");
    await foreign(setTrigger({ threshold_v: 3 }));
    expect(level()).toBe("3");
    expect(text()).not.toContain("Moved to");
    await press("Apply", BAR);
    expect(applied().trigger.threshold_v).toBe(3);
  });

  it("drop the pin of another source, and say so", async () => {
    setTrigger({ source: "PORT0", digital_pin: 0 })(lab.server.config);
    await open();
    await choose("Pin", 3);
    await toggle("Channel B");
    await foreign(setTrigger({ source: "PORT1", digital_pin: 12 }));
    expect(control<HTMLSelectElement>("Pin").value).toBe("12");
    expect(barText()).toContain("1 change");
    expect(text(".scope-banners")).toContain("“Trigger pin”");
    await press("Apply", BAR);
    expect(applied().trigger).toMatchObject({ source: "PORT1", digital_pin: 12 });
  });

  it("leave no bar without a change", async () => {
    setTrigger({ source: "PORT0", digital_pin: 0 })(lab.server.config);
    await open();
    await choose("Pin", 3);
    await foreign(setTrigger({ source: "A" }));
    expect(barShown()).toBe(false);
    expect(text(".scope-banners")).toContain("“Trigger pin”");
  });
});

describe("source and pin", () => {
  it("come back together without a change", async () => {
    setTrigger({ source: "PORT0", digital_pin: 3 })(lab.server.config);
    await open();
    await choose("Source", "A");
    expect(barText()).toContain("1 change");
    await choose("Source", "PORT0");
    expect([control<HTMLSelectElement>("Pin").value, barShown()]).toEqual(["3", false]);
  });
});

describe("marker", () => {
  it("gets the draft's level back, also when that did not change", async () => {
    await open();
    await choose("Channel A range", 200);
    for (const volts of [12, 18, 20]) {
      plot.dragTrigger(volts);
      await settle();
      expect(marker()).toMatchObject({ levelVolts: 2 });
      expect([level(), slider().value]).toEqual(["2", "2"]);
    }
  });

  it("sets the level of the next capture on a capture, in Manual only", async () => {
    await open({
      prepare: (prepared) => {
        serveCapture(prepared, "cap-1");
        prepared.daemon.routes["POST /api/v1/capture"] = () => ({ body: captureResponse("cap-1") });
      },
    });
    await press("Single", "header");
    await wait(100);
    expect(marker()).toMatchObject({
      levelVolts: 0,
      locked: false,
      note: expect.stringContaining("for the next capture"),
    });
    await press("Observe", "header");
    expect(marker()).toBeNull();
  });
});

describe("slider", () => {
  it("holds any level, and follows a change of its limits", async () => {
    await open();
    await choose("Channel A range", 20000);
    await type(LEVEL, "0.55");
    control(LEVEL).blur();
    expect(slider().value).toBe("0.55");
    await choose("Channel A range", 100);
    expect([slider().max, slider().value, level()]).toEqual(["1", "0.55", "0.55"]);
    await key(slider(), "ArrowRight");
    expect([slider().value, level()]).toEqual(["0.56", "0.56"]);
    await key(slider(), "End");
    expect(level()).toBe("1");
  });

  it("says levels below a millivolt", async () => {
    setA({ range_mv: 10, probe_attenuation: 1 })(lab.server.config);
    await open();
    await type(LEVEL, "0.0014");
    expect(slider().getAttribute("aria-valuetext")).toBe("0.0014 V");
  });
});

describe("refusals", () => {
  it("say what is wrong before and after Apply when no field is found", async () => {
    await open();
    lab.refuse = (config) =>
      config.sample_rate_hz > 1e6 || config.resolution_bits > 12 ? "ConfigInvalid" : null;
    await choose("Sample rate", 2e6);
    await choose("Resolution", 16);
    await wait(400);
    expect(barText()).toContain(COMBINATION);
    await press("Apply", BAR);
    await wait(400);
    expect(barText()).toContain(`Not applied. ${COMBINATION}`);
  });

  it("count a request that the daemon cannot read as one", async () => {
    await open();
    lab.refuse = (config) => (config.trigger.auto_trigger_ms > 5000 ? "BadRequest" : null);
    await type("Trigger by itself after", "9000");
    await wait(400);
    expect(errorOf("Trigger by itself after")).toContain("Too long");
    await press("Apply", BAR);
    await wait(400);
    expect(barText()).toContain("Not applied. Correct “Trigger by itself after”.");
    expect(barText()).not.toContain("Reload");
  });

  it("unlock the form before looking for the field", async () => {
    await open();
    lab.refuse = (config) => (config.resolution_bits > 12 ? "ConfigInvalid" : null);
    await choose("Resolution", 16);
    const route = lab.page.daemon.routes[APPLY];
    lab.page.daemon.routes[APPLY] = (call) =>
      call.query.get("dry_run") === "true"
        ? deferred().promise
        : (route as NonNullable<typeof route>)(call);
    await press("Apply", BAR);
    await wait(400);
    expect(control("Samples").closest("fieldset")?.disabled).toBe(false);
  });

  it("stop an outdated search", async () => {
    await open();
    lab.refuse = () => "ConfigInvalid";
    await choose("Sample rate", 2e6);
    const held = deferred();
    const route = lab.page.daemon.routes[APPLY] as Route;
    // The settings are refused at once; the first question about a single field hangs.
    lab.page.daemon.routes[APPLY] = (call) => (puts(true).length > 1 ? held.promise : route(call));
    await wait(400);
    expect(puts(true)).toHaveLength(2);
    await choose("Channel A range", 5000);
    lab.page.daemon.routes[APPLY] = route;
    held.resolve(apiError("ConfigInvalid", 400));
    await settle();
    expect(puts(true)).toHaveLength(2);
  });

  it("make room for the reason why Apply is off", async () => {
    await open();
    lab.refuse = () => "ConfigInvalid";
    await choose("Channel A range", 5000);
    await press("Apply", BAR);
    await lease(null);
    expect(barText()).toContain("You no longer have Manual control.");
    expect(barText()).not.toContain("Not applied.");
  });
});

describe("Apply without an answer", () => {
  const swallow = (arrives: boolean): void => {
    lab.page.daemon.routes[APPLY] = (call) => {
      if (arrives) lab.server = { config_revision: 4, config: call.body?.["config"] as Config };
      return apiError("RequestTimeout", 504);
    };
  };

  it("says so when the settings did arrive", async () => {
    await open();
    await choose("Channel A range", 5000);
    swallow(true);
    await press("Apply", BAR);
    expect(barShown()).toBe(false);
    expect(text()).toContain("The settings did arrive and are active.");
  });

  it("keeps the changes when they did not", async () => {
    await open();
    await choose("Channel A range", 5000);
    swallow(false);
    await press("Apply", BAR);
    expect(barText()).toContain("1 change");
    expect(barText()).toContain("not clear whether the settings arrived");
    await foreign((config) => {
      config.num_samples = 500;
    });
    expect(barText()).toContain(CHANGED);
  });
});

describe("focus", () => {
  it("goes to a visible place after Discard with a closed drawer", async () => {
    await open({ size: [800, 480] }, false);
    await press("Inspector", "header");
    await press("Switch to Manual");
    await choose("Channel A range", 5000);
    await press("Close inspector");
    button("Discard", BAR).focus();
    await press("Discard", BAR);
    expect(document.activeElement?.textContent).toBe("Inspector");
    setSize(1600, 900);
  });

  it("is not taken back after Enter", async () => {
    await open();
    const held = deferred();
    const samples = await type("Samples", "200");
    lab.page.daemon.routes[APPLY] = () => held.promise;
    await key(samples, "Enter");
    const other = button("Observe", "header");
    other.focus();
    held.resolve(apiError("ConfigInvalid", 400));
    await settle();
    expect(document.activeElement).toBe(other);
  });
});
