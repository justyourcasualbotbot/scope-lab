// @vitest-environment happy-dom

import { expect, it, vi } from "vitest";
import { plot, press, settle, text, wait } from "./app_page";
import {
  applied,
  barShown,
  type Config,
  control,
  foreign,
  lab,
  lease,
  open,
  puts,
  useLab,
  withExtSource,
} from "./config_page";

/**
 * Short random sequences of everything that can happen to the form. Two rules hold after each step:
 * Apply sends what the form shows, and a change of the user is never lost without a message.
 */

vi.mock("../../src/ui-kit/plot/index", () => import("./plot_stub"));
useLab();

const SEQUENCES = 200;
const STEPS = 4;
const BAR = ".scope-unsaved";
const LEVEL = "Trigger level in volts";
const SLIDER = '[aria-label="Trigger level"]';
const POSITION = "Trigger position in percent";
const THRESHOLD = "PORT0 threshold in volts";

/** A small generator with a seed, so that a failure can be repeated. */
function generator(seed: number): () => number {
  let state = seed;
  return () => {
    state = (state + 0x6d2b79f5) | 0;
    let t = Math.imul(state ^ (state >>> 15), 1 | state);
    t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;
    return ((t ^ (t >>> 14)) >>> 0) / 2 ** 32;
  };
}

/** What the page says about a control when it drops its change. */
const NAMES: Record<string, string> = {
  [LEVEL]: "Trigger level",
  Pin: "Trigger pin",
  "PORT0 threshold in volts": "PORT0 threshold",
  [POSITION]: "Trigger position",
};

type Shown = Record<string, string>;

/** The form as `Shown` for a configuration. */
function expectedForm(config: Config): Shown {
  const { trigger } = config as unknown as {
    trigger: Config["trigger"] & { digital_pin?: number };
  };
  const form: Shown = {
    Source: trigger.source,
    Mode: trigger.mode,
    Edge: trigger.direction,
    "Sample rate": String(config.sample_rate_hz),
    Samples: String(config.num_samples),
    Resolution: String(config.resolution_bits),
    "PORT0 threshold in volts": String(config.digital_ports[0]?.threshold_v),
    [POSITION]: String(Math.round(config.pre_trigger_ratio * 1e8) / 1e6),
  };
  for (const entry of config.channels) {
    form[`Channel ${entry.channel}`] = String(entry.enabled);
    form[`Channel ${entry.channel} range`] = String(entry.range_mv);
    form[`Channel ${entry.channel} coupling`] = entry.coupling;
    form[`Channel ${entry.channel} probe`] = String(entry.probe_attenuation);
  }
  if (trigger.source.startsWith("PORT")) form["Pin"] = String(trigger.digital_pin);
  else form[LEVEL] = String(trigger.threshold_v);
  if (trigger.mode === "auto") form["Trigger by itself after"] = String(trigger.auto_trigger_ms);
  return form;
}

function shownForm(): Shown {
  const form: Shown = {};
  for (const element of document.querySelectorAll<HTMLInputElement>(
    ".scope-form :is(input:not([type=range]), select)",
  )) {
    const label = element.id && document.querySelector(`label[for="${element.id}"]`)?.textContent;
    const name = element.getAttribute("aria-label") ?? label ?? "";
    // The profiles are no setting of the form.
    if (name === "Profile") continue;
    // The fixture has no second port to switch on.
    if (name.startsWith("PORT0 D")) continue;
    form[name] =
      element.type === "checkbox" ? String(element.checked) : element.value.replace(",", ".");
  }
  return form;
}

const refused = (name: string): boolean =>
  /number|Between|At /.test(
    (control(name).getAttribute("aria-describedby") ?? "")
      .split(" ")
      .map((id) => document.getElementById(id)?.textContent ?? "")
      .join(""),
  );

const dismiss = (): void =>
  document.querySelector<HTMLButtonElement>('.scope-banners [aria-label="Dismiss"]')?.click();

