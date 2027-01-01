import "../../../src/styles/tokens.css";

import { createSignal, type JSX } from "solid-js";
import { render } from "solid-js/web";
import type { TimeWindow } from "../../../src/types/index";
import {
  OscilloscopePlot,
  type PlotCursors,
  type PlotEngine,
  type TriggerMarker,
} from "../../../src/ui-kit/plot/index";
import { createFrame, createLanes } from "./signals";

/**
 * Test page around the real plot. Options in the query string:
 *   live=60      frames per second; without it, one still picture
 *   analog, digital, bins, noise, clipped, offset, theme
 *   agent=1      agent window; mode=agent: coarse bars
 *   delayMs=20   blocks every canvas clear for this long, to prove that the test can fail
 */
const query = new URLSearchParams(location.search);
const numberOption = (name: string, fallback: number): number =>
  Number(query.get(name) ?? fallback);

const liveRate = numberOption("live", 0);
const analog = numberOption("analog", 4);
const digital = numberOption("digital", 16);
const signalOptions = {
  analog,
  digital,
  bins: numberOption("bins", 1200),
  noise: numberOption("noise", 0.02),
  clipped: query.get("clipped") === "1",
  offset: numberOption("offset", 0),
};
document.documentElement.dataset["theme"] = query.get("theme") ?? "dark";

const delayMs = numberOption("delayMs", 0);
if (delayMs > 0) {
  const original = CanvasRenderingContext2D.prototype.clearRect;
  CanvasRenderingContext2D.prototype.clearRect = function (x, y, width, height): void {
    const end = performance.now() + delayMs;
    while (performance.now() < end) {
      // Busy on purpose.
    }
    original.call(this, x, y, width, height);
  };
}

function startFrames(engine: PlotEngine): void {
  // Prepared up front, so that the measurements contain only the plot's own work.
  const frames = Array.from({ length: liveRate > 0 ? 24 : 1 }, (_, seed) =>
    createFrame(signalOptions, seed),
  );
  let next = 0;
  const send = (): void => {
    engine.setFrame(frames[next % frames.length] ?? null);
    next += 1;
  };
  send();
  if (liveRate > 0) {
    setInterval(send, 1000 / liveRate);
  }
}

function HarnessPage(): JSX.Element {
  const lanes = createLanes(analog, digital);
  const [view, setView] = createSignal<TimeWindow | null>(null);
  const [cursors, setCursors] = createSignal<PlotCursors>({ t1Ns: 20_000, t2Ns: 120_000 });
  const [trigger, setTrigger] = createSignal<TriggerMarker>({
    kind: "analog",
    channel: "A",
    levelVolts: 0,
    locked: false,
  });
  return (
    <div id="box" class="h-screen w-screen p-3">
      <OscilloscopePlot
        lanes={lanes}
        view={view()}
        viewLimits={{ bounds: { tStartNs: -125_000, tEndNs: 375_000 }, minSpanNs: 100 }}
        zoomEnabled={liveRate === 0}
        cursors={cursors()}
        trigger={analog > 0 ? trigger() : { kind: "digital", bit: 0 }}
        agentWindow={
          query.get("agent") === "1"
            ? { tStartNs: 180_000, tEndNs: 260_000, label: "AGENT timing_edges" }
            : null
        }
        displayMode={query.get("mode") === "agent" ? "agent" : "full"}
        onViewChange={setView}
        onCursorMove={(id, tNs) =>
          setCursors((old) =>
            id === "T1" ? { t1Ns: tNs, t2Ns: old.t2Ns } : { t1Ns: old.t1Ns, t2Ns: tNs },
          )
        }
        onTriggerLevelChange={(levelVolts) =>
          setTrigger({ kind: "analog", channel: "A", levelVolts, locked: false })
        }
        onReady={startFrames}
      />
    </div>
  );
}

const root = document.getElementById("root");
if (root !== null) {
  render(() => <HarnessPage />, root);
}
