import {
  type Accessor,
  batch,
  createEffect,
  createMemo,
  createSignal,
  on,
  onCleanup,
} from "solid-js";
import type { AppState, CommandResult } from "../state/index";
import type { ClientError } from "../types/index";
import { createConfigCheck, isRefusal, refusal } from "./config_check";
import {
  type DraftState,
  effectiveConfig,
  isEmpty,
  LEVEL,
  NO_CHANGES,
  PIN,
  reconcile,
  SOURCE,
} from "./config_effective";
import {
  type AcquisitionConfig,
  differences,
  type Edits,
  type FieldPath,
  type FieldProblems,
  type FieldValue,
  fieldName,
  levelLimits,
  localProblems,
  readField,
  settingRule,
} from "./config_fields";
import { formatVoltSetting } from "./format";
import {
  limitProblem,
  type NumberBinding,
  type NumberRule,
  parseNumber,
  roundTo,
} from "./number_text";

export interface DraftOptions {
  readonly app: AppState;
  readonly owner: Accessor<"none" | "mine" | "other">;
  /** What was said about an earlier Apply is out of date: a new change, Apply, or failure. */
  readonly onStale: () => void;
  readonly onApplied: (warnings: readonly string[]) => void;
  /** An Apply that got no answer took effect after all. */
  readonly onArrived: () => void;
  /** Changes that lost their meaning because someone else changed the settings. */
  readonly onDropped: (names: readonly string[]) => void;
}

export interface ApplyFailure {
  readonly error: ClientError;
  /** `unknown`: no answer, so the settings may have arrived. */
  readonly kind: "refused" | "unknown" | "failed";
  /** What was asked for: Apply, or saving the settings as a profile. */
  readonly action: "apply" | "save";
  /** The field that the daemon refused, if it named one. */
  readonly problems: FieldProblems;
}

/** What was sent to the oscilloscope, and the edits that it came from. */
interface Sent {
  readonly config: AcquisitionConfig;
  readonly edits: Edits;
}

/**
 * The settings form's unsaved state: what the user chose or typed, on top of the active
 * configuration. `config_effective.ts` says what follows from it.
 */
