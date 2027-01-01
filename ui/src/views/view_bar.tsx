import {
  createEffect,
  createMemo,
  createSignal,
  Index,
  type JSX,
  on,
  onCleanup,
  Show,
} from "solid-js";
import {
  Button,
  CloseIcon,
  ExpandIcon,
  IconButton,
  SegmentedControl,
  ToggleButton,
} from "../ui-kit/index";
import { type AnalogChannelId, formatTime } from "../ui-kit/plot/index";
import { focusMovesToMenu } from "./menu_focus";
import { describeFrozen } from "./problems";
import {
  AGENT_NEEDS_CAPTURE,
  agentViewOn,
  VOLTAGE_NEEDS_CHANNEL,
  voltagePressed,
  ZOOM_NEEDS_CAPTURE,
  zoomIn,
  zoomOut,
} from "./view_controls";
import { useWorkspace } from "./workspace_model";

const REASON_MS = 5000;

/** Zone C1, always below the plot and never on top of it. */
export function ViewBar(): JSX.Element {
  const ws = useWorkspace();
  const { view, cursors } = ws;
  const division = (): JSX.Element => (
    // The width is kept, so that the buttons stay where they are while zooming.
    <span
      class={`min-w-[13ch] font-mono text-xs whitespace-nowrap text-text-muted ${phone() ? "flex-1 text-center" : "text-right"}`}
      title="Time between two grid lines"
    >
      {perDivision()}
    </span>
  );
  const perDivision = (): string | null => {
    const stepNs = ws.gridStepNs();
    return stepNs === null ? null : `${formatTime(stepNs, stepNs)} / div`;
  };
  const frozenBecause = createMemo((): string | null => {
    const source = ws.source();
    return source.kind === "frozen" ? describeFrozen(source.reason) : null;
  });
  const zoomBlocked = (): boolean => !view.zoomable();
  // A finger and the keyboard never see a tooltip: a press on a control that is off says why.
  const [reason, setReason] = createSignal<string | null>(null);
  let timer: ReturnType<typeof setTimeout> | undefined;
  function explain(text: string): void {
    clearTimeout(timer);
    setReason(text);
    timer = setTimeout(() => setReason(null), REASON_MS);
  }
  createEffect(on(view.zoomable, () => setReason(null), { defer: true }));
  onCleanup(() => clearTimeout(timer));
  /** For the controls that need a capture. */
  const offBecause = (text: string): (() => void) | undefined =>
    zoomBlocked() ? () => explain(text) : undefined;
  const noChannel = (): boolean => cursors.channels().length === 0;
  const phone = (): boolean => ws.displayClass() === "4";
  const said = (): string | null => reason() ?? frozenBecause();
  const zoomTitle = (text: string): string => (zoomBlocked() ? ZOOM_NEEDS_CAPTURE : text);
  let bar: HTMLElement | undefined;
  let fit: HTMLButtonElement | undefined;
  focusMovesToMenu(() => bar);
  return (
    <section
      ref={bar}
      aria-label="View"
      class={`relative z-2 flex min-h-[calc(var(--scope-control-size)+16px)] flex-none flex-wrap items-center gap-x-3 gap-y-control-gap ${phone() ? "px-2 pb-2" : "px-3.5 pt-1.5 pb-2.5"}`}
    >
      <SegmentedControl
        label="Detail of the picture"
        options={[
          { value: "full", label: "Full" },
          { value: "agent", label: "Agent view" },
        ]}
        value={agentViewOn(ws) ? "agent" : "full"}
        unavailable={offBecause(AGENT_NEEDS_CAPTURE)}
        title={zoomBlocked() ? AGENT_NEEDS_CAPTURE : "Agent view: what an AI agent gets to see"}
        onSelect={view.setMode}
      />
      {/* biome-ignore lint/a11y/useSemanticElements: a fieldset would need a visible legend. */}
      <div role="group" aria-label="Cursors" class="flex flex-none items-center gap-control-gap">
        <ToggleButton
          pressed={cursors.timeOn()}
          onToggle={cursors.toggleTime}
          title="Time cursors: drag them, or use the arrow keys"
        >
          T1 T2
        </ToggleButton>
        <ToggleButton
          pressed={voltagePressed(ws)}
          onToggle={cursors.toggleVoltage}
          unavailable={noChannel() ? () => explain(VOLTAGE_NEEDS_CHANNEL) : undefined}
          title={
            noChannel()
              ? VOLTAGE_NEEDS_CHANNEL
              : "Voltage cursors: drag them, or use the arrow keys"
          }
        >
          V1 V2
        </ToggleButton>
        <Show when={cursors.voltage() !== null && cursors.channels().length > 1}>
          <select
            aria-label="Channel of V1 and V2"
            title="Channel of V1 and V2"
            class="h-control min-w-(--scope-control-size) rounded-control border border-border-control bg-bg-canvas px-1.5 text-input text-text-primary"
            onChange={(event) =>
              cursors.selectChannel(event.currentTarget.value as AnalogChannelId)
            }
          >
            <Index each={cursors.channels()}>
              {(channel) => (
                <option value={channel()} selected={cursors.voltage()?.channel === channel()}>
                  {channel()}
                </option>
              )}
            </Index>
          </select>
        </Show>
      </div>
      {/* A phone has no room for it: its `…` menu removes the mark, which the plot names. */}
      <Show when={!phone() && view.mark()} keyed>
        {(mark) => (
          <span class="flex flex-none items-center gap-1 rounded-control border border-accent pl-2 font-mono text-xs">
            AGENT{mark.tool === null ? "" : ` ${mark.tool}`}
            <IconButton
              variant="ghost"
              label="Remove the agent mark"
              onClick={() => {
                view.removeMark();
                // This button goes with the mark; the focus stays in the bar.
                fit?.focus();
              }}
            >
              <CloseIcon />
            </IconButton>
          </span>
        )}
      </Show>
      {/* Without text it must not take a row of its own. */}
      <p
        class={`text-xs text-text-secondary ${said() === null ? "sr-only" : "min-w-0 flex-1 basis-48"}`}
        role="status"
      >
        {said()}
      </p>
      {/* On a phone a row of its own, with the time in the middle: the inspector's pill lies there. */}
      <div
        class={`flex flex-none items-center gap-control-gap ${phone() ? "basis-full" : "ml-auto"}`}
      >
        <Show when={!phone()}>{division()}</Show>
        <IconButton
          label="Zoom out"
          title={zoomTitle("Zoom out (− on the plot)")}
          unavailable={offBecause(ZOOM_NEEDS_CAPTURE)}
          onClick={() => zoomOut(ws)}
        >
          <span class="font-mono text-base">−</span>
        </IconButton>
        <IconButton
          label="Zoom in"
          title={zoomTitle("Zoom in (+ on the plot)")}
          unavailable={offBecause(ZOOM_NEEDS_CAPTURE)}
          onClick={() => zoomIn(ws)}
        >
          <span class="font-mono text-base">+</span>
        </IconButton>
        <Show when={phone()}>{division()}</Show>
        <Button
          class="min-w-(--scope-control-size)"
          title={zoomTitle("Show the whole capture")}
          ref={fit}
          unavailable={offBecause(ZOOM_NEEDS_CAPTURE)}
          onClick={view.fit}
        >
          Fit
        </Button>
        <Show when={phone()}>
          <IconButton
            label={ws.plotFull() ? "Back to all panels" : "Fill the screen with the waveform"}
            aria-pressed={ws.plotFull()}
            data-plot-full={ws.plotFull() ? "" : undefined}
            onClick={() => ws.setPlotFull(!ws.plotFull())}
          >
            <ExpandIcon />
          </IconButton>
        </Show>
      </div>
    </section>
  );
}
