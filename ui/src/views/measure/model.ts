import { createEffect, createMemo, createSignal, on, onCleanup } from "solid-js";
import type { AppState } from "../../state/index";
import type { ApiWire, ClientError } from "../../types/index";
import type { Cursors } from "../cursors";
import { createNumber, type NumberBinding } from "../number_text";
import type { Picture } from "../picture";
import { KNOWN_PLUGINS, own, paramLabel, pluginName } from "./plugins";
import { CHANNELS, isChannelField, type ParamField, type ParamValue, parseSchema } from "./schema";

export type MeasureRange = "whole" | "cursors";

export interface MeasurePlugin {
  readonly id: string;
  readonly name: string;
  readonly fields: readonly ParamField[];
}

export interface Window {
  readonly tStartNs: number;
  readonly tEndNs: number;
}

/** What one press of Measure asked for. */
export interface Request {
  readonly captureId: string;
  readonly plugin: string;
  readonly params: Readonly<Record<string, ParamValue>>;
  /** Null: the whole capture. */
  readonly window: Window | null;
  /** When the capture was taken. */
  readonly capturedAtNs: number;
}

export interface Result {
  readonly request: Request;
  readonly response: ApiWire.AnalyzeResponse;
}

/** Cancel appears after this time, so that the second press of a double click does not cancel. */
const SLOW_MS = 500;

export const NEEDS_CAPTURE = "Measuring needs a capture. Press Single or Stop.";
const CURSORS_OFF = "Switch the time cursors T1 T2 on first.";