export function createConfigDraft(options: DraftOptions) {
  const { app, owner } = options;
  const caps = app.device.capabilities;
  const [state, setState] = createSignal<DraftState>(NO_CHANGES);
  const [applying, setApplying] = createSignal(false);
  const [changedMeanwhile, setChangedMeanwhile] = createSignal(false);
  const [leaveRefused, setLeaveRefused] = createSignal(false);
  const [failure, setFailure] = createSignal<ApplyFailure | null>(null);
  /** The edit of the field that is being typed in, from before that. */
  let typing: { readonly path: FieldPath; readonly before: FieldValue } | null = null;
  /** What a request without an answer sent. */
  let unanswered: Sent | null = null;

  const active = (): AcquisitionConfig | null => app.device.config()?.config ?? null;
  const effective = createMemo(() => {
    const base = active();
    return base === null ? null : effectiveConfig(base, state().edits);
  });
  const config = (): AcquisitionConfig | null => effective()?.config ?? null;
  /** What Apply would really change. */
  const changes = createMemo((): ReadonlySet<FieldPath> => {
    const [base, next] = [active(), config()];
    return new Set(base === null || next === null ? [] : differences(base, next));
  });
  /** Why a number cannot be applied: text that is none, or a limit that has changed since. */
  const numberProblems = createMemo((): ReadonlyMap<FieldPath, string> => {
    const found = new Map<FieldPath, string>();
    const current = config();
    if (current === null) return found;
    const { edits, refused } = state();
    for (const path of new Set([...refused.keys(), ...edits.keys()])) {
      const rule = settingRule(path, current, caps());
      if (rule === null) continue;
      const text = refused.get(path)?.text;
      const parsed = text === undefined ? null : parseNumber(text, rule);
      const problem =
        parsed === null
          ? limitProblem(Number(readField(current, path)) * (rule.factor ?? 1), rule)
          : "error" in parsed && parsed.error;
      if (problem) found.set(path, problem);
    }
    return found;
  });
  const dirty = createMemo(() => changes().size + state().refused.size > 0);
  const online = (): boolean => app.connection.state().phase === "live";
  const editable = createMemo(() => online() && owner() === "mine" && !applying());

  const check = createConfigCheck(
    app,
    createMemo(
      () => {
        const current = config();
        const asks = changes().size > 0 && online() && owner() === "mine";
        if (current === null || !asks) return null;
        // The reason is known already, and asking would only find it a second time.
        return Object.keys(localProblems(current)).length > 0 ? null : current;
      },
      null,
      {
        // The same settings are not asked about again, for example after another refused text.
        equals: (a, b) => a === b || (!!a && !!b && differences(a, b).length === 0),
      },
    ),
  );
  const problems = createMemo((): FieldProblems => {
    const current = config();
    if (current === null || !dirty()) return {};
    // What Apply itself was told counts before an older check.
    const refusal = failure()?.kind === "refused" ? failure()?.problems : undefined;
    return {
      ...(refusal ?? check.problems()),
      ...localProblems(current),
      ...Object.fromEntries(numberProblems()),
    };
  });

  /** Why Apply is not possible at all now, whatever the form says. */
  function locked(): string | null {
    if (!online()) return "Not connected. Your changes are kept.";
    if (owner() === "other") return "Someone else is in control. Apply after it is released.";
    if (owner() === "none") return "You no longer have Manual control. Switch to Manual to apply.";
    return null;
  }

  /** The first field that has to be corrected before Apply. */
  function incorrect(): string | null {
    const [first] = numberProblems();
    return first === undefined ? null : `Correct “${fieldName(first[0])}” first. ${first[1]}`;
  }

  function forgetMessages(): void {
    setFailure(null);
    setLeaveRefused(false);
    options.onStale();
  }

  function clear(): void {
    typing = null;
    batch(() => {
      setState(NO_CHANGES);
      setChangedMeanwhile(false);
      forgetMessages();
    });
  }

  /** The user's own change. What it makes meaningless goes without a word. */
  function change(next: DraftState): void {
    const base = active();
    if (base === null) return;
    batch(() => {
      setState(reconcile(base, caps(), next));
      forgetMessages();
      if (!dirty()) setChangedMeanwhile(false);
    });
  }

  function set(values: Partial<Record<FieldPath, FieldValue>>): void {
    if (!editable()) return;
    const edits = new Map(state().edits);
    const refused = new Map(state().refused);
    // A pin belongs to the source it was chosen for.
    if (SOURCE in values) edits.delete(PIN);
    for (const [key, value] of Object.entries(values)) {
      const path = key as FieldPath;
      edits.set(path, value);
      refused.delete(path);
      if (typing?.path === path) typing = null;
    }
    change({ edits, refused });
  }

  /** From the slider and from the marker in the plot. */
  function setLevel(volts: number, step: number): void {
    const current = config();
    if (current === null) return;
    const { min, max } = levelLimits(current) ?? { min: volts, max: volts };
    set({ [LEVEL]: Math.min(max, Math.max(min, roundTo(volts, step))) });
  }

  function type(path: FieldPath, text: string): void {
    const current = config();
    const rule = current === null ? null : settingRule(path, current, caps());
    if (rule === null || !editable()) return;
    const edits = new Map(state().edits);
    const refused = new Map(state().refused);
    const old = refused.get(path);
    if (typing?.path !== path) typing = { path, before: old ? old.before : edits.get(path) };
    const { before } = typing;
    const parsed = parseNumber(text, rule);
    const value = "error" in parsed ? before : (parsed.value ?? undefined);
    if (value === undefined) edits.delete(path);
    else edits.set(path, value);
    if ("error" in parsed) refused.set(path, { text, before });
    else refused.delete(path);
    change({ edits, refused });
  }

  /** A number field of the form. */
  function number(path: FieldPath): NumberBinding {
    const rule = (): NumberRule => {
      const current = config();
      return (current && settingRule(path, current, caps())) ?? {};
    };
    return {
      rule,
      value: () => {
        const current = config();
        if (current === null) return null;
        return roundTo(Number(readField(current, path)) * (rule().factor ?? 1), 1e-6);
      },
      refused: () => state().refused.get(path)?.text ?? null,
      begin: () => {
        typing = null;
      },
      type: (text) => type(path, text),
      set: (value) => set({ [path]: roundTo(value / (rule().factor ?? 1), 1e-8) }),
    };
  }

  // What someone else changed: the user's choices stay, as far as they still mean something.
  let seen: AcquisitionConfig | null = null;
  createEffect(
    on([active, caps, applying], ([base, limits, busy]) => {
      if (base === null || busy) return;
      const foreign = seen !== null && differences(seen, base).length > 0;
      seen = base;
      const sent = unanswered;
      if (foreign) unanswered = null;
      const old = state();
      const arrived = foreign && sent !== null && differences(sent.config, base).length === 0;
      // Also those that went out as another value, such as a level that was moved into its range.
      const edits = arrived
        ? new Map([...old.edits].filter(([path, value]) => sent.edits.get(path) !== value))
        : old.edits;
      const { dropped, ...next } = reconcile(base, limits, { ...old, edits });
      // The edit from before typing may be active by now, and so is none to go back to.
      if (typing !== null && typing.before === readField(base, typing.path)) {
        typing = { path: typing.path, before: undefined };
      }
      batch(() => {
        if (!isEmpty(old)) setState(next);
        if (!foreign) return;
        // Both were about the settings from before.
        if (arrived || failure()?.kind === "refused") setFailure(null);
        setLeaveRefused(false);
        setChangedMeanwhile(!arrived && dirty());
      });
      if (dropped.length > 0) options.onDropped(dropped.map(fieldName));
      if (arrived) options.onArrived();
    }),
  );

  // A level that the range moved to the active one is no change, so no bar shows it. It waits for
  // the range to come back, but not longer than Manual lasts.
  createEffect(() => {
    if (owner() === "mine" || active() === null || dirty() || isEmpty(state())) return;
    options.onDropped([...state().edits.keys()].map(fieldName));
    clear();
  });

  /**
   * One change of the oscilloscope at a time, and the form is off while it runs. The changes are
   * gone after it worked, unless it did not send them and says to keep them. With `sent` and an
   * `action` a failure is shown in the bar of the unsaved changes. Null: nothing was asked.
   */
  async function write<T extends { readonly config: AcquisitionConfig }>(
    request: (revision: number) => CommandResult<T>,
    options_: {
      readonly sent?: Sent;
      readonly action?: ApplyFailure["action"];
      readonly keepsChanges?: boolean;
    } = {},
  ) {
    const response = app.device.config();
    if (response === null || applying() || locked() !== null) return null;
    const { sent, action, keepsChanges } = options_;
    forgetMessages();
    setApplying(true);
    unanswered = null;
    const result = await request(response.config_revision);
    if (result.ok) {
      // Our own change is no foreign one.
      seen = result.value.config;
      batch(() => {
        if (!keepsChanges) clear();
        setApplying(false);
      });
      return result;
    }
    const { error } = result;
    const unknown = error.kind !== "api" || error.code === "RequestTimeout";
    if (unknown) unanswered = sent ?? null;
    // Errors of the profiles themselves are said by whoever asked.
    const shown = sent && action && !error.code.startsWith("SettingsProfile");
    const refused = isRefusal(error);
    // The form is free again at once.
    batch(() => {
      options.onStale();
      if (shown) {
        setFailure({
          error,
          kind: refused ? "refused" : unknown ? "unknown" : "failed",
          action,
          problems: refused ? refusal(sent.config, error).problems : {},
        });
      }
      setApplying(false);
    });
    return result;
  }

  /** The settings as they stand in the form; null while an entry is wrong. */
  function sending(): Sent | null {
    const next = config();
    return next === null || incorrect() !== null ? null : { config: next, edits: state().edits };
  }

  async function apply(): Promise<void> {
    const sent = sending();
    if (sent === null || !dirty()) return;
    const result = await write((revision) => app.device.applyConfig(sent.config, revision), {
      sent,
      action: "apply",
    });
    if (result?.ok) options.onApplied(result.value.warnings);
  }

  /** Applies the form and stores it under `name`; `create` refuses a name that is taken. */
  async function save(name: string, create: boolean) {
    const sent = sending();
    if (sent === null) return null;
    return write((revision) => app.device.saveProfile(name, sent.config, create, revision), {
      sent,
      action: "save",
    });
  }

  // Closing or reloading the tab would lose the changes: the browser asks first.
  createEffect(() => {
    if (!dirty()) return;
    const warn = (event: BeforeUnloadEvent): void => {
      event.preventDefault();
      // Older browsers ask only for this.
      event.returnValue = "";
    };
    window.addEventListener("beforeunload", warn);
    app.control.setAsksBeforeLeaving(true);
    onCleanup(() => {
      window.removeEventListener("beforeunload", warn);
      app.control.setAsksBeforeLeaving(false);
    });
  });

  return {
    /** The active configuration with the changes; null before the daemon sent one. */
    config,
    dirty,
    /** How many settings Apply changes. Source and pin of the trigger are one. */
    count: (): number => changes().size - (changes().has(SOURCE) && changes().has(PIN) ? 1 : 0),
    edited: (path: FieldPath): boolean => changes().has(path),
    editable,
    applying,
    locked,
    incorrect,
    problems,
    /** The daemon refuses the settings together, and no single field explains it. */
    badCombination: check.unexplained,
    failure,
    changedMeanwhile,
    leaveRefused,
    levelNote: (): string | null => {
      const current = effective();
      return current?.levelMoved
        ? `Moved to ${formatVoltSetting(current.config.trigger.threshold_v)}, the nearest level that this range allows.`
        : null;
    },
    set,
    setLevel,
    number,
    apply,
    save,
    /** Loads a profile, which replaces the changes. */
    load: (name: string) => write(() => app.device.useProfile(name)),
    /** The changes stay on top of what is active then. */
    remove: (name: string) => write(() => app.device.deleteProfile(name), { keepsChanges: true }),
    discard: clear,
    /** Says why, instead of leaving Manual with changes. */
    refuseLeave(): boolean {
      if (!dirty()) return false;
      setLeaveRefused(true);
      return true;
    },
  };
}

export type ConfigDraft = ReturnType<typeof createConfigDraft>;
