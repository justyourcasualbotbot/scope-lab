// @vitest-environment happy-dom

import { describe, expect, it, vi } from "vitest";
import { apiError, deferred, type Route } from "../contract/fakes";
import { button, press, settle, text, wait } from "./app_page";
import {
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
  open,
  puts,
  refused,
  type,
  useLab,
} from "./config_page";

vi.mock("../../src/ui-kit/plot/index", () => import("./plot_stub"));
useLab();

const LIST = "GET /api/v1/settings-profiles";
const USE = "POST /api/v1/settings-profiles/use";
const SAVE = "POST /api/v1/settings-profiles/save";
const DELETE = "POST /api/v1/settings-profiles/delete";

interface Profile {
  name: string;
  built_in: boolean;
  config: Config;
}
const store = { active: "Default", profiles: [] as Profile[] };

const list = () => structuredClone(store);
const changed = () => {
  lab.server = { ...lab.server, config_revision: lab.server.config_revision + 1 };
  return { body: { ...list(), ...structuredClone(lab.server) } };
};
const load = (name: string): void => {
  const found = store.profiles.find((profile) => profile.name === name) as Profile;
  store.active = name;
  lab.server = { ...lab.server, config: structuredClone(found.config) };
};

/** Default and "Bench", which differs in the range of channel A; Default is active. */
async function openProfiles(manual = true): Promise<void> {
  const bench = structuredClone(lab.server.config);
  (bench.channels[0] as { range_mv: number }).range_mv = 5000;
  store.active = "Default";
  store.profiles = [
    { name: "Default", built_in: true, config: structuredClone(lab.server.config) },
    { name: "Bench", built_in: false, config: bench },
  ];
  await open(
    {
      prepare({ daemon }) {
        daemon.routes[LIST] = () => ({ body: list() });
        daemon.routes[USE] = (call) => {
          load(call.body?.["name"] as string);
          return changed();
        };
        daemon.routes[SAVE] = (call) => {
          const { name, config, create } = call.body as {
            name: string;
            config: Config;
            create: boolean;
          };
          const refusal = lab.refuse(config);
          if (refusal !== null) return refused(refusal);
          if (create) store.profiles.push({ name, built_in: false, config });
          else (store.profiles.find((p) => p.name === name) as Profile).config = config;
          store.active = name;
          lab.server = { ...lab.server, config };
          return changed();
        };
        daemon.routes[DELETE] = (call) => {
          const name = call.body?.["name"];
          store.profiles = store.profiles.filter((profile) => profile.name !== name);
          if (store.active === name) load("Default");
          return changed();
        };
      },
    },
    manual,
  );
}

const sent = (route: string) =>
  lab.page.daemon.calls.filter((call) => `${call.method} ${call.path}` === route);
const toast = (): string => document.querySelector(".scope-toast")?.textContent ?? "";
const banners = (): string => text(".scope-banners");
const dialog = (): string => (document.querySelector("dialog[open]") ? text("dialog") : "");
const picked = (): string => control<HTMLSelectElement>("Profile").value;
const group = (): HTMLFieldSetElement =>
  control("Profile").closest("fieldset") as HTMLFieldSetElement;
const note = (): string => group().querySelector('[role="status"]')?.textContent ?? "";
const off = (name: string): boolean => button(name).getAttribute("aria-disabled") === "true";

async function saveAs(name: string): Promise<void> {
  await press("Save as new");
  await type("Name", name);
  await press("Save");
}

