import { createEffect, type JSX, onCleanup, onMount } from "solid-js";
import type { TimeWindow } from "../../types/index";
import { PlotEngine } from "./plot_engine";
import type {
  AgentWindow,
  PlotCallbacks,
  PlotCursors,
  PlotDisplayMode,
  PlotLanes,
  TriggerMarker,
  ViewLimits,
  VoltageCursors,
} from "./plot_types";

export interface OscilloscopePlotProps extends PlotCallbacks {
  readonly lanes: PlotLanes;
  /** Visible window; leave out or `null` to always show the whole frame. */
  readonly view?: TimeWindow | null | undefined;
  readonly viewLimits?: ViewLimits | null | undefined;
  /** Zooming and panning by wheel, pinch, drag, and keys. Off by default (live view). */
  readonly zoomEnabled?: boolean | undefined;
  readonly cursors?: PlotCursors | null | undefined;
  readonly voltageCursors?: VoltageCursors | null | undefined;
  readonly trigger?: TriggerMarker | null | undefined;
  readonly agentWindow?: AgentWindow | null | undefined;
  readonly displayMode?: PlotDisplayMode | undefined;
  /** Smaller minimum lane heights for phones. Left out: chosen by width. */
  readonly compact?: boolean | undefined;
  /** Name for screen readers. */
  readonly label?: string | undefined;
  readonly class?: string | undefined;
  /** Receives the engine once it is mounted. Pass frames to `engine.setFrame`, not to signals. */
  readonly onReady: (engine: PlotEngine) => void;
}

/** Fills its parent box, which needs a size of its own. */
export function OscilloscopePlot(props: OscilloscopePlotProps): JSX.Element {
  let host: HTMLDivElement | undefined;
  onMount(() => {
    if (host === undefined) {
      return;
    }
    const engine = new PlotEngine(host);
    onCleanup(() => engine.dispose());
    engine.setCallbacks({
      onViewChange: (view) => props.onViewChange?.(view),
      onCursorMove: (cursor, value) => props.onCursorMove?.(cursor, value),
      onTriggerLevelChange: (level) => props.onTriggerLevelChange?.(level),
      onGridStepChange: (stepNs) => props.onGridStepChange?.(stepNs),
      onColumnsChange: (columns) => props.onColumnsChange?.(columns),
    });
    createEffect(() => engine.setLabel(props.label ?? "Oscilloscope plot"));
    createEffect(() => engine.setLanes(props.lanes));
    createEffect(() => engine.setCompact(props.compact ?? null));
    createEffect(() => engine.setViewLimits(props.viewLimits ?? null));
    createEffect(() => engine.setView(props.view ?? null));
    createEffect(() => engine.setZoomEnabled(props.zoomEnabled ?? false));
    createEffect(() => engine.setCursors(props.cursors ?? null));
    createEffect(() => engine.setVoltageCursors(props.voltageCursors ?? null));
    createEffect(() => engine.setTrigger(props.trigger ?? null));
    createEffect(() => engine.setAgentWindow(props.agentWindow ?? null));
    createEffect(() => engine.setDisplayMode(props.displayMode ?? "full"));
    props.onReady(engine);
  });
  return (
    <div
      ref={host}
      class={props.class}
      style={{ position: "relative", width: "100%", height: "100%" }}
    />
  );
}
