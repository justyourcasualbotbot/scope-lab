import {
  createEffect,
  createSignal,
  createUniqueId,
  type JSX,
  on,
  onCleanup,
  Show,
} from "solid-js";
import { describeError } from "../../../state/index";
import { Button } from "../../../ui-kit/index";
import { DEFAULT_FIXED, DEFAULT_KEPT, NOT_LOADED } from "../../profiles";
import { useWorkspace } from "../../workspace_model";
import { CONTROL, Group, Problem, Select } from "./fields";

const NOTHING_TO_SAVE = "There is nothing to save.";

/**
 * In a closed list some browsers choose with every key, and choosing loads a profile into the
 * oscilloscope. So the keys open the list, and Enter chooses. Others open it themselves. Where
 * the browser can, the list is part of the page (`workspace.css`), because its own open list
 * also chooses with Escape and Tab.
 */
function openOnKey(event: KeyboardEvent & { readonly currentTarget: HTMLSelectElement }): void {
  const list = event.currentTarget;
  const opens = CSS.supports("selector(:open)");
  // Where the open list is part of the page, Escape closes it and not also the drawer around it.
  if (opens && event.key === "Escape" && list.matches(":open")) event.stopPropagation();
  const chooses = /^(Arrow.*|Page.*|Home|End|[^ ])$/u.test(event.key);
  const shortcut = event.ctrlKey || event.metaKey || event.altKey;
  if (!chooses || shortcut || typeof list.showPicker !== "function") return;
  // Firefox sends the keys of an open list here as well; those must keep working.
  if (!opens || list.matches(":open")) return;
  try {
    list.showPicker();
    event.preventDefault();
  } catch {
    // It keeps the browser's own behaviour.
  }
}

/**
 * These buttons take each other's place. The second click of a double click was meant for the one
 * that was there before, and does nothing.
 */
const firstClick =
  (act: () => void) =>
  (event: MouseEvent): void => {
    if (event.detail < 2) act();
    else event.preventDefault();
  };

/** The settings that `scoped` keeps under a name. Loading and saving act at once. */
export function ProfileGroup(): JSX.Element {
  const ws = useWorkspace();
  const { profiles, config: draft } = ws;
  const noteId = createUniqueId();
  const [naming, setNaming] = createSignal(false);
  /** The button that was pressed while it was off, and why it is. */
  const [pressed, setPressed] = createSignal<{ by: string; why: string } | null>(null);
  let list: HTMLSelectElement | undefined;
  let saveAsNew: HTMLButtonElement | undefined;

  const off = (): boolean => !ws.online() || ws.controlOwner() !== "mine";
  const name = (): string => profiles.active()?.name ?? "";
  const builtIn = (): boolean => profiles.active()?.built_in === true;
  const busy = draft.applying;

  /** What the profile and the form have to do with each other. */
  const state = (): string | null => {
    if (profiles.active() === null) return null;
    if (!builtIn()) return profiles.differs() ? "Differs from the saved profile." : null;
    if (profiles.differs()) {
      return off() ? "Differs from Default." : "Differs from Default. Use “Save as new”.";
    }
    return off() ? DEFAULT_KEPT : DEFAULT_FIXED;
  };
  const readError = (): string | null => {
    const error = profiles.loadError();
    if (error === null) return null;
    return `The profiles could not be read. ${describeError(error).action}`;
  };
  /** What failed last, while its banner is there: an open drawer can cover that. */
  const failed = (): string | null => {
    const failure = ws.failure();
    return failure?.id.startsWith("profile-") ? failure.title : null;
  };
  const note = (): string | null =>
    pressed()?.why ?? failed() ?? readError() ?? draft.incorrect() ?? (naming() ? null : state());
  // A press on a button that is off said why; that is over once something changes.
  createEffect(
    on([state, off, profiles.loadError, ws.failure], () => setPressed(null), { defer: true }),
  );
  // A form that is off cannot be closed by hand.
  createEffect(() => {
    if (off() && !busy()) setNaming(false);
  });

  /** A reason that belongs to one button does not describe the others. */
  const describedBy = (by: string): string | undefined =>
    (pressed()?.by ?? by) === by ? noteId : undefined;
  /** Why a button cannot act now, if it cannot. */
  const unavailable = (by: string, reason: string | null): (() => void) | undefined =>
    reason === null || busy() ? undefined : () => setPressed({ by, why: reason });
  const notLoaded = (): string | null => (profiles.active() === null ? NOT_LOADED : null);
  const changesReason = (): string | null =>
    notLoaded() ??
    (builtIn() ? DEFAULT_FIXED : null) ??
    draft.incorrect() ??
    (profiles.differs() ? null : NOTHING_TO_SAVE);

  async function readAgain(): Promise<void> {
    await ws.app.device.refreshProfiles();
    // The button is gone once the list is there.
    if (document.activeElement === document.body) list?.focus();
  }

  function close(): void {
    setNaming(false);
    saveAsNew?.focus();
  }

  return (
    <Group title="Profile">
      {/* Not the whole group: reading the list again is no change. */}
      <fieldset class="flex min-w-0 flex-col gap-control-gap" disabled={off()}>
        <Select
          ref={list}
          class="scope-profile-list w-full truncate"
          aria-label="Profile"
          aria-describedby={describedBy("list")}
          title={name()}
          disabled={profiles.active() === null}
          value={name()}
          options={profiles.list().map((profile) => profile.name)}
          onChange={profiles.choose}
          onKeyDown={openOnKey}
        />
        <Show
          when={!naming()}
          fallback={
            <NameForm
              onClose={close}
              onDone={() => setNaming(false)}
              unfinished={draft.incorrect() !== null}
            />
          }
        >
          <div class="flex flex-wrap gap-control-gap">
            <Button
              ref={saveAsNew}
              busy={busy()}
              unavailable={unavailable("new", notLoaded() ?? draft.incorrect())}
              aria-describedby={describedBy("new")}
              onClick={firstClick(() => setNaming(true))}
            >
              Save as new
            </Button>
            <Button
              busy={busy()}
              unavailable={unavailable("changes", changesReason())}
              aria-describedby={describedBy("changes")}
              onClick={firstClick(() => void profiles.saveChanges())}
            >
              Save changes
            </Button>
            <Button
              busy={busy()}
              unavailable={unavailable("delete", notLoaded() ?? (builtIn() ? DEFAULT_FIXED : null))}
              aria-describedby={describedBy("delete")}
              onClick={firstClick(profiles.askDelete)}
            >
              Delete
            </Button>
          </div>
        </Show>
      </fieldset>
      {/* Its line is kept, so that the form stays where it is at the first change. */}
      <p id={noteId} role="status" class="min-h-[1lh] text-xs text-text-muted">
        {note()}
      </p>
      <Show when={profiles.loadError() !== null}>
        <Button class="self-start" onClick={() => void readAgain()}>
          Try again
        </Button>
      </Show>
    </Group>
  );
}

