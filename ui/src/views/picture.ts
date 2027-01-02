import {
  type Accessor,
  batch,
  createEffect,
  createMemo,
  createSignal,
  on,
  onCleanup,
  untrack,
} from "solid-js";
import type { AppState } from "../state/index";
import type { ApiWire, ClientError, PlotFrame, TimeWindow } from "../types/index";
import type { ViewPhase } from "../ui-kit/index";
import {
  type SignalSetup,
  sameSetup,
  setupFromConfig,
  setupFromFrame,
  setupFromMetadata,
} from "./lanes";
import { type ChannelReading, readChannels } from "./readings_data";

/** Where the picture comes from. */
export type PictureSource =
  /** With a `reason`: Stop came before the first live picture. */
  | { readonly kind: "none"; readonly reason: ClientError | null }
  | { readonly kind: "live" }
  /** Stop was pressed and its capture is on the way: the last frame stays. */
  | { readonly kind: "stopping" }
  /** Stop could not take a capture: the last frame stays. */
  | { readonly kind: "frozen"; readonly reason: ClientError }
  | { readonly kind: "capture"; readonly captureId: string };

export type CaptureDetails = ApiWire.CaptureMetadataResponse;
export type FrameSink = (frame: PlotFrame | null) => void;

/** What the frame on screen covers. It changes rarely, also in the live view. */
export interface FrameShape extends TimeWindow {
  readonly binCount: number;
}

const READINGS_INTERVAL_MS = 250;

/**
 * For an envelope with one bin per sample. Its times are those of the first and last sample, but
 * each bin is as wide as one sample: widened so, every sample lies in the middle of its bin.
 */
export function widenToSamples(frame: PlotFrame, sampleNs: number): PlotFrame {
  const half = sampleNs / 2;
  return { ...frame, tStartNs: frame.tStartNs - half, tEndNs: frame.tEndNs + half };
}

/**
 * Feeds the plot. Frames go straight to the sink and never through a signal; signals only hold
 * what changes rarely.
 */
export function createPicture(app: AppState, source: Accessor<PictureSource>) {
  let sink: FrameSink = () => {};
  let frame: PlotFrame | null = null;
  const [shape, setShape] = createSignal<FrameShape | null>(null, {
    equals: (a, b) =>
      a?.tStartNs === b?.tStartNs && a?.tEndNs === b?.tEndNs && a?.binCount === b?.binCount,
  });
  const [details, setDetails] = createSignal<CaptureDetails | null>(null);
  const [error, setError] = createSignal<ClientError | null>(null);
  const [readings, setReadings] = createSignal<readonly ChannelReading[]>([]);

  const captureId = createMemo((): string | null => {
    const current = source();
    return current.kind === "capture" ? current.captureId : null;
  });
  const kind = createMemo(() => source().kind);

  /**
   * What the picture on screen was taken with. It may be older than the settings: the trigger has
   * not happened since they changed, or the frame was still on its way.
   */
  const [shownSetup, setShownSetup] = createSignal<SignalSetup | null>(null, {
    equals: sameSetup,
  });
  const setup = createMemo((): SignalSetup | null => {
    const shown = shownSetup();
    if (shown !== null) {
      return shown;
    }
    const active = app.device.config();
    return active === null ? null : setupFromConfig(active.config);
  });

  let seen = false;
  /** Shows a live frame, which says itself what it was taken with, or a capture. */
  function show(next: PlotFrame | null, capture: CaptureDetails | null = null): void {
    seen ||= next !== null;
    frame = next;
    // Before the plot gets the frame, so that the lanes are right when it draws.
    batch(() => {
      setDetails(capture);
      if (capture !== null) setShownSetup(setupFromMetadata(capture.metadata));
      else setShownSetup(next === null ? null : setupFromFrame(next));
      setShape(
        next === null
          ? null
          : { tStartNs: next.tStartNs, tEndNs: next.tEndNs, binCount: next.binCount },
      );
    });
    sink(next);
  }

  let read: PlotFrame | null = null;
  function updateReadings(): void {
    const current = setup();
    read = frame;
    setReadings(current === null ? [] : readChannels(current, frame));
  }

  async function load(id: string): Promise<void> {
    setError(null);
    const [envelope, metadata] = await Promise.all([
      app.captures.loadEnvelope({ captureId: id }),
      app.captures.loadMetadata(id),
    ]);
    if (captureId() !== id) {
      return;
    }
    const failed = envelope.ok ? (metadata.ok ? null : metadata.error) : envelope.error;
    if (failed !== null) {
      if (failed.kind !== "aborted") {
        setError(failed);
      }
      return;
    }
    if (envelope.ok && metadata.ok) {
      const { num_samples: samples, sample_interval_ns: sampleNs } = metadata.value.metadata;
      const { frame } = envelope.value;
      show(frame.binCount < samples ? frame : widenToSamples(frame, sampleNs), metadata.value);
      updateReadings();
    }
  }

  createEffect(
    on(kind, (current) => {
      setError(null);
      if (current !== "capture") {
        setDetails(null);
      }
      if (current === "live") {
        // `subscribe` hands out the last frame at once, so the picture is never blank.
        onCleanup(app.live.frames.subscribe((next) => show(next)));
        updateReadings();
        const timer = setInterval(() => {
          if (frame !== read) {
            updateReadings();
          }
        }, READINGS_INTERVAL_MS);
        onCleanup(() => clearInterval(timer));
      } else if (current === "none" || current === "frozen") {
        show(current === "none" ? null : app.live.frames.latest());
        updateReadings();
      }
    }),
  );

  // Loads again after signing in or reconnecting, unless the capture is already on screen.
  const online = createMemo(() => app.connection.state().phase === "live");
  createEffect(
    on([captureId, online], ([id, isOnline], previous) => {
      const shown = untrack(details)?.capture_id;
      if (previous?.[0] !== id) {
        setError(null);
        // Nothing of one capture may stay under the name of another.
        if (id !== null && shown !== undefined && shown !== id) {
          show(null);
        }
      }
      if (id !== null && isOnline && untrack(details)?.capture_id !== id) {
        void load(id);
      }
    }),
  );
  createEffect(on(setup, updateReadings, { defer: true }));
  onCleanup(() => app.captures.cancelEnvelope());

  return {
    /** Connects the plot; it gets the current frame at once. */
    attach(next: FrameSink): void {
      sink = next;
      next(frame);
    },
    setup,
    shape,
    readings,
    /** True once this page has shown a picture. */
    seen: (): boolean => seen,
    /** Details of the capture on screen; null in the live view. */
    details,
    error,
    phase(): ViewPhase {
      if (error() !== null) return "error";
      if (kind() === "none") return "empty";
      return shape() !== null && setup() !== null ? "data" : "loading";
    },
    retry(): void {
      const id = captureId();
      if (id !== null) {
        void load(id);
      }
    },
  };
}

export type Picture = ReturnType<typeof createPicture>;