describe("choosing a profile", () => {
  it("applies it at once", async () => {
    await openProfiles();
    await choose("Profile", "Bench");
    expect(sent(USE)[0]?.body).toMatchObject({
      name: "Bench",
      holder_id: lab.page.app.control.holderId,
    });
    expect(picked()).toBe("Bench");
    expect(control<HTMLSelectElement>("Channel A range").value).toBe("5000");
    expect(toast()).toBe("“Bench” loaded");
    expect(barShown()).toBe(false);
  });

  it("asks before it drops changes; Cancel leaves everything", async () => {
    await openProfiles();
    await choose("Channel A coupling", "AC");
    await choose("Profile", "Bench");
    expect(dialog()).toContain("Discard your changes and load “Bench”?");
    expect(picked()).toBe("Default");
    await press("Cancel", "dialog");
    expect(sent(USE)).toHaveLength(0);
    expect(control<HTMLSelectElement>("Channel A coupling").value).toBe("AC");
    await choose("Profile", "Bench");
    await press("Discard and load", "dialog");
    expect(picked()).toBe("Bench");
    expect(control<HTMLSelectElement>("Channel A coupling").value).toBe("DC");
    expect(barShown()).toBe(false);
  });

  it("keeps the changes when it is refused, and says why", async () => {
    await openProfiles();
    await choose("Channel A coupling", "AC");
    lab.page.daemon.routes[USE] = () => apiError("HardwareReleased", 409);
    await choose("Profile", "Bench");
    await press("Discard and load", "dialog");
    expect(banners()).toContain("USB released.");
    expect(picked()).toBe("Default");
    expect(control<HTMLSelectElement>("Channel A coupling").value).toBe("AC");
  });

  it("is in the command palette, with the same question", async () => {
    await openProfiles();
    await choose("Channel A coupling", "AC");
    window.dispatchEvent(new KeyboardEvent("keydown", { key: "k", ctrlKey: true }));
    await settle();
    await type("Search commands", "load profile");
    expect(document.querySelectorAll('[role="option"]')).toHaveLength(1);
    await key(control("Search commands"), "Enter");
    expect(dialog()).toContain("load “Bench”?");
  });

  it("is off in Observe and with someone else in control, and still shows the active one", async () => {
    await openProfiles(false);
    store.active = "Bench";
    lab.page.sockets.current.event("settings_profiles.changed", { active: "Bench" });
    await settle();
    expect(picked()).toBe("Bench");
    expect(group().disabled).toBe(true);
    window.dispatchEvent(new KeyboardEvent("keydown", { key: "k", ctrlKey: true }));
    await settle();
    await type("Search commands", "load profile");
    expect(text('[role="option"]')).toContain("Switch to Manual first");
    await press("Close", "dialog");
    await lease("claude");
    expect(group().disabled).toBe(true);
    expect(picked()).toBe("Bench");
  });
});

describe("saving", () => {
  it("stores what the form shows, and then there are no changes", async () => {
    await openProfiles();
    await choose("Channel A coupling", "AC");
    await saveAs("  Mine ");
    expect(sent(SAVE)[0]?.body).toMatchObject({
      name: "Mine",
      create: true,
      expected_config_revision: 3,
      config: { channels: [{ coupling: "AC" }, {}] },
    });
    // One request that applies and saves.
    expect(puts(false)).toHaveLength(0);
    expect(barShown()).toBe(false);
    expect(picked()).toBe("Mine");
    expect(toast()).toBe("Saved as “Mine”");
    expect(document.activeElement).toBe(button("Save as new"));
  });

  it("changes the active profile only when something differs, and never Default", async () => {
    await openProfiles();
    expect(note()).toBe("The default profile cannot be changed. Use “Save as new”.");
    expect([off("Save changes"), off("Delete")]).toEqual([true, true]);
    await choose("Channel A coupling", "AC");
    expect(note()).toBe("Differs from Default, which cannot be changed. Use “Save as new”.");
    await press("Save changes");
    await press("Delete");
    expect(sent(SAVE)).toHaveLength(0);
    expect(dialog()).toBe("");
    await press("Discard", ".scope-unsaved");
    await choose("Profile", "Bench");
    expect(off("Save changes")).toBe(true);
    await press("Save changes");
    expect(note()).toBe("There is nothing to save.");
    await choose("Channel A coupling", "AC");
    expect(note()).toBe("Differs from the saved profile.");
    await press("Save changes");
    expect(sent(SAVE)[0]?.body).toMatchObject({ name: "Bench", create: false });
    expect(note()).toBe("");
    expect(barShown()).toBe(false);
  });

  it("is off with a wrong entry, and says why", async () => {
    await openProfiles();
    await type("Samples", "x");
    expect([off("Save as new"), off("Save changes")]).toEqual([true, true]);
    expect(note()).toContain("Correct “Samples” first.");
    await press("Save as new");
    expect(document.querySelector("form")).toBeNull();
  });

  it("says what is wrong with a name below the field", async () => {
    await openProfiles();
    await saveAs("bench");
    expect(errorOf("Name")).toBe("There is already a profile with this name.");
    await type("Name", "  ");
    await press("Save");
    expect(errorOf("Name")).toBe("Enter a name.");
    expect(sent(SAVE)).toHaveLength(0);
    // What only the daemon can know.
    lab.page.daemon.routes[SAVE] = () => apiError("SettingsProfileLimitReached", 409);
    await type("Name", "More");
    await press("Save");
    expect(errorOf("Name")).toContain("There are already 100 profiles.");
    expect(banners()).toBe("");
    await key(control("Name"), "Escape");
    expect(document.querySelector("form")).toBeNull();
    expect(document.activeElement).toBe(button("Save as new"));
  });

  it("marks the refused field and keeps the draft", async () => {
    await openProfiles();
    await choose("Channel A range", 20000);
    lab.refuse = () => ["ConfigInvalid", "channels[0].range_mv"];
    await saveAs("Mine");
    expect(errorOf("Channel A range")).toContain("does not take this value");
    expect(barText()).toContain("Not saved. Correct “Channel A range”.");
    expect(control<HTMLSelectElement>("Channel A range").value).toBe("20000");
    expect(control("Name").value).toBe("Mine");
    expect(banners()).toBe("");
  });

  it("says that the settings are applied but not saved when the disk fails", async () => {
    await openProfiles();
    await choose("Channel A coupling", "AC");
    lab.page.daemon.routes[SAVE] = (call) => {
      lab.server = { config_revision: 4, config: call.body?.["config"] as Config };
      return apiError("SettingsProfileNotSaved", 500);
    };
    await saveAs("Mine");
    await wait(100);
    expect(banners()).toContain("Applied, but not saved.");
    expect(barShown()).toBe(false);
    expect(picked()).toBe("Default");
  });

  it("sends once, however often it is pressed, and reads again after a lost answer", async () => {
    await openProfiles();
    await choose("Channel A coupling", "AC");
    const held = deferred();
    lab.page.daemon.routes[SAVE] = () => held.promise;
    await press("Save as new");
    await type("Name", "Mine");
    await press("Save");
    await press("Save");
    await press("Apply", ".scope-unsaved");
    await choose("Profile", "Bench");
    expect(sent(SAVE)).toHaveLength(1);
    expect(puts(false)).toHaveLength(0);
    expect(sent(USE)).toHaveLength(0);
    const read = sent(LIST).length;
    await wait(20_000);
    expect(barText()).toContain("It is not clear whether the settings arrived.");
    expect(sent(LIST).length).toBeGreaterThan(read);
    expect(control<HTMLSelectElement>("Channel A coupling").value).toBe("AC");
  });
});

