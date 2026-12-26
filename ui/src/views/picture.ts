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
import type { ApiWire, ClientError, PlotFrame } from "../types/index";
import type { ViewPhase } from "../ui-kit/index";
import { type SignalSetup, setupFromConfig, setupFromMetadata } from "./lanes";
import { type ChannelReading, readChannels } from "./readings_data";

/** Where the picture comes from. */
export type PictureSource =
  | { readonly kind: "none" }
  | { readonly kind: "live" }
  /** Stop was pressed and its capture is on the way: the last frame stays. */
  | { readonly kind: "stopping" }
  /** Stop could not take a capture: the last frame stays. */
  | { readonly kind: "frozen"; readonly reason: ClientError }
  | { readonly kind: "capture"; readonly captureId: string };

export type CaptureDetails = ApiWire.CaptureMetadataResponse;
export type FrameSink = (frame: PlotFrame | null) => void;

const READINGS_INTERVAL_MS = 250;

/**
 * Feeds the plot. Frames go straight to the sink and never through a signal; signals only hold
 * what changes rarely.
 */
export function createPicture(app: AppState, source: Accessor<PictureSource>) {
  let sink: FrameSink = () => {};
  let frame: PlotFrame | null = null;
  const [hasFrame, setHasFrame] = createSignal(false);
  const [details, setDetails] = createSignal<CaptureDetails | null>(null);
  const [error, setError] = createSignal<ClientError | null>(null);
  const [readings, setReadings] = createSignal<readonly ChannelReading[]>([]);

  const captureId = createMemo((): string | null => {
    const current = source();
    return current.kind === "capture" ? current.captureId : null;
  });
  const kind = createMemo(() => source().kind);

  /** The settings of the last live picture. A picture that stands still must not follow later ones. */
  let liveSetup: SignalSetup | null = null;
  const setup = createMemo((): SignalSetup | null => {
    const capture = details();
    if (capture !== null) {
      return setupFromMetadata(capture.metadata);
    }
    const current = kind();
    if (liveSetup !== null && (current === "stopping" || current === "frozen")) {
      return liveSetup;
    }
    const active = app.device.config();
    const next = active === null ? null : setupFromConfig(active.config);
    if (current === "live") {
      liveSetup = next;
    }
    return next;
  });

  let seen = false;
  function show(next: PlotFrame | null): void {
    seen ||= next !== null;
    frame = next;
    sink(next);
    setHasFrame(next !== null);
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
      batch(() => {
        setDetails(metadata.value);
        show(envelope.value.frame);
      });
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
        onCleanup(app.live.frames.subscribe(show));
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
          batch(() => {
            setDetails(null);
            show(null);
          });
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
    readings,
    /** True once this page has shown a picture. */
    seen: (): boolean => seen,
    /** Details of the capture on screen; null in the live view. */
    details,
    error,
    phase(): ViewPhase {
      if (error() !== null) return "error";
      if (kind() === "none") return "empty";
      return hasFrame() && setup() !== null ? "data" : "loading";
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
