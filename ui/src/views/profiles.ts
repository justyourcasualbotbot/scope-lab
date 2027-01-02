import { createSignal } from "solid-js";
import { type AppState, describeError } from "../state/index";
import type { ApiWire, ClientError } from "../types/index";
import type { ConfigDraft } from "./config_draft";
import { differences } from "./config_fields";
import { type Problem, problemFromError } from "./problems";

/** What a dialog asks before it happens. */
export interface ProfileQuestion {
  /** `discard` loads and drops changes of the form; `leave` drops applied ones of no profile. */
  readonly kind: "discard" | "leave" | "delete";
  readonly name: string;
}

export const NOT_LOADED = "The profiles are not loaded yet.";
/** Without advice, for when “Save as new” is off. */
export const DEFAULT_KEPT = "Default cannot be changed.";
export const DEFAULT_FIXED = `${DEFAULT_KEPT} Use “Save as new”.`;
const NAME_MAX = 64;
const TAKEN = "There is already a profile with this name.";

/** Codes that say something about the name that was typed. */
const ABOUT_NAME: ReadonlySet<string> = new Set([
  "SettingsProfileExists",
  "SettingsProfileNameInvalid",
  "SettingsProfileLimitReached",
]);

/** Names differ only in more than the case of ASCII letters, as for the daemon. */
const fold = (name: string): string => name.replace(/[A-Z]+/g, (upper) => upper.toLowerCase());

/** What is wrong with a new name, as far as the page can tell. */
export function nameProblem(name: string, taken: readonly string[]): string | null {
  if (name === "") return "Enter a name.";
  if ([...name].length > NAME_MAX) return `Use at most ${NAME_MAX} characters.`;
  // The same characters as is_control_character() in scoped.
  if (/[\p{Cc}\u2028-\u202e\u2066-\u2069]/u.test(name))
    return "This name has characters that cannot be used.";
  return taken.some((other) => fold(other) === fold(name)) ? TAKEN : null;
}

/** The settings profiles, as the HW Config tab and the command palette use them. */
export function createProfiles(options: {
  readonly app: AppState;
  readonly draft: ConfigDraft;
  readonly owner: () => "none" | "mine" | "other";
  readonly notify: (message: string) => void;
  readonly setFailure: (problem: Problem | null) => void;
}) {
  const { app, draft, owner, notify, setFailure } = options;
  const [asked, setAsked] = createSignal<ProfileQuestion | null>(null);

  const list = (): readonly ApiWire.SettingsProfile[] =>
    app.device.profiles().value?.profiles ?? [];
  const active = (): ApiWire.SettingsProfile | null => {
    const name = app.device.profiles().value?.active;
    return list().find((profile) => profile.name === name) ?? null;
  };
  /** What the form shows is not what is stored. */
  const differs = (): boolean => {
    const [shown, stored] = [draft.config(), active()];
    return shown !== null && stored !== null && differences(shown, stored.config).length > 0;
  };

  /** Why no profile can be loaded, saved, or deleted now. */
  function blocked(): string | null {
    if (app.connection.state().phase !== "live") return "Not connected";
    if (owner() === "other") return "Someone else is in control";
    if (owner() === "none") return "Switch to Manual first";
    if (active() === null) return NOT_LOADED.slice(0, -1);
    return draft.applying() ? "Still working" : null;
  }

  function fail(error: ClientError, did: "load" | "save" | "delete", name: string): void {
    // The bar of the unsaved changes says it already.
    if (error.kind === "aborted" || (draft.failure() !== null && draft.dirty())) return;
    const dismiss = (): void => setFailure(null);
    const problem = { ...problemFromError(`profile-${error.code}`, error), dismiss };
    if (error.code === "SettingsProfileNotSaved") {
      const check = "Check the disk space and the folder permissions.";
      const title = {
        load: "Loaded, but not remembered.",
        save: "Applied, but not saved.",
        delete: "Not deleted.",
      }[did];
      const text =
        did === "load"
          ? `“${name}” is loaded, but scoped will not remember it after a restart, because it could not write to disk. ${check}`
          : `scoped could not write the profiles to disk. ${check}`;
      setFailure({ ...problem, title, text });
    } else if (error.kind !== "api" || error.code === "RequestTimeout") {
      const { action } = describeError(error);
      setFailure({ ...problem, text: `It is not clear whether it was done. ${action}` });
    } else {
      setFailure(problem);
    }
  }

  async function load(name: string): Promise<void> {
    setFailure(null);
    const result = await draft.load(name);
    if (result?.ok) notify(`“${name}” loaded`);
    else if (result) fail(result.error, "load", name);
  }

  async function remove(name: string): Promise<void> {
    setFailure(null);
    const result = await draft.remove(name);
    if (result?.ok) notify(`“${name}” deleted`);
    else if (result) fail(result.error, "delete", name);
  }

  /**
   * Stores the form under `name`. `done` false: it did not work, and `problem` says what is wrong
   * with the name, if that is why and `nameShown` can still show it there.
   */
  async function save(
    name: string,
    create: boolean,
    nameShown: () => boolean = () => false,
  ): Promise<{ done: boolean; problem: string | null }> {
    setFailure(null);
    const result = await draft.save(name, create);
    if (result?.ok) {
      notify(`Saved as “${name}”`);
      return { done: true, problem: null };
    }
    if (result && create && nameShown() && ABOUT_NAME.has(result.error.code)) {
      const { explanation, action } = describeError(result.error);
      return { done: false, problem: `${explanation} ${action}` };
    }
    if (result) fail(result.error, "save", name);
    return { done: false, problem: null };
  }

  return {
    list,
    active,
    differs,
    blocked,
    loadError: (): ClientError | null => app.device.profiles().error,
    asked,
    /** Loads at once, unless that would drop settings that are not saved. */
    choose(name: string): void {
      if (name === active()?.name || blocked() !== null) return;
      if (draft.dirty()) setAsked({ kind: "discard", name });
      else if (differs()) setAsked({ kind: "leave", name });
      else void load(name);
    },
    askDelete(): void {
      const profile = active();
      if (profile !== null && blocked() === null) {
        setAsked({ kind: "delete", name: profile.name });
      }
    },
    cancel: (): void => {
      setAsked(null);
    },
    confirm(): void {
      const question = asked();
      setAsked(null);
      if (question === null) return;
      void (question.kind === "delete" ? remove(question.name) : load(question.name));
    },
    saveAs(
      typed: string,
      nameShown: () => boolean,
    ): Promise<{ done: boolean; problem: string | null }> {
      const name = typed.trim();
      const taken = list().map((profile) => profile.name);
      const problem = nameProblem(name, taken);
      return problem === null
        ? save(name, true, nameShown)
        : Promise.resolve({ done: false, problem });
    },
    async saveChanges(): Promise<void> {
      const profile = active();
      if (profile !== null) await save(profile.name, false);
    },
  };
}

export type ProfilesModel = ReturnType<typeof createProfiles>;
