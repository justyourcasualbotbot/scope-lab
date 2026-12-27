import { createEffect, createSignal, on, onCleanup } from "solid-js";
import type { AppState } from "../state/index";
import type { ClientError, PlotFrame, TimeWindow } from "../types/index";
import { sameWindow } from "../ui-kit/plot/index";
import { type CaptureDetails, type FrameShape, widenToSamples } from "./picture";

/** A quick series of zoom steps asks for one envelope. */
const DETAIL_DELAY_MS = 100;
/**
 * The coarse view of an AI agent: `scope-cli slice --bins 50`, as `docs/agent/operation/workflow.md`
 * shows it. The daemon's own default is far finer, and agents are told to choose.
 */
const AGENT_BINS = 50;
/** Loaded on both sides of the window, as a share of it, so that small pans need nothing new. */
const MARGIN = 0.25;
/** The most that the envelope route answers. */
const MAX_BINS = 16_384;
/** A picture this much coarser than the plot is still sharp enough. */
const SHARPNESS = 1.15;
const SLOT = "detail";

type DetailSink = (frame: PlotFrame | null) => void;

/** What the page wants to see. */
interface DetailRequest {
  /** The capture on screen; null in the live view and while it loads. */
  readonly capture: CaptureDetails | null;
  /** Null: the whole capture. */
  readonly view: TimeWindow | null;
  /** Load what an AI agent would get for the view, instead of all the detail that fits. */
  readonly agent: boolean;
  /** Width of the time axis in device pixels; 0 before the plot is measured. */
  readonly columns: number;
  /** The picture of the whole capture. */
  readonly whole: FrameShape | null;
  readonly online: boolean;
}

/** An envelope that is loaded or asked for. */
interface Part {
  readonly captureId: string;
  readonly agent: boolean;
  readonly window: TimeWindow;
  readonly bins: number;
  /** One bin per sample: no request can show more. */
  readonly everySample: boolean;
}

/**
 * Loads the envelope of the zoomed window and hands it to the plot, which keeps the whole capture
 * around it. The older picture stays until the new one is there.
 */
export function createDetail(app: AppState, request: () => DetailRequest) {
  let sink: DetailSink = () => {};
  let shown: (Part & { readonly frame: PlotFrame }) | null = null;
  let wanted: Part | null = null;
  let timer: ReturnType<typeof setTimeout> | undefined;
  let lastAgent = false;
  const [error, setError] = createSignal<ClientError | null>(null);

  function cancel(): void {
    clearTimeout(timer);
    if (wanted !== null) {
      wanted = null;
      app.captures.cancelEnvelope(SLOT);
    }
  }

  function show(next: typeof shown): void {
    if (shown !== next) {
      shown = next;
      sink(next?.frame ?? null);
    }
  }

  async function load(part: Part, sampleNs: number): Promise<void> {
    const result = await app.captures.loadEnvelope({
      captureId: part.captureId,
      slot: SLOT,
      tStartNs: part.window.tStartNs,
      tEndNs: part.window.tEndNs,
      bins: part.bins,
    });
    // Something else is wanted by now.
    if (wanted !== part) {
      return;
    }
    wanted = null;
    if (!result.ok) {
      if (result.error.kind !== "aborted") {
        setError(result.error);
      }
      return;
    }
    // Fewer bins than asked for: every sample has its own.
    const everySample = result.value.frame.binCount < part.bins;
    const frame = everySample ? widenToSamples(result.value.frame, sampleNs) : result.value.frame;
    setError(null);
    // Bins of an agent are asked for again when the window changes, not when it was snapped.
    show({ ...part, everySample, window: part.agent ? part.window : frame, frame });
  }

  function update({ capture, view, agent, columns, whole, online }: DetailRequest): void {
    if (capture === null || columns <= 0 || whole === null || (view === null && !agent)) {
      cancel();
      show(null);
      setError(null);
      return;
    }
    const { capture_id: captureId, t_start_ns: start, t_end_ns: end } = capture.metadata;
    const sampleNs = capture.metadata.sample_interval_ns;
    const visible = view ?? { tStartNs: start, tEndNs: end };
    const span = visible.tEndNs - visible.tStartNs;
    // A request of the other mode, and its failure, are of no use any more, also while offline.
    if (agent !== lastAgent) {
      lastAgent = agent;
      cancel();
      setError(null);
    }
    // Bars of an agent say nothing about the detailed picture.
    if (!agent && shown?.agent) {
      show(null);
    }

    const enough = (part: Part): boolean => {
      if (part.captureId !== captureId || part.agent !== agent) return false;
      // An agent sees exactly its window.
      if (agent) return sameWindow(part.window, visible);
      return (
        part.window.tStartNs <= visible.tStartNs + sampleNs &&
        part.window.tEndNs >= visible.tEndNs - sampleNs &&
        (part.everySample ||
          (part.window.tEndNs - part.window.tStartNs) / part.bins <= (span / columns) * SHARPNESS)
      );
    };
    const wholeIsEnough =
      !agent &&
      (whole.binCount >= capture.metadata.num_samples ||
        (whole.tEndNs - whole.tStartNs) / whole.binCount <= (span / columns) * SHARPNESS);
    if (wholeIsEnough || (shown !== null && enough(shown))) {
      cancel();
      setError(null);
      return;
    }
    if (!online || (wanted !== null && enough(wanted))) {
      return;
    }

    const margin = agent ? 0 : span * MARGIN;
    const window = {
      tStartNs: Math.max(start, visible.tStartNs - margin),
      tEndNs: Math.min(end, visible.tEndNs + margin),
    };
    const loaded = window.tEndNs - window.tStartNs;
    const bins = agent
      ? AGENT_BINS
      : Math.min(MAX_BINS, Math.max(1, Math.ceil((columns * loaded) / span)));
    const part = {
      captureId,
      agent,
      window,
      bins,
      everySample: !agent && bins > loaded / sampleNs,
    };
    cancel();
    wanted = part;
    timer = setTimeout(() => void load(part, sampleNs), DETAIL_DELAY_MS);
  }

  // Only a change of the request counts, not what `update` reads and writes on the way.
  createEffect(on(request, update));
  onCleanup(cancel);

  return {
    /** Connects the plot; it gets the current picture at once. */
    attach(next: DetailSink): void {
      sink = next;
      next(shown?.frame ?? null);
    },
    /** The last try to load the detail failed; the coarser picture stays. */
    error,
  };
}