/** Takes the place of the buttons. Enter saves, Escape cancels. */
function NameForm(props: {
  /** Closes the form and gives the focus back. */
  readonly onClose: () => void;
  /** Closes it after a save that finished where nobody can see it. */
  readonly onDone: () => void;
  readonly unfinished: boolean;
}): JSX.Element {
  const ws = useWorkspace();
  const problemId = createUniqueId();
  const [name, setName] = createSignal("");
  const [problem, setProblem] = createSignal<string | null>(null);
  let form: HTMLFormElement | undefined;
  let gone = false;
  onCleanup(() => {
    gone = true;
  });
  /** Not removed, and not in a closed drawer. */
  const shown = (): boolean => !gone && !form?.closest("[hidden]");

  async function submit(event: Event): Promise<void> {
    event.preventDefault();
    if (ws.config.applying() || props.unfinished) return;
    setProblem(null);
    const result = await ws.profiles.saveAs(name(), shown);
    if (!result.done) setProblem(result.problem);
    else if (shown()) props.onClose();
    else props.onDone();
  }

  /** A running save cannot be called off, and its outcome belongs here. */
  function cancel(): void {
    if (!ws.config.applying()) props.onClose();
  }

  function onKeyDown(event: KeyboardEvent): void {
    if (event.key !== "Escape") return;
    // Not also the drawer around it.
    event.preventDefault();
    event.stopPropagation();
    cancel();
  }

  return (
    <form
      ref={form}
      class="min-w-0"
      aria-label="Save as new"
      onSubmit={submit}
      onKeyDown={onKeyDown}
    >
      <div class="flex flex-wrap gap-control-gap">
        <input
          ref={(field) => queueMicrotask(() => field.focus())}
          type="text"
          autocomplete="off"
          spellcheck={false}
          placeholder="Name"
          aria-label="Name"
          class={`${CONTROL} flex-[1_1_120px] px-2`}
          aria-invalid={problem() !== null}
          aria-describedby={problemId}
          value={name()}
          onInput={(event) => {
            setName(event.currentTarget.value);
            setProblem(null);
          }}
        />
        <Button
          type="submit"
          variant="primary"
          busy={ws.config.applying()}
          disabled={props.unfinished}
          // A second click would submit the form.
          onClick={firstClick(() => {})}
        >
          Save
        </Button>
        <Button
          unavailable={ws.config.applying() ? () => {} : undefined}
          onClick={firstClick(cancel)}
        >
          Cancel
        </Button>
      </div>
      <Problem id={problemId} text={problem()} />
    </form>
  );
}
