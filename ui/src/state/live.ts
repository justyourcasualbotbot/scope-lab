import { createSignal } from "solid-js";
import { clientError } from "../client/index";
import type { ApiWire, ClientError, PlotFrame } from "../types/index";
import type { CaptureControl } from "./capture_control";
import type { FrameMailbox } from "./frame_mailbox";
import type { LeaseView } from "./lease";

export interface LiveState {
  readonly mode: "running" | "stopping" | "stopped";
  /** The capture that Stop took, which can be zoomed and measured. */
  readonly captureId: string | null;
  /** Why Stop only froze the last frame. */
  readonly reason: ClientError | null;
  /** With a `reason`: whether a live picture came since Run, which then stays on screen. */
  readonly pictured: boolean;
}

export type StopOutcome =
  | { readonly kind: "captured"; readonly captureId: string }
  | { readonly kind: "frozen"; readonly reason: ClientError }
  /** Nothing to do, or Run was pressed again meanwhile. */
  | { readonly kind: "superseded" };

/** Which rows a plot needs. Changes rarely, unlike the frames. */
export interface FrameLayout {
  readonly analog: readonly {
    readonly channel: ApiWire.AnalogChannelId;
    readonly probeAttenuation: ApiWire.ProbeAttenuation;
  }[];
  readonly digitalMask: number;
}

const STOPPED: LiveState = { mode: "stopped", captureId: null, reason: null, pictured: false };

/** Compares without building anything, because this runs for every frame. */
function hasLayout(layout: FrameLayout | null, frame: PlotFrame): boolean {
  const { analog, digital } = frame;
  if (
    layout === null ||
    layout.digitalMask !== (digital?.mask ?? 0) ||
    layout.analog.length !== analog.length
  ) {
    return false;
  }
  for (let index = 0; index < analog.length; index += 1) {
    const row = layout.analog[index];
    const trace = analog[index];
    if (row?.channel !== trace?.channel || row?.probeAttenuation !== trace?.probeAttenuation) {
      return false;
    }
  }
  return true;
}

export function createLiveControl(options: {
  readonly mailbox: FrameMailbox;
  readonly capture: CaptureControl;
  readonly setPreview: (enabled: boolean) => void;
  readonly lease: () => LeaseView;
  readonly online: () => boolean;
  /** The preview stands still because the trigger does not happen. */
  readonly awaitsTrigger: () => boolean;
}) {
  const { mailbox, capture } = options;
  const [state, setState] = createSignal<LiveState>(STOPPED);
  const [layout, setLayout] = createSignal<FrameLayout | null>(null);
  let generation = 0;
  /** A picture came since Run. */
  let pictured = false;

  function onFrame(frame: PlotFrame): void {
    // Frames still on the way after Stop must not move the frozen picture.
    if (state().mode !== "running") {
      return;
    }
    pictured = true;
    if (!hasLayout(layout(), frame)) {
      setLayout({
        analog: frame.analog.map(({ channel, probeAttenuation }) => ({
          channel,
          probeAttenuation,
        })),
        digitalMask: frame.digital?.mask ?? 0,
      });
    }
    mailbox.publish(frame);
  }

  function freeze(reason: ClientError): StopOutcome {
    setState({ mode: "stopped", captureId: null, reason, pictured });
    return { kind: "frozen", reason };
  }

  return {
    state,
    layout,
    onFrame,
    /** Ends the preview without a capture, for example when another picture is opened. */
    pause(): void {
      const { mode } = state();
      if (mode === "stopped") {
        return;
      }
      if (mode === "running") {
        options.setPreview(false);
      } else {
        // The capture that Stop asked for is not wanted any more.
        generation += 1;
        capture.dropBackground();
      }
      setState(STOPPED);
    },
    run(): void {
      generation += 1;
      // Of a Stop before, and a Single that waits for its end: the last press counts.
      capture.dropBackground();
      pictured = false;
      setState({ ...STOPPED, mode: "running" });
      options.setPreview(true);
    },
    /** The user takes another capture while the one of Stop is on the way, which then ends. */
    supersedeStop(): void {
      if (state().mode === "stopping") {
        generation += 1;
        const reason = clientError("aborted", "Superseded", "Another capture was taken.");
        setState({ ...STOPPED, reason: pictured ? reason : null, pictured });
      }
    },
    /** Blueprint §1: unsubscribe, then one capture that is not saved. */
    async stop(): Promise<StopOutcome> {
      if (state().mode !== "running") {
        return { kind: "superseded" };
      }
      generation += 1;
      const current = generation;
      // Before the preview ends, which forgets it.
      const awaitsTrigger = options.awaitsTrigger();
      options.setPreview(false);
      setState({ ...STOPPED, mode: "stopping" });
      if (!options.online()) {
        return freeze(
          clientError("network", "NetworkError", "Not connected.", { severity: "degraded" }),
        );
      }
      if (options.lease().owner === "other") {
        return freeze(clientError("api", "ManualLockActive", "Someone else holds Manual control."));
      }
      // A capture would wait for the same trigger.
      if (awaitsTrigger) {
        return freeze(clientError("api", "CaptureTimeout", "The trigger did not happen."));
      }
      const result = await capture.take({ persist: false, timeoutMs: null, background: true });
      if (current !== generation) {
        return { kind: "superseded" };
      }
      if (!result.ok) {
        return freeze(result.error);
      }
      const captureId = result.value.capture_id;
      setState({ ...STOPPED, captureId });
      return { kind: "captured", captureId };
    },
  };
}
