import { createEffect, createSignal, on, onCleanup } from "solid-js";
import type { AppState } from "../state/index";
import type { ClientError, PlotFrame, TimeWindow } from "../types/index";
import { sameWindow } from "../ui-kit/plot/index";
import { type CaptureDetails, type FrameShape, widenToSamples } from "./picture";
import type { AgentMark } from "./plot_view_state";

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

/**
 * The window to ask for, so that the daemon takes the same samples as for the agent. An event tells
 * the times of the first and last sample in whole ns, and the daemon takes every sample that a
 * window touches: a time rounded outwards would bring one more.
 */
export function sameSamples(
  window: TimeWindow,
  metadata: Pick<CaptureDetails["metadata"], "t_start_ns" | "t_end_ns" | "sample_interval_ns">,
): { tStartNs: number; tEndNs: number } {
  const { t_start_ns: origin, t_end_ns: end, sample_interval_ns: step } = metadata;
  const first = Math.round((window.tStartNs - origin) / step);
  const last = Math.round((window.tEndNs - origin) / step);
  // An agent gets a single sample only at the edges of the capture; there the daemon cuts off.
  if (first === last) {
    return first <= 0
      ? { tStartNs: origin - 1, tEndNs: origin }
      : { tStartNs: end, tEndNs: end + 1 };
  }
  let from = Math.ceil(first * step);
  if (Math.floor(from / step) < first) from += 1;
  let to = Math.floor(last * step);
  if (Math.ceil(to / step) > last) to -= 1;
  return from < to ? { tStartNs: origin + from, tEndNs: origin + to } : window;
}

/** What the page wants to see. */
interface DetailRequest {
  /** The capture on screen; null in the live view and while it loads. */
  readonly capture: CaptureDetails | null;
  /** Null: the whole capture. */
  readonly view: TimeWindow | null;
  /** Load what an AI agent would get for the view, instead of all the detail that fits. */
  readonly agent: boolean;
  /** The marked inspection: with `agent`, load exactly what it got, wherever the view is. */
  readonly inspection: AgentMark | null;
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
  readonly inspection: AgentMark | null;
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
  let lastInspection: AgentMark | null = null;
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

  async function load(part: Part, metadata: CaptureDetails["metadata"]): Promise<void> {
    const sampleNs = metadata.sample_interval_ns;
    const window = part.inspection === null ? part.window : sameSamples(part.window, metadata);
    const result = await app.captures.loadEnvelope({
      captureId: part.captureId,
      slot: SLOT,
      tStartNs: window.tStartNs,
      tEndNs: window.tEndNs,
      bins: part.bins,
      channels: part.inspection?.steps?.channels,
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
    const { binCount, tStartNs, tEndNs } = result.value.frame;
    // An inspection asks for the number it got, which may be one per sample.
    const everySample =
      binCount < part.bins ||
      (part.inspection !== null && binCount > (tEndNs - tStartNs) / sampleNs + 0.5);
    const widened = everySample ? widenToSamples(result.value.frame, sampleNs) : result.value.frame;
    // Nothing of the whole capture may be seen around what an inspection got.
    const frame = part.inspection === null ? widened : { ...widened, standsAlone: true };
    setError(null);
    // Bins of an agent are asked for again when the window changes, not when it was snapped.
    show({ ...part, everySample, window: part.agent ? part.window : frame, frame });
  }

  function update(next: DetailRequest): void {
    const { capture, view, agent, inspection, columns, whole, online } = next;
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
    if (agent !== lastAgent || inspection !== lastInspection) {
      lastAgent = agent;
      lastInspection = inspection;
      cancel();
      setError(null);
    }
    // Bars of an agent say nothing about the detailed picture, and those of an inspection that is
    // no longer marked would leave the rest of the plot empty.
    if ((!agent && shown?.agent) || (shown?.inspection && shown.inspection !== inspection)) {
      show(null);
    }

    const enough = (part: Part): boolean => {
      if (part.captureId !== captureId || part.agent !== agent) return false;
      if (part.inspection !== inspection) return false;
      // An agent sees exactly its window: the marked one, or else the one on screen.
      if (agent) return inspection !== null || sameWindow(part.window, visible);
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
    const window = inspection ?? {
      tStartNs: Math.max(start, visible.tStartNs - margin),
      tEndNs: Math.min(end, visible.tEndNs + margin),
    };
    const loaded = window.tEndNs - window.tStartNs;
    const fitting = Math.min(MAX_BINS, Math.max(1, Math.ceil((columns * loaded) / span)));
    const bins = inspection?.steps?.bins ?? (agent ? AGENT_BINS : fitting);
    const part = {
      captureId,
      agent,
      inspection,
      window: { tStartNs: window.tStartNs, tEndNs: window.tEndNs },
      bins,
      everySample: !agent && bins > loaded / sampleNs,
    };
    cancel();
    wanted = part;
    timer = setTimeout(() => void load(part, capture.metadata), DETAIL_DELAY_MS);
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
