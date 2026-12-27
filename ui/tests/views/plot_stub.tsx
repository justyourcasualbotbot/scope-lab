import type { JSX } from "solid-js";
import type { OscilloscopePlotProps, PlotEngine } from "../../src/ui-kit/plot/index";
import { PLOT_COLUMNS, plot } from "./app_page";

export {
  formatTime,
  limitWindow,
  sameWindow,
  zoomWindow,
} from "../../src/ui-kit/plot/time_axis";

/** The test DOM has no canvas. This records what the page gives to the plot. */
export function OscilloscopePlot(props: OscilloscopePlotProps): JSX.Element {
  plot.mounts += 1;
  plot.lanes = () => props.lanes;
  plot.setGridStep = (stepNs) => props.onGridStepChange?.(stepNs);
  plot.props = props;
  props.onReady({
    showFrame: (frame) => {
      plot.frames.push(frame);
    },
    setDetail: (frame) => {
      plot.detail = frame;
    },
  } as PlotEngine);
  props.onColumnsChange?.(PLOT_COLUMNS);
  return <div data-plot="" />;
}
