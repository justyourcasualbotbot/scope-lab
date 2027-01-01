import { createEffect, type JSX } from "solid-js";
import type { OscilloscopePlotProps, PlotEngine, TriggerMarker } from "../../src/ui-kit/plot/index";
import { PLOT_COLUMNS, plot } from "./app_page";

export {
  formatTime,
  levelKeyStep,
  limitWindow,
  sameWindow,
  zoomWindow,
} from "../../src/ui-kit/plot/time_axis";

/** The test DOM has no canvas. This records what the page gives to the plot. */
export function OscilloscopePlot(props: OscilloscopePlotProps): JSX.Element {
  plot.mounts += 1;
  let element: HTMLDivElement | undefined;
  plot.lanes = () => props.lanes;
  plot.setGridStep = (stepNs) => props.onGridStepChange?.(stepNs);
  plot.props = props;
  // Like the real plot: a drag moves the plot's own marker first, then the page is told.
  const setTrigger = (marker: TriggerMarker | null): void => {
    plot.marker = marker;
  };
  createEffect(() => setTrigger(props.trigger ?? null));
  plot.dragTrigger = (levelVolts) => {
    if (plot.marker?.kind !== "analog" || plot.marker.locked) return;
    plot.marker = { ...plot.marker, levelVolts };
    props.onTriggerLevelChange?.(levelVolts);
  };
  props.onReady({
    showFrame: (frame) => {
      plot.frames.push(frame);
    },
    setDetail: (frame) => {
      plot.detail = frame;
    },
    setTrigger,
    focus: () => element?.focus(),
  } as PlotEngine);
  props.onColumnsChange?.(PLOT_COLUMNS);
  return <div data-plot="" tabindex="0" ref={element} />;
}