it("shows what it sends, and loses nothing without a word", async () => {
  await open({ prepare: withExtSource });
  const tick = () => vi.advanceTimersByTimeAsync(0);
  let sends = 0;
  let drops = 0;
  let blocks = 0;

  for (let seed = 1; seed <= SEQUENCES; seed += 1) {
    const random = generator(seed);
    const pick = <T,>(list: readonly T[]): T => list[Math.floor(random() * list.length)] as T;
    const log: string[] = [];
    const why = (): string => `seed ${seed}: ${log.join(" | ")}`;
    let manual = true;
    let form = shownForm();
    const chosen: Shown = {};
    const levels = [document.querySelector<HTMLInputElement>(SLIDER)?.value];

    const enter = (name: string, value: string, event: string): void => {
      const element = control(name);
      if (element.closest("fieldset")?.disabled || element.disabled) return;
      element.focus();
      if (element.type === "checkbox") element.click();
      else {
        element.value = value;
        element.dispatchEvent(new Event(event, { bubbles: true }));
      }
    };
    const has = (name: string): boolean => form[name] !== undefined;
    /** Each returns the control that it was about. */
    const user: Record<string, () => Promise<string | undefined>> = {
      type: async () => {
        const name = pick([
          LEVEL,
          LEVEL,
          "Samples",
          THRESHOLD,
          "Trigger by itself after",
          POSITION,
        ]);
        if (!has(name)) return undefined;
        const whole = pick(["15", "2,5", "-0.3", "", "x", "150", "5000000", "90000"]);
        log.push(`type ${name} ${whole}`);
        // Entering the field anew begins a new text.
        control(name).blur();
        for (let end = Math.min(1, whole.length); end <= whole.length; end += 1) {
          enter(name, whole.slice(0, end), "input");
        }
        if (random() < 0.5) control(name).blur();
        return name;
      },
      slide: async () => {
        if (!has(LEVEL) || document.querySelector(SLIDER) === null) return undefined;
        const { min, max } = control("Trigger level");
        const value = String(Number(min) + random() * (Number(max) - Number(min)));
        log.push(`slide ${value}`);
        enter("Trigger level", value, "input");
        return LEVEL;
      },
      slideOther: async () => {
        const [slider, name, min, max] = pick([
          ["Trigger position", POSITION, 0, 100],
          ["PORT0 threshold", THRESHOLD, -5, 5],
        ] as const);
        const value = String(min + random() * (max - min));
        log.push(`slide ${slider} ${value}`);
        enter(slider, value, "input");
        return name;
      },
      drag: async () => {
        const volts = random() * 40 - 20;
        log.push(`drag ${volts}`);
        plot.dragTrigger(volts);
        return LEVEL;
      },
      select: async () => {
        const [name, values] = pick([
          ["Channel A range", ["200", "1000", "2000", "20000"]],
          ["Channel B range", ["200", "2000"]],
          ["Channel A probe", ["1", "10", "100"]],
          ["Channel A coupling", ["AC", "DC"]],
          ["Source", ["A", "B", "EXT", "PORT0", "PORT1"]],
          ["Mode", ["auto", "normal", "none"]],
          ["Pin", ["0", "3", "8", "12"]],
          ["Channel B", [""]],
        ] as const);
        if (!has(name)) return undefined;
        const options = [...(control(name).querySelectorAll("option") ?? [])].map((o) => o.value);
        const value = pick(values.filter((v) => options.length === 0 || options.includes(v)));
        if (value === undefined) return undefined;
        log.push(`select ${name} ${value}`);
        enter(name, value, "change");
        return name;
      },
    };
    const changeTabs = async (): Promise<undefined> => {
      log.push("tabs");
      await press("Captures");
      await press("HW Config");
    };
    const others: Record<string, () => Promise<void>> = {
      foreign: async () => {
        const source = pick(["A", "A", "B", "PORT0", "PORT1"]);
        const change = {
          a: pick([200, 1000, 2000, 20000]),
          level: pick([0, 0.1, 1.5, 15]),
          mode: pick(["auto", "normal"]),
          samples: pick([100, 500]),
          ratio: pick([0.1, 0.5, 1 / 3]),
          volts: pick([1.5, 3.3]),
        };
        log.push(`foreign ${source} ${JSON.stringify(change)}`);
        await foreign((config) => {
          Object.assign(config.channels[0] as object, { range_mv: change.a });
          config.num_samples = change.samples;
          config.pre_trigger_ratio = change.ratio;
          Object.assign(config.digital_ports[0] as object, { threshold_v: change.volts });
          const pin = source === "PORT0" ? 5 : 9;
          const { digital_pin: _old, ...rest } = config.trigger as Record<string, unknown>;
          const trigger = { ...rest, source, threshold_v: change.level, mode: change.mode };
          Object.assign(config, {
            trigger: source.startsWith("PORT") ? { ...trigger, digital_pin: pin } : trigger,
          });
        });
      },
      lease: async () => {
        log.push(manual ? "lease lost" : "lease back");
        manual = !manual;
        if (manual) await press("Manual", "header");
        else await lease(null);
      },
    };

    await others["foreign"]?.();
    dismiss();
    form = shownForm();
    levels.push(document.querySelector<HTMLInputElement>(SLIDER)?.value);
    for (let step = 0; step < STEPS; step += 1) {
      const before = form;
      const mine = random() < 0.7;
      // Building the tab again is slow, so it is a rare step.
      const act = random() < 0.1 ? changeTabs : pick(Object.values(user));
      const touched = mine ? await act() : undefined;
      if (!mine) await pick(Object.values(others))();
      await tick();
      form = shownForm();
      if (touched !== undefined && form[touched] !== before[touched]) {
        chosen[touched] = form[touched] ?? "";
      }
      // What the user did can undo an earlier choice; what others do has to be told.
      const banner = mine ? "" : text(".scope-banners");
      const active = expectedForm(lab.server.config);
      for (const [name, value] of Object.entries(chosen)) {
        if (form[name] === value) {
          // Someone else chose the same: it is no change any more.
          if (active[name] === value) delete chosen[name];
          continue;
        }
        delete chosen[name];
        if (mine) continue;
        drops += 1;
        const moved = name === LEVEL && text(".scope-form").includes("Moved to");
        const told = moved || banner.includes(`“${NAMES[name] ?? name}”`);
        expect(told, `${why()}: ${name} ${value} lost`).toBe(true);
      }
      dismiss();
      // Refused text changes nothing, not even with its usable beginning.
      if (touched !== undefined && before[LEVEL] !== undefined && refused(touched)) {
        const level = levels.at(-1);
        if (level !== undefined) expect(control("Trigger level").value, why()).toBe(level);
      }
      levels.push(document.querySelector<HTMLInputElement>(SLIDER)?.value);
      for (const [name, slider] of [
        [POSITION, "Trigger position"],
        [THRESHOLD, "PORT0 threshold"],
      ] as const) {
        if (!refused(name)) {
          expect(Number(control(slider).value), why()).toBeCloseTo(Number(form[name]), 5);
        }
      }
      if (form[LEVEL] !== undefined && plot.marker?.kind === "analog") {
        const slider = control("Trigger level");
        if (!refused(LEVEL)) expect(String(plot.marker.levelVolts), why()).toBe(form[LEVEL]);
        if (barShown() && Math.abs(plot.marker.levelVolts) <= Number(slider.max)) {
          expect(Number(slider.value), why()).toBe(plot.marker.levelVolts);
        }
      }
    }

    if (!manual) await press("Manual", "header");
    if (barShown()) {
      const names = Object.keys(form).filter(refused);
      const before = puts(false).length;
      const active = expectedForm(lab.server.config);
      const fail = names.length === 0 && random() < 0.2;
      lab.refuse = () => (fail ? "ConfigInvalid" : null);
      document.querySelector<HTMLButtonElement>(`${BAR} button:last-of-type`)?.click();
      await settle();
      if (names.length > 0) {
        blocks += 1;
        expect(puts(false), why()).toHaveLength(before);
        expect(text(BAR), why()).toMatch(/Correct “.+” first/);
      } else {
        sends += 1;
        expect(puts(false), why()).toHaveLength(before + 1);
        expect(expectedForm(applied()), why()).toEqual(form);
        expect(form, why()).not.toEqual(active);
        const range = document.querySelector<HTMLInputElement>(SLIDER);
        const touchedLevel = [LEVEL, "Source", "Channel A range", "Channel A probe"].some(
          (name) => form[name] !== active[name],
        );
        if (range !== null && form["Source"] === "A" && touchedLevel) {
          expect(Math.abs(Number(form[LEVEL])), why()).toBeLessThanOrEqual(Number(range.max));
        }
        // A refusal keeps everything.
        if (fail) expect(shownForm(), why()).toEqual(form);
        else expect(barShown(), why()).toBe(false);
      }
    }
    lab.refuse = () => null;
    if (barShown()) await press("Discard", BAR);
    dismiss();
    await tick();
    expect(shownForm(), why()).toEqual(expectedForm(lab.server.config));
  }
  await wait(400);
  // The sequences reach every outcome.
  expect(Math.min(sends, drops, blocks)).toBeGreaterThan(5);
});
