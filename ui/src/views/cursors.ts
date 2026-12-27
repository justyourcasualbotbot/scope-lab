import { type Accessor, createEffect, createMemo, createSignal, on, untrack } from "solid-js";
import type { TimeWindow } from "../types/index";
import type {
  AnalogChannelId,
  AnalogLane,
  CursorId,
  PlotCursors,
  VoltageCursors,
} from "../ui-kit/plot/index";

export interface CursorsOptions {
  /** The analog lanes on screen. */
  readonly lanes: Accessor<readonly AnalogLane[]>;
  /** The time that the whole picture covers; null without a picture. */
  readonly frame: Accessor<TimeWindow | null>;
  /** The time on screen. */
  readonly view: Accessor<TimeWindow | null>;
}

/** A third and two thirds of a range, so that a new pair is always in sight. */
function thirds(low: number, high: number): [number, number] {
  const third = (high - low) / 3;
  return [low + third, high - third];
}

const inside = (value: number, low: number, high: number): boolean => value >= low && value <= high;

/** T1 and T2, and V1 and V2 of one analog channel. They keep their place while zooming. */
export function createCursors(options: CursorsOptions) {
  const [timeOn, setTimeOn] = createSignal(false);
  const [voltageOn, setVoltageOn] = createSignal(false);
  const [time, setTime] = createSignal<PlotCursors | null>(null);
  const [voltage, setVoltage] = createSignal<VoltageCursors | null>(null);

  function placeTime(): void {
    const window = options.view() ?? options.frame();
    if (window !== null) {
      const [t1Ns, t2Ns] = thirds(window.tStartNs, window.tEndNs);
      setTime({ t1Ns, t2Ns });
    }
  }

  /** Puts the pair on a channel, keeping the values that fit its range. */
  function placeVoltage(lane: AnalogLane, keep: VoltageCursors | null): void {
    const fits =
      keep !== null &&
      inside(keep.v1Volts, lane.minVolts, lane.maxVolts) &&
      inside(keep.v2Volts, lane.minVolts, lane.maxVolts);
    const [v1Volts, v2Volts] = fits
      ? [keep.v1Volts, keep.v2Volts]
      : thirds(lane.minVolts, lane.maxVolts);
    setVoltage({ channel: lane.channel, v1Volts, v2Volts });
  }

  /** The lane of the chosen channel, or else the first one. */
  function laneFor(channel: AnalogChannelId | undefined): AnalogLane | undefined {
    const lanes = options.lanes();
    return lanes.find((lane) => lane.channel === channel) ?? lanes[0];
  }

  // Another picture: cursors outside all of it come back into sight.
  createEffect(
    on(options.frame, (frame) => {
      const current = untrack(time);
      if (frame === null || !untrack(timeOn)) {
        return;
      }
      const { tStartNs, tEndNs } = frame;
      if (
        current === null ||
        !inside(current.t1Ns, tStartNs, tEndNs) ||
        !inside(current.t2Ns, tStartNs, tEndNs)
      ) {
        untrack(placeTime);
      }
    }),
  );

  // The channel or its range changed. Without any analog channel the pair waits. While the next
  // picture loads, the rows on screen are not yet its own: nothing is decided then.
  const hasFrame = createMemo(() => options.frame() !== null);
  createEffect(
    on([options.lanes, hasFrame], ([, pictured]) => {
      const current = voltage();
      const lane = laneFor(current?.channel);
      if (pictured && voltageOn() && lane !== undefined) {
        placeVoltage(lane, current);
      }
    }),
  );

  const channels = createMemo(() => options.lanes().map((lane) => lane.channel));
  /** What the plot draws: nothing while the pair is off or its channel is hidden. */
  const shownVoltage = createMemo((): VoltageCursors | null => {
    const current = voltage();
    return voltageOn() && current !== null && channels().includes(current.channel) ? current : null;
  });

  return {
    timeOn,
    voltageOn,
    time: createMemo(() => (timeOn() ? time() : null)),
    voltage: shownVoltage,
    /** The analog channels that V1 and V2 can be on. */
    channels,
    toggleTime(): void {
      if (!timeOn()) {
        setTime(null);
        placeTime();
      }
      setTimeOn(!timeOn());
    },
    toggleVoltage(): void {
      const lane = laneFor(voltage()?.channel);
      if (!voltageOn() && lane !== undefined) {
        placeVoltage(lane, null);
      }
      setVoltageOn(!voltageOn() && lane !== undefined);
    },
    selectChannel(channel: AnalogChannelId): void {
      const lane = laneFor(channel);
      if (lane !== undefined) {
        placeVoltage(lane, voltage());
      }
    },
    move(id: CursorId, value: number): void {
      if (id === "T1" || id === "T2") {
        const key = id === "T1" ? "t1Ns" : "t2Ns";
        setTime((current) => current && { ...current, [key]: value });
      } else {
        const key = id === "V1" ? "v1Volts" : "v2Volts";
        setVoltage((current) => current && { ...current, [key]: value });
      }
    },
  };
}

export type Cursors = ReturnType<typeof createCursors>;
