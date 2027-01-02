import { createSignal, createUniqueId, type JSX, Show } from "solid-js";
import { describeError } from "../state/index";
import { Button, Dialog } from "../ui-kit/index";
import { CommandPalette } from "./command_palette";
import type { ProfileQuestion } from "./profiles";
import { useWorkspace } from "./workspace_model";

/** Zone F, dialogs. The token dialog wins, because nothing else works without a token. */
export function WorkspaceDialogs(): JSX.Element {
  const ws = useWorkspace();
  return (
    <Show when={ws.app.connection.state().phase !== "unauthorized"} fallback={<TokenDialog />}>
      <Show when={ws.releaseAsked()}>
        <ReleaseDialog />
      </Show>
      <Show when={ws.profiles.asked()}>{(asked) => <ProfileDialog question={asked()} />}</Show>
      <CommandPalette />
    </Show>
  );
}

function ReleaseDialog(): JSX.Element {
  const ws = useWorkspace();
  return (
    <Dialog title="Release the oscilloscope?" onClose={ws.closeRelease}>
      <p class="mb-4 text-text-secondary">
        Other software, such as PicoScope 7, can then use it. Live view and captures stop until you
        press Acquire USB. Saved captures stay available.
      </p>
      <div class="flex flex-wrap justify-end gap-control-gap">
        <Button variant="ghost" autofocus onClick={ws.closeRelease}>
          Cancel
        </Button>
        <Button variant="primary" onClick={() => void ws.releaseUsb()}>
          Release USB
        </Button>
      </div>
    </Dialog>
  );
}

function ProfileDialog(props: { readonly question: ProfileQuestion }): JSX.Element {
  const ws = useWorkspace();
  const load = (): boolean => props.question.kind !== "delete";
  return (
    <Dialog title={load() ? "Load profile?" : "Delete profile?"} onClose={ws.profiles.cancel}>
      <p class="mb-4 text-text-secondary [overflow-wrap:anywhere]">
        <Show
          when={load()}
          fallback={
            <>
              Delete “{props.question.name}”? This cannot be undone.
              <Show when={ws.profiles.active()?.name === props.question.name}>
                {" "}
                The default profile will be loaded.
              </Show>
            </>
          }
        >
          {props.question.kind === "discard"
            ? `Discard your changes and load “${props.question.name}”?`
            : `The current settings are not saved in a profile. Load “${props.question.name}” anyway?`}
        </Show>
      </p>
      <div class="flex flex-wrap justify-end gap-control-gap">
        <Button variant="ghost" autofocus onClick={ws.profiles.cancel}>
          Cancel
        </Button>
        <Button variant="primary" onClick={ws.profiles.confirm}>
          {{ discard: "Discard and load", leave: "Load", delete: "Delete" }[props.question.kind]}
        </Button>
      </div>
    </Dialog>
  );
}

/** The token goes to `submitToken` only; it is never stored, logged, or put into the address. */
export function TokenDialog(): JSX.Element {
  const { app } = useWorkspace();
  const inputId = createUniqueId();
  const [message, setMessage] = createSignal<string | null>(null);
  const [checking, setChecking] = createSignal(false);
  let input: HTMLInputElement | undefined;

  async function submit(event: Event): Promise<void> {
    event.preventDefault();
    if (input === undefined || checking()) {
      return;
    }
    if (input.value.trim() === "") {
      setMessage("Enter the token.");
      input.focus();
      return;
    }
    setMessage(null);
    setChecking(true);
    const result = await app.connection.submitToken(input.value);
    setChecking(false);
    if (!result.ok && result.error.kind !== "aborted") {
      const { explanation, action } = describeError(result.error);
      setMessage(
        result.error.code === "Unauthorized"
          ? "This token is wrong. Check it and try again."
          : `${explanation} ${action}`,
      );
      input.select();
      input.focus();
    }
  }

  return (
    // Without a token there is nothing to show, so Esc does not close this one.
    <Dialog title="Access token needed" onClose={() => input?.focus()}>
      <p class="mb-3 text-text-secondary">
        This oscilloscope is protected. The token is the value of{" "}
        <code class="font-mono text-text-primary">SCOPED_API_TOKEN</code> on the computer that runs
        scoped. Ask the person who set it up.
      </p>
      <form onSubmit={(event) => void submit(event)}>
        <label for={inputId} class="mb-1 block font-medium">
          Token
        </label>
        <input
          ref={input}
          id={inputId}
          type="password"
          autocomplete="off"
          autofocus
          class="block h-control w-full rounded-control border border-border-control bg-bg-canvas px-2 font-mono text-input aria-invalid:border-problem"
          aria-invalid={message() !== null}
          aria-describedby={`${inputId}-hint ${inputId}-message`}
        />
        <p id={`${inputId}-message`} role="alert" class="mt-1 min-h-5 text-problem">
          {message()}
        </p>
        <p id={`${inputId}-hint`} class="mb-4 text-xs text-text-muted">
          It is kept only until you close or reload this page.
        </p>
        <div class="flex justify-end">
          <Button type="submit" variant="primary" busy={checking()}>
            {checking() ? "Checking" : "Connect"}
          </Button>
        </div>
      </form>
    </Dialog>
  );
}
