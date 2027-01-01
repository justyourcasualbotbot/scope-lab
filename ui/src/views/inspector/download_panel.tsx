import { For, type JSX, Show } from "solid-js";
import { describeError } from "../../state/index";
import { Button, DetailsDisclosure } from "../../ui-kit/index";
import { fileName, type Part, type Transfer } from "../download";
import { formatClock } from "../format";
import { errorDetails } from "../problems";
import { useWorkspace } from "../workspace_model";

/** The files of the capture on screen, and how the downloads are doing. */
export function DownloadPanel(props: { readonly class: string }): JSX.Element {
  const ws = useWorkspace();
  const { downloads } = ws;
  const capture = ws.picture.details;
  const button = (part: Part, label: string): JSX.Element => (
    <Show when={capture()}>
      {(shown) => (
        <Button
          data-testid={`download-${part}`}
          busy={downloads.busy(shown().capture_id, part)}
          onClick={() => void downloads.start(shown().capture_id, part)}
        >
          {label}
        </Button>
      )}
    </Show>
  );
  return (
    <Show when={capture() !== null || downloads.list().length > 0}>
      <section data-testid="download" aria-label="Download" class={`flex-none ${props.class}`}>
        <Show when={capture()}>
          {(shown) => (
            <>
              <h2 class="mb-1.5 font-semibold">
                Download{" "}
                <span class="font-mono">{formatClock(shown().metadata.captured_at_ns)}</span>
              </h2>
              <div class="flex flex-wrap gap-control-gap">
                {button("bin", "Data (.bin)")}
                {button("json", "Description (.json)")}
              </div>
              <p class="mt-1 text-xs text-text-muted">
                The samples and how to read them; <code class="font-mono">scope-cli export</code>{" "}
                saves the same two files.
              </p>
              <Show when={shown().temporary}>
                <p class="text-xs text-warning">
                  Only in memory: it is lost when scoped stops. Download it to keep it.
                </p>
              </Show>
            </>
          )}
        </Show>
        <div aria-live="polite">
          <For each={downloads.list()}>{(transfer) => <Status transfer={transfer} />}</For>
        </div>
      </section>
    </Show>
  );
}

function Status(props: { readonly transfer: Transfer }): JSX.Element {
  const ws = useWorkspace();
  const { transfer } = props;
  const failure = transfer.error === null ? null : describeError(transfer.error);
  return (
    <div data-testid="download-status" class="mt-1 flex flex-wrap items-center gap-x-3">
      <p
        class={`min-w-0 flex-1 basis-40 [overflow-wrap:anywhere] ${failure ? "text-problem" : ""}`}
      >
        <span class="font-mono text-xs">{fileName(transfer)}</span>
        {failure === null
          ? ": downloading…"
          : `: ${failure.title}. ${failure.explanation} ${failure.action}`}
      </p>
      <Button onClick={() => ws.downloads.remove(transfer)}>
        {failure === null ? "Cancel" : "Dismiss"}
      </Button>
      <Show when={transfer.error}>
        {(error) => <DetailsDisclosure text={errorDetails(error())} />}
      </Show>
    </div>
  );
}
