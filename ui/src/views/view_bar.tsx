import { type JSX, Show } from "solid-js";
import { ExpandIcon, IconButton } from "../ui-kit/index";
import { formatTime } from "../ui-kit/plot/index";
import { describeFrozen } from "./problems";
import { useWorkspace } from "./workspace_model";

/** Zone C1, always below the plot and never on top of it. */
export function ViewBar(): JSX.Element {
  const ws = useWorkspace();
  const division = (): string | null => {
    const stepNs = ws.gridStepNs();
    return stepNs === null ? null : `${formatTime(stepNs, stepNs)} / div`;
  };
  const frozenBecause = (): string | null => {
    const source = ws.source();
    return source.kind === "frozen" ? describeFrozen(source.reason) : null;
  };
  return (
    <section
      aria-label="View"
      class={`relative z-2 flex min-h-[calc(var(--scope-control-size)+16px)] flex-none items-center gap-3 ${ws.displayClass() === "4" ? "px-2 pt-1.5 pb-3.5" : "px-3.5 pt-1.5 pb-2.5"}`}
    >
      <Show when={division()}>
        {(text) => (
          <span
            class="flex-none font-mono text-xs text-text-muted"
            title="Time between two grid lines"
          >
            {text()}
          </span>
        )}
      </Show>
      <p class="min-w-0 flex-1 text-xs text-text-secondary" role="status">
        {frozenBecause()}
      </p>
      <Show when={ws.displayClass() === "4"}>
        <IconButton
          label={ws.plotFull() ? "Back to all panels" : "Fill the screen with the waveform"}
          aria-pressed={ws.plotFull()}
          onClick={() => ws.setPlotFull(!ws.plotFull())}
        >
          <ExpandIcon />
        </IconButton>
      </Show>
    </section>
  );
}