/** Inputs, the running request, and the last result. It outlives the tab. */
export function createMeasure(options: {
  readonly app: AppState;
  readonly picture: Picture;
  readonly cursors: Cursors;
}) {
  const { app, picture, cursors } = options;
  const [chosen, choose] = createSignal<string | null>(null);
  const [range, setRange] = createSignal<MeasureRange>("whole");
  const [moreOpen, setMoreOpen] = createSignal(false);
  const [result, setResult] = createSignal<Result | null>(null);
  const [failure, setFailure] = createSignal<{ request: Request; error: ClientError } | null>(null);
  const [running, setRunning] = createSignal<AbortController | null>(null);
  const [slow, setSlow] = createSignal(false);

  const plugins = createMemo((): readonly MeasurePlugin[] | null => {
    const capabilities = app.device.capabilities();
    if (capabilities === null) return null;
    return (capabilities.plugins ?? [])
      .filter((plugin) => plugin.kind === "measurement" && plugin.enabled && plugin.compiled)
      .map(({ id, params_schema }) => ({
        id,
        name: pluginName(id),
        fields: parseSchema(params_schema),
      }));
  });
  const plugin = createMemo((): MeasurePlugin | null => {
    const all = plugins() ?? [];
    return all.find((candidate) => candidate.id === chosen()) ?? all[0] ?? null;
  });

  // What the user set, by plugin and input.
  const values = new Map<string, ReturnType<typeof createSignal<ParamValue | null>>>();
  const numbers = new Map<string, NumberBinding>();
  const key = (id: string, name: string): string => `${id}\n${name}`;
  function signalFor(id: string, name: string) {
    let found = values.get(key(id, name));
    if (found === undefined) {
      found = createSignal<ParamValue | null>(null);
      values.set(key(id, name), found);
    }
    return found;
  }
  const userValue = (id: string, name: string): ParamValue | null => signalFor(id, name)[0]();
  const setValue = (id: string, name: string, value: ParamValue | null): void => {
    signalFor(id, name)[1](() => value);
  };
  function number(id: string, param: ParamField & { kind: "number" }): NumberBinding {
    let found = numbers.get(key(id, param.name));
    if (found === undefined) {
      found = createNumber({
        rule: param.rule,
        value: () => userValue(id, param.name) as number | null,
        set: (value) => setValue(id, param.name, value),
      });
      numbers.set(key(id, param.name), found);
    }
    return found;
  }

  const metadata = () => picture.details()?.metadata;
  /** Analog channels and digital pins that the capture on screen has. */
  const channels = createMemo((): readonly string[] => {
    const scales = metadata()?.analog_scales ?? [];
    return CHANNELS.filter((channel) => scales.some((scale) => scale.channel === channel));
  });
  const pins = createMemo((): readonly number[] => {
    const ports = metadata()?.enabled_digital_ports ?? [];
    return (["PORT0", "PORT1"] as const).flatMap((port, index) =>
      ports.includes(port) ? Array.from({ length: 8 }, (_, pin) => index * 8 + pin) : [],
    );
  });

  /** The value of an input as the plugin will see it, to decide which inputs it takes. */
  function effective(current: MeasurePlugin, name: string): ParamValue | null {
    const param = current.fields.find((candidate) => candidate.name === name);
    return userValue(current.id, name) ?? param?.fallback ?? null;
  }
  const takes = (current: MeasurePlugin, name: string): boolean =>
    own(KNOWN_PLUGINS, current.id)?.takes?.(name, (other) => effective(current, other)) ?? true;
  const first = (current: MeasurePlugin): readonly string[] =>
    own(KNOWN_PLUGINS, current.id)?.first ?? ["channel"];

  const isMainChannel = (param: ParamField): boolean =>
    param.name === "channel" && isChannelField(param);

  /** The channels of the capture that an input can take. */
  const choices = (param: ParamField): string[] =>
    param.kind === "enum" ? channels().filter((channel) => param.options.includes(channel)) : [];

  /** The channel that the form shows: the chosen one, else the default, else the first. */
  function channelFor(current: MeasurePlugin, param: ParamField): string | null {
    const offered = choices(param);
    const wanted = [userValue(current.id, param.name), param.fallback].find((value) =>
      offered.includes(value as string),
    );
    return (wanted as string | undefined) ?? offered[0] ?? null;
  }

  /** What would be sent for one input; null: nothing. */
  function sent(current: MeasurePlugin, param: ParamField): ParamValue | null {
    if (!takes(current, param.name)) return null;
    // What the form shows is what is measured, also where the plugin would have a default.
    if (isMainChannel(param)) return channelFor(current, param);
    // A required input takes its default, which the form shows as chosen.
    const value = userValue(current.id, param.name) ?? (param.required ? param.fallback : null);
    if (value === null) return null;
    // Choices made for another capture, which this one does not have.
    if (param.kind === "pins") {
      const kept = (value as readonly number[]).filter((pin) => pins().includes(pin));
      return kept.length > 0 ? kept : null;
    }
    return isChannelField(param) && !channels().includes(value as string) ? null : value;
  }

  const params = (current: MeasurePlugin): Record<string, ParamValue> =>
    Object.fromEntries(
      current.fields.flatMap((param) => {
        const value = sent(current, param);
        return value === null ? [] : [[param.name, value]];
      }),
    );

  /** `off`: the range needs cursors that are off. */
  function windowNow(): Window | null | "off" {
    if (range() === "whole") return null;
    const time = cursors.time();
    if (time === null) return "off";
    // As the request is written, so that only a real change marks a result as old.
    return {
      tStartNs: Math.floor(Math.min(time.t1Ns, time.t2Ns)),
      tEndNs: Math.ceil(Math.max(time.t1Ns, time.t2Ns)),
    };
  }

  const identity = (
    captureId: string | undefined,
    id: string | undefined,
    values: unknown,
    window: unknown,
  ): string => JSON.stringify([captureId, id, values, window]);
  const present = createMemo((): string => {
    const current = plugin();
    return identity(
      picture.details()?.capture_id,
      current?.id,
      current === null ? null : params(current),
      windowNow(),
    );
  });
  const outdated = createMemo((): boolean => {
    const last = result();
    if (last === null) return false;
    const { captureId, plugin: id, params: values, window } = last.request;
    return identity(captureId, id, values, window) !== present();
  });

  /** Why `current` cannot run now; null if it can. */
  function blockedFor(current: MeasurePlugin | null): string | null {
    if (app.connection.state().phase !== "live") return "Not connected.";
    if (metadata() === undefined) return NEEDS_CAPTURE;
    if (current === null) return "No measurement is installed.";
    const window = windowNow();
    if (window === "off") return CURSORS_OFF;
    const time = cursors.time();
    if (window !== null && time !== null && time.t1Ns === time.t2Ns) {
      return "T1 and T2 are at the same time.";
    }
    for (const param of current.fields) {
      if (!takes(current, param.name)) continue;
      const label = paramLabel(param.name);
      // An optional input that the capture cannot serve is left out, except where we know the plugin.
      const needed = param.required || own(KNOWN_PLUGINS, current.id) !== undefined;
      if (needed && isMainChannel(param) && choices(param).length === 0) {
        return channels().length === 0
          ? "This capture has no analog channel."
          : "This capture has none of the channels it can measure.";
      }
      if (needed && param.kind === "pins" && pins().length === 0) {
        return "This capture has no digital pins.";
      }
      if (param.kind === "number" && number(current.id, param).refused() !== null) {
        return `Correct “${label}”${first(current).includes(param.name) ? "" : " under More options"}.`;
      }
      if (param.required && sent(current, param) === null) {
        return `Set “${label}” first.`;
      }
    }
    // The schema cannot say that the analog source of the edges needs both thresholds.
    if (current.id === "gpio_events" && effective(current, "source") === "analog") {
      const low = userValue(current.id, "v_low");
      const high = userValue(current.id, "v_high");
      if (low === null || high === null) return "Enter the lower and the upper threshold.";
      if (low >= high) return "The lower threshold must be below the upper one.";
    }
    return null;
  }
  const blocked = createMemo(() => blockedFor(plugin()));

  /** Set for a moment after Cancel, so that a double press does not start the next one. */
  let cancelled: ReturnType<typeof setTimeout> | undefined;
  function cancel(): void {
    running()?.abort();
    setRunning(null);
    clearTimeout(cancelled);
    cancelled = setTimeout(() => {
      cancelled = undefined;
    }, SLOW_MS);
  }
  onCleanup(() => {
    cancel();
    clearTimeout(cancelled);
  });
  /** A result that has not been brought into view yet. */
  let unseen = false;

  async function run(): Promise<void> {
    const current = plugin();
    const details = picture.details();
    const window = windowNow();
    if (running() !== null || cancelled !== undefined || blocked() !== null) return;
    if (current === null || details === null || window === "off") return;
    const request: Request = {
      captureId: details.capture_id,
      plugin: current.id,
      params: params(current),
      window,
      capturedAtNs: details.metadata.captured_at_ns,
    };
    const controller = new AbortController();
    setFailure(null);
    setSlow(false);
    setRunning(controller);
    const timer = setTimeout(() => setSlow(true), SLOW_MS);
    const response = await app.captures.analyze(
      {
        captureId: request.captureId,
        plugin: request.plugin,
        params: request.params,
        ...(window === null ? {} : window),
      },
      controller.signal,
    );
    clearTimeout(timer);
    // Cancelled: whatever came back is not wanted.
    if (controller.signal.aborted) return;
    setRunning(null);
    if (response.ok) {
      unseen = true;
      setResult({ request, response: response.value });
    } else if (response.error.kind !== "aborted") {
      setFailure({ request, error: response.error });
    }
  }

  // A problem belongs to the inputs that caused it.
  createEffect(on(present, () => setFailure(null), { defer: true }));

  return {
    /** Null while the daemon has not said what it has. */
    plugins,
    plugin,
    choose,
    range,
    setRange,
    moreOpen,
    setMoreOpen,
    channels,
    pins,
    channelFor,
    userValue,
    setValue,
    number,
    takes,
    first,
    isMainChannel,
    blocked,
    blockedFor,
    run,
    cancel,
    running: (): boolean => running() !== null,
    cancellable: createMemo((): boolean => running() !== null && slow()),
    result,
    /** True once for each new result. */
    takeUnseen(): boolean {
      const was = unseen;
      unseen = false;
      return was;
    },
    outdated,
    failure,
  };
}

export type Measure = ReturnType<typeof createMeasure>;
