import { createEffect, createSignal, createUniqueId, type JSX, on, Show } from "solid-js";
import { describeError } from "../../../state/index";
import { Button } from "../../../ui-kit/index";
import { DEFAULT_FIXED } from "../../profiles";
import { useWorkspace } from "../../workspace_model";
import { CONTROL, Group, Problem, Select } from "./fields";

const NOTHING_TO_SAVE = "There is nothing to save.";

/**
 * In a closed list some browsers choose with every key, and choosing loads a profile into the
 * oscilloscope. So the keys open the list, and Enter chooses. Others open it themselves.
 */
function openOnKey(event: KeyboardEvent & { readonly currentTarget: HTMLSelectElement }): void {
  const chooses = /^(Arrow.*|Page.*|Home|End|[^ ])$/u.test(event.key);
  const shortcut = event.ctrlKey || event.metaKey || event.altKey;
  const list = event.currentTarget;
  if (!chooses || shortcut || typeof list.showPicker !== "function") return;
  // Firefox sends the keys of an open list here as well; those must keep working.
  if (!CSS.supports("selector(:open)") || list.matches(":open")) return;
  event.preventDefault();
  list.showPicker();
}

/** The settings that `scoped` keeps under a name. Loading and saving act at once. */
export function ProfileGroup(): JSX.Element {
  const ws = useWorkspace();
  const { profiles, config: draft } = ws;
  const noteId = createUniqueId();
  const [naming, setNaming] = createSignal(false);
  const [pressed, setPressed] = createSignal<string | null>(null);
  let saveAsNew: HTMLButtonElement | undefined;

  const off = (): boolean => !ws.online() || ws.controlOwner() !== "mine";
  const name = (): string => profiles.active()?.name ?? "";
  const builtIn = (): boolean => profiles.active()?.built_in === true;
  const busy = draft.applying;

  /** What the profile and the form have to do with each other. */
  const state = (): string | null => {
    if (profiles.active() === null) return null;
    if (!builtIn()) return profiles.differs() ? "Differs from the saved profile." : null;
    return profiles.differs()
      ? "Differs from Default, which cannot be changed. Use “Save as new”."
      : DEFAULT_FIXED;
  };
  const readError = (): string | null => {
    const error = profiles.loadError();
    if (error === null) return null;
    return `The profiles could not be read. ${describeError(error).action}`;
  };
  const note = (): string | null =>
    readError() ?? draft.incorrect() ?? pressed() ?? (naming() ? null : state());
  // A press on a button that is off said why; that is over once something changes.
  createEffect(on([state, off], () => setPressed(null), { defer: true }));

  /** Why a button cannot act now, if it cannot. */
  const unavailable = (reason: string | null): (() => void) | undefined =>
    reason === null || busy() ? undefined : () => setPressed(reason);
  const changesReason = (): string | null =>
    (builtIn() ? DEFAULT_FIXED : null) ??
    draft.incorrect() ??
    (profiles.differs() ? null : NOTHING_TO_SAVE);

  function close(): void {
    setNaming(false);
    saveAsNew?.focus();
  }

  return (
    <Group title="Profile" disabled={off()}>
      <Select
        class="w-full truncate"
        aria-label="Profile"
        aria-describedby={noteId}
        title={name()}
        disabled={profiles.active() === null}
        value={name()}
        options={profiles.list().map((profile) => profile.name)}
        onChange={profiles.choose}
        onKeyDown={openOnKey}
      />
      <Show
        when={!naming()}
        fallback={<NameForm onClose={close} unfinished={draft.incorrect() !== null} />}
      >
        <div class="flex flex-wrap gap-control-gap">
          <Button
            ref={saveAsNew}
            busy={busy()}
            unavailable={unavailable(draft.incorrect())}
            aria-describedby={noteId}
            onClick={() => setNaming(true)}
          >
            Save as new
          </Button>
          <Button
            busy={busy()}
            unavailable={unavailable(changesReason())}
            aria-describedby={noteId}
            onClick={() => void profiles.saveChanges()}
          >
            Save changes
          </Button>
          <Button
            busy={busy()}
            unavailable={unavailable(builtIn() ? DEFAULT_FIXED : null)}
            aria-describedby={noteId}
            onClick={profiles.askDelete}
          >
            Delete
          </Button>
        </div>
      </Show>
      <p id={noteId} role="status" class="text-xs text-text-muted empty:hidden">
        {note()}
      </p>
    </Group>
  );
}

/** Takes the place of the buttons. Enter saves, Escape cancels. */
function NameForm(props: {
  readonly onClose: () => void;
  readonly unfinished: boolean;
}): JSX.Element {
  const ws = useWorkspace();
  const problemId = createUniqueId();
  const [name, setName] = createSignal("");
  const [problem, setProblem] = createSignal<string | null>(null);

  async function submit(event: Event): Promise<void> {
    event.preventDefault();
    if (ws.config.applying() || props.unfinished) return;
    setProblem(null);
    const result = await ws.profiles.saveAs(name());
    if (result.done) props.onClose();
    else setProblem(result.problem);
  }

  function onKeyDown(event: KeyboardEvent): void {
    if (event.key !== "Escape") return;
    // Not also the drawer around it.
    event.preventDefault();
    event.stopPropagation();
    props.onClose();
  }

  return (
    <form class="min-w-0" aria-label="Save as new" onSubmit={submit} onKeyDown={onKeyDown}>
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
        >
          Save
        </Button>
        <Button onClick={props.onClose}>Cancel</Button>
      </div>
      <Problem id={problemId} text={problem()} />
    </form>
  );
}