describe("deleting", () => {
  it("asks first and then loads Default", async () => {
    await openProfiles();
    await choose("Profile", "Bench");
    await press("Delete");
    expect(dialog()).toContain(
      "Delete “Bench”? This cannot be undone. The default profile will be loaded.",
    );
    await press("Delete", "dialog");
    expect(sent(DELETE)[0]?.body).toMatchObject({ name: "Bench" });
    expect(picked()).toBe("Default");
    expect(control<HTMLSelectElement>("Channel A range").value).toBe("2000");
    expect(toast()).toBe("“Bench” deleted");
  });
});

describe("deleting with changes", () => {
  it("keeps them on top of Default", async () => {
    await openProfiles();
    await choose("Profile", "Bench");
    await choose("Channel A coupling", "AC");
    await press("Delete");
    await press("Delete", "dialog");
    expect(control<HTMLSelectElement>("Channel A coupling").value).toBe("AC");
    expect(control<HTMLSelectElement>("Channel A range").value).toBe("2000");
    expect(barText()).toContain("1 change");
  });
});

describe("what others do", () => {
  it("is read again, and a draft survives it", async () => {
    await openProfiles();
    await choose("Channel A coupling", "AC");
    store.profiles.push({ name: "Theirs", built_in: false, config: lab.server.config });
    lab.page.sockets.current.event("settings_profiles.changed", { active: "Default" });
    await foreign((config) => {
      config.num_samples = 500;
    });
    expect([...control<HTMLSelectElement>("Profile").options].map((o) => o.value)).toContain(
      "Theirs",
    );
    expect(control<HTMLSelectElement>("Channel A coupling").value).toBe("AC");
    expect(barText()).toContain("The settings changed meanwhile. Your changes are kept.");
  });

  it("does not let an older list win over a newer one", async () => {
    await openProfiles();
    const slow = deferred();
    const route = lab.page.daemon.routes[LIST] as Route;
    const old = { body: list() };
    lab.page.daemon.routes[LIST] = () => slow.promise;
    lab.page.sockets.current.event("settings_profiles.changed", { active: "Default" });
    await settle();
    lab.page.daemon.routes[LIST] = route;
    store.active = "Bench";
    lab.page.sockets.current.event("settings_profiles.changed", { active: "Bench" });
    await settle();
    slow.resolve(old);
    await settle();
    expect(picked()).toBe("Bench");
  });
});

describe("names", () => {
  it("are compared as the daemon does it", async () => {
    // Loaded here: at the top it would pull in the plot before its stand-in is ready.
    const { nameProblem } = await import("../../src/views/profiles");
    expect(nameProblem("DEFAULT", ["Default"])).toContain("already");
    // Only ASCII letters are the same in both cases.
    expect(nameProblem("Ä", ["ä"])).toBeNull();
    expect(nameProblem("a\tb", [])).toContain("cannot be used");
    expect(nameProblem("😀".repeat(64), [])).toBeNull();
    expect(nameProblem("x".repeat(65), [])).toContain("at most 64");
  });
});
