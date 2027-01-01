import { createMemo, For, type JSX, onMount, Show } from "solid-js";
import { describeError } from "../../../state/index";
import { Button, DetailsDisclosure } from "../../../ui-kit/index";
import { formatClock } from "../../format";
import type { Result } from "../../measure/model";
import { pluginName } from "../../measure/plugins";
import {
  describeMeasurements,
  describeRequest,
  plainWarning,
  resultText,
  sortWarnings,
  writtenJson,
} from "../../measure/results";
import { errorDetails } from "../../problems";
import { useWorkspace } from "../../workspace_model";

/** The last result, and why the last try failed. */
export function MeasureResult(): JSX.Element {
  const ws = useWorkspace();
  const { measure } = ws;
  return (
    <>
      <div aria-live="polite">
        <Show when={measure.failure()} keyed>
          {(failure) => {
            const { title, explanation, action } = describeError(failure.error);
            const { request } = failure;
            /** Said when another capture is on screen by now. */
            const elsewhere = (): string =>
              ws.picture.details()?.capture_id === request.captureId
                ? ""
                : `, capture ${formatClock(request.capturedAtNs)} ${request.captureId}`;
            return (
              <div data-testid="measure-error" class="mb-3">
                <p class="text-problem">
                  <strong class="font-semibold">
                    {pluginName(request.plugin)}
                    {elsewhere()}: {title}.
                  </strong>{" "}
                  {explanation} {action}
                </p>
                <DetailsDisclosure text={errorDetails(failure.error)} />
              </div>
            );
          }}
        </Show>
      </div>
      <Show when={measure.result()} keyed>
        {(result) => <Shown result={result} />}
      </Show>
    </>
  );
}

function Shown(props: { readonly result: Result }): JSX.Element {
  const ws = useWorkspace();
  const { request, response } = props.result;
  const described = describeMeasurements(request.plugin, response.measurements ?? {});
  const { warnings, cut } = sortWarnings(response.warnings);
  const name = pluginName(request.plugin);
  const [capture, inputs] = describeRequest(request);
  const text = createMemo(() =>
    resultText([`${name} (${request.plugin})`, capture, inputs], described, warnings),
  );
  const json = writtenJson(response);
  let section: HTMLElement | undefined;
  // A long form can leave a new result out of sight. The focus stays where it is.
  onMount(() => {
    if (!ws.measure.takeUnseen()) return;
    queueMicrotask(() => {
      const body = section?.closest<HTMLElement>("[data-tab-body]");
      if (!section || !body) return;
      const top = section.getBoundingClientRect().top - body.getBoundingClientRect().top;
      // Out of sight, or so low that only the heading would show.
      if (top < 0 || top > body.clientHeight - 80) body.scrollTop += top;
    });
  });
  return (
    <section
      ref={section}
      data-testid="measure-result"
      data-outdated={ws.measure.outdated() ? "true" : undefined}
      aria-label="Measurement result"
      class="min-w-0"
    >
      <div class="flex flex-wrap items-center justify-between gap-control-gap">
        <h2 class="font-semibold">{name}</h2>
        <Button onClick={() => void ws.copy(text())}>Copy</Button>
      </div>
      <div class="text-xs text-text-muted [overflow-wrap:anywhere]">
        <p>{capture}</p>
        <p>{inputs}</p>
      </div>
      <p role="status" class="text-warning">
        {ws.measure.outdated()
          ? "Outdated: the capture or the inputs have changed since. Press Measure."
          : ""}
      </p>
      <Show when={warnings.length > 0}>
        <ul data-testid="measure-warnings" class="my-1 text-warning">
          <For each={warnings}>{(warning) => <li>{plainWarning(warning)}</li>}</For>
        </ul>
      </Show>
      <dl class={ws.measure.outdated() ? "opacity-60" : ""}>
        <For each={described.rows}>
          {(row) => (
            <div class="flex flex-wrap items-baseline justify-between gap-x-3 border-b border-border-subtle py-1">
              <dt class="min-w-0 text-text-secondary [overflow-wrap:anywhere]">{row.name}</dt>
              <dd class="min-w-0 text-right font-mono [overflow-wrap:anywhere]">
                {row.value}
                <Show when={row.why}>
                  <span class="block font-sans text-xs text-text-muted">{row.why}</span>
                </Show>
              </dd>
            </div>
          )}
        </For>
      </dl>
      <Show when={described.more > 0}>
        <p class="py-1 text-text-muted">{described.more} more fields in the raw result.</p>
      </Show>
      <Show when={described.table}>
        {(table) => (
          <div class={`mt-2 overflow-x-auto ${ws.measure.outdated() ? "opacity-60" : ""}`}>
            <table class="w-full font-mono text-xs">
              <thead>
                <tr class="font-sans text-text-secondary">
                  <For each={table().columns}>
                    {(column, index) => (
                      <th
                        class={`py-1 font-normal ${index() > 0 ? "pl-2 text-right" : "text-left"}`}
                      >
                        {column}
                      </th>
                    )}
                  </For>
                </tr>
              </thead>
              <tbody>
                <For each={table().rows}>
                  {(row) => (
                    <tr class="border-t border-border-subtle">
                      <For each={row}>
                        {(cell, index) => (
                          <td
                            class={`py-1 ${index() > 0 ? "pl-2 text-right whitespace-nowrap" : "text-left"}`}
                          >
                            {cell}
                          </td>
                        )}
                      </For>
                    </tr>
                  )}
                </For>
              </tbody>
            </table>
            <Show when={table().note}>
              <p class="mt-1 text-xs text-text-muted">{table().note}</p>
            </Show>
          </div>
        )}
      </Show>
      <details class="mt-2 text-text-muted">
        <summary class="w-fit cursor-pointer py-1">Raw result</summary>
        <Show when={cut}>
          <p data-testid="measure-cut" class="mb-1 text-xs">
            {cut}
          </p>
        </Show>
        <Show when={json} fallback={<p>Too deeply nested to show.</p>}>
          {(whole) => (
            <>
              <Button onClick={() => void ws.copy(whole())}>Copy JSON</Button>
              <pre class="max-h-60 overflow-auto font-mono text-xs whitespace-pre-wrap text-text-secondary select-text [overflow-wrap:anywhere]">
                {writtenJson(response, true)}
              </pre>
            </>
          )}
        </Show>
      </details>
    </section>
  );
}
