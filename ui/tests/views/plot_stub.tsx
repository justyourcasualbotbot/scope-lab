import type { JSX } from "solid-js";
import type { OscilloscopePlotProps, PlotEngine } from "../../src/ui-kit/plot/index";
import { plot } from "./app_page";

export { formatTime } from "../../src/ui-kit/plot/time_axis";

/** The test DOM has no canvas. This records what the page gives to the plot. */
export function OscilloscopePlot(props: OscilloscopePlotProps): JSX.Element {
  plot.mounts += 1;
  plot.lanes = () => props.lanes;
  plot.setGridStep = (stepNs) => props.onGridStepChange?.(stepNs);
  props.onReady({
    showFrame: (frame) => {
      plot.frames.push(frame);
    },
  } as PlotEngine);
  return <div data-plot="" />;
}
