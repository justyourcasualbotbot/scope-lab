import { type JSX, Show } from "solid-js";
import { describeError } from "../state/index";
import { Button } from "../ui-kit/index";
import { fieldName, type ProblemPlace } from "./config_fields";
import { errorDetails } from "./problems";
import { useWorkspace } from "./workspace_model";

const CHANGED_MEANWHILE = "The settings changed meanwhile. Your changes are kept.";
export const LEAVE_REFUSED = "Apply or discard your changes before you leave Manual.";
const BAD_COMBINATION = "The oscilloscope does not take this combination of settings.";

/** The bar is gone after Apply and Discard: the focus goes to what is open, not nowhere. */
export function leaveBar(dirty: boolean): void {
  const focused = document.activeElement;
  const lost = focused === document.body || focused?.closest(".scope-unsaved") !== null;
  if (dirty || !lost) return;
  const places = document.querySelectorAll<HTMLElement>(
    '[role="tab"][aria-selected="true"], [data-opens-inspector], .scope-seam-pill, [data-plot-full]',
  );
  [...places].find((place) => place.closest("[hidden]") === null)?.focus();
}

/** Zone E: the unsaved changes, whichever tab is open and also without the inspector. */
export function UnsavedBar(): JSX.Element {
  const ws = useWorkspace();
  const draft = ws.config;

  const count = (): string => {
    const changes = draft.count();
    if (changes === 0) return "Unfinished entry";
    return `${changes} ${changes === 1 ? "change" : "changes"}`;
  };

  function failureText(): string | null {
    const failure = draft.failure();
    if (failure === null) return null;
    const not = failure.action === "save" ? "Not saved." : "Not applied.";
    if (failure.kind === "refused") {
      // What the daemon named comes before what else is marked.
      const named = Object.keys(failure.problems);
      const [place] = (named.length > 0 ? named : Object.keys(draft.problems())) as ProblemPlace[];
      if (place === undefined) return `${not} ${BAD_COMBINATION}`;
      return place === "inputs"
        ? `${not} ${draft.problems().inputs}`
        : `${not} Correct “${fieldName(place)}”.`;
    }
    const { title, action } = describeError(failure.error);
    if (failure.kind === "unknown") {
      return `${title}. It is not clear whether the settings arrived. ${action}`;
    }
    // What changed is said below.
    if (failure.error.code === "ConfigRevisionMismatch") return not;
    return `${not} ${title}. ${action}`;
  }

  /** One reason at a time, the one that has to go first: on a phone the form needs the room. */
  const problem = (): string | null =>
    draft.applying()
      ? null
      : (draft.locked() ??
        (draft.leaveRefused() ? LEAVE_REFUSED : null) ??
        draft.incorrect() ??
        failureText() ??
        (draft.badCombination() ? BAD_COMBINATION : null));
  const changed = (): boolean =>
    draft.locked() === null &&
    (draft.changedMeanwhile() || draft.failure()?.error.code === "ConfigRevisionMismatch");
  const details = (): string | undefined => {
    const failure = draft.failure();
    return failure === null ? undefined : errorDetails(failure.error);
  };

  return (
    <section class="scope-unsaved" aria-label="Unsaved changes" hidden={!draft.dirty()}>
      <div aria-live="polite" class="min-w-0 basis-full empty:hidden">
        <Show when={problem()}>
          {(text) => (
            <p class="text-warning" title={details()}>
              {text()}
            </p>
          )}
        </Show>
        <Show when={changed()}>
          <p class="text-warning">{CHANGED_MEANWHILE}</p>
        </Show>
      </div>
      <p class="mr-auto font-semibold">{count()}</p>
      <Button
        disabled={draft.applying()}
        onClick={() => {
          draft.discard();
          leaveBar(draft.dirty());
        }}
      >
        Discard
      </Button>
      <Button
        variant="primary"
        busy={draft.applying()}
        disabled={!draft.applying() && (draft.locked() ?? draft.incorrect()) !== null}
        onClick={() => void draft.apply().then(() => leaveBar(draft.dirty()))}
      >
        Apply
      </Button>
    </section>
  );
}
