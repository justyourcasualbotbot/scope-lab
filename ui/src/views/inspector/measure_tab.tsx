import { createUniqueId, For, type JSX, Show } from "solid-js";
import { Button, FourState, StateMessage } from "../../ui-kit/index";
import { singleBlocked } from "../commands";
import { useWorkspace } from "../workspace_model";
import { MeasureInputs } from "./measure/inputs";
import { MeasureResult } from "./measure/result";
import { TabBody } from "./tab_body";

/** Runs a measurement plugin on the capture that is on screen. */
export function MeasureTab(): JSX.Element {
  const ws = useWorkspace();
  const plugins = ws.measure.plugins;
  const phase = (): "data" | "empty" | "loading" | "error" => {
    const all = plugins();
    if (all === null) return ws.online() ? "error" : "loading";
    return all.length > 0 ? "data" : "empty";
  };
  return (
    <TabBody>
      <FourState
        phase={phase()}
        loading="Loading the measurements"
        error={
          <StateMessage title="No measurements">
            The daemon did not send what it can measure.
          </StateMessage>
        }
        empty={
          <StateMessage title="No measurement is installed">
            This build of scoped has none switched on.
          </StateMessage>
        }
      >
        <Show when={ws.view.zoomable()} fallback={<NeedsCapture />}>
          <Form />
        </Show>
        <MeasureResult />
      </FourState>
    </TabBody>
  );
}

/** The live view and a frozen picture cannot be measured. */
function NeedsCapture(): JSX.Element {
  const ws = useWorkspace();
  /** A capture is chosen and on the way. */
  const loading = (): boolean => ws.source().kind === "capture" && ws.picture.error() === null;
  return (
    <div class="mb-4 flex flex-col items-start gap-control-gap text-text-secondary">
      <Show when={!loading()} fallback={<p>Loading the capture…</p>}>
        <p>Measuring needs a capture. Single takes one with the present settings.</p>
        <Button
          variant="primary"
          disabled={!ws.waiting() && singleBlocked(ws) !== undefined}
          title={ws.waiting() ? undefined : singleBlocked(ws)}
          busy={ws.app.capture.active()?.cancelling ?? false}
          onClick={() => void ws.single()}
        >
          {ws.waiting() ? "Cancel" : "Single"}
        </Button>
      </Show>
    </div>
  );
}

function Form(): JSX.Element {
  const ws = useWorkspace();
  const { measure } = ws;
  const reasonId = createUniqueId();
  /** Enter in a field measures; there is no form that would do it. */
  function onKeyDown(event: KeyboardEvent): void {
    if (event.key === "Enter" && (event.target as HTMLElement).matches("[data-number]")) {
      event.preventDefault();
      void measure.run();
    }
  }
  return (
    // biome-ignore lint/a11y/noStaticElementInteractions: only catches Enter of the fields.
    <div data-testid="measure-form" class="mb-4" onKeyDown={onKeyDown}>
      <fieldset class="mb-3 min-w-0">
        <legend class="mb-1 font-semibold">Measurement</legend>
        <div class="flex flex-wrap gap-x-4">
          <For each={measure.plugins()?.map((plugin) => plugin.id)}>
            {(id) => (
              <label class="flex min-h-control cursor-pointer items-center gap-2">
                <input
                  type="radio"
                  name={`${reasonId}-plugin`}
                  class="size-4 flex-none accent-(--scope-accent)"
                  checked={measure.plugin()?.id === id}
                  onChange={() => measure.choose(id)}
                />
                <span>{measure.plugins()?.find((plugin) => plugin.id === id)?.name}</span>
                <span class="font-mono text-xs text-text-muted">{id}</span>
              </label>
            )}
          </For>
        </div>
      </fieldset>
      <MeasureInputs />
      <div class="mt-3 flex flex-wrap items-center gap-control-gap">
        {/* One button for both, so that it keeps its place and the focus. */}
        <Button
          variant="primary"
          class="min-w-[6.5rem]"
          data-testid="measure-run"
          busy={measure.running() && !measure.cancellable()}
          // Not `disabled`, which would drop the focus.
          unavailable={!measure.running() && measure.blocked() !== null ? () => {} : undefined}
          aria-describedby={reasonId}
          onClick={() => (measure.cancellable() ? measure.cancel() : void measure.run())}
          onKeyDown={(event: KeyboardEvent) => {
            // A held key would start and cancel by turns.
            if (event.repeat) event.preventDefault();
          }}
        >
          {measure.cancellable() ? "Cancel" : "Measure"}
        </Button>
        <p id={reasonId} role="status" class="min-w-0 flex-1 basis-40 text-text-secondary">
          {measure.running() ? "Measuring…" : measure.blocked()}
        </p>
      </div>
    </div>
  );
}
