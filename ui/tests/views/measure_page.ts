import { captureResponse, type openPage, serveCapture, settle, text } from "./app_page";

/** The measurements of a real daemon, and ways to use the Measure tab by its words. */

const channels = { type: "string", enum: ["A", "B", "C", "D"] };
const plugin = (id: string, properties: Record<string, unknown>, extra = {}) => ({
  id,
  kind: "measurement",
  enabled: true,
  compiled: true,
  version: "0.1.0",
  description: id,
  params_schema: { type: "object", additionalProperties: false, properties, ...extra },
});

export const PLUGINS = [
  plugin("basic_voltage", { channel: { ...channels, default: "A" } }),
  plugin("timing_edges", {
    channel: { ...channels, default: "A" },
    reference_channel: channels,
    threshold_v: { type: "number" },
    hysteresis_v: { type: "number", minimum: 0 },
    low_pct: { type: "number", exclusiveMinimum: 0, exclusiveMaximum: 100, default: 10 },
  }),
  plugin("gpio_events", {
    source: { type: "string", enum: ["digital", "analog"], default: "digital" },
    pins: { type: "array", items: { type: "integer", minimum: 0, maximum: 15 } },
    channel: channels,
    v_low: { type: "number" },
    v_high: { type: "number" },
    max_rle_events: { type: "integer", minimum: 1, maximum: 100000, default: 1024 },
  }),
  plugin(
    "my_plugin",
    {
      channel: channels,
      invert: { type: "boolean" },
      gain: { type: "integer", minimum: 1, maximum: 8 },
      mystery: { type: "object" },
      words: { type: "array", items: { type: "string" } },
    },
    { required: ["channel"] },
  ),
];

export const answer = (measurements: Record<string, unknown>, warnings: string[] = []) => ({
  body: {
    capture_id: "cap-1",
    plugin: "basic_voltage",
    kind: "measurement",
    duration_us: 5,
    measurements,
    warnings,
  },
});

export const VOLTS = {
  channel: "A",
  sample_count: 100,
  v_min: -1,
  v_max: 1.5,
  v_pp: 2.5,
  v_mean: 0.25,
  v_rms: 0.7,
  v_ac_rms: 0.6,
  clipped: false,
  clipped_samples: 0,
};

type Prepare = NonNullable<NonNullable<Parameters<typeof openPage>[0]>["prepare"]>;

export const withMeasurements =
  (ids: readonly string[] = ["cap-1"], extra?: Prepare): Prepare =>
  (page) => {
    for (const id of ids) serveCapture(page, id);
    page.daemon.routes["GET /api/v1/capabilities"] = () => ({
      body: { ...baseCapabilities, plugins: PLUGINS },
    });
    page.daemon.routes["POST /api/v1/analyze"] = () => answer(VOLTS);
    extra?.(page);
  };

/** A capture with analog channels B and C only. */
export const serveOtherChannels: Prepare = (page) => {
  const scales = ["B", "C"].map((channel) => ({
    ...captureResponse("cap-2").metadata.analog_scales[0],
    channel,
  }));
  const response = captureResponse("cap-2");
  page.daemon.routes["GET /api/v1/captures/cap-2"] = () => ({
    body: {
      ...response,
      metadata: { ...response.metadata, analog_scales: scales, enabled_digital_ports: [] },
      in_ram: true,
      temporary: false,
    },
  });
};

const baseCapabilities = {
  analog_channels: ["A", "B", "C", "D"],
  digital_ports: [],
  voltage_ranges_mv: [2000],
  probe_attenuations: [1, 10],
  couplings: ["DC"],
  trigger_sources: ["A"],
  trigger_modes: ["auto"],
  trigger_directions: ["rising"],
  flexres_resolutions_bits: [12],
  max_sample_rate_hz: 1e9,
  max_samples_per_capture: 1000,
  digital_logic_threshold_min_v: -5,
  digital_logic_threshold_max_v: 5,
};

const all = <T extends Element>(selector: string): T[] => [
  ...document.querySelectorAll<T>(selector),
];
const labelled = (label: string): HTMLElement => {
  const found = all<HTMLLabelElement>("label").find(
    (candidate) => candidate.textContent?.trim() === label,
  );
  const control = found?.control ?? found?.querySelector("input");
  if (!control) throw new Error(`no field "${label}" in ${text('[role="tabpanel"]')}`);
  return control as HTMLElement;
};

export const hasField = (label: string): boolean =>
  all("label").some((candidate) => candidate.textContent?.trim() === label);

export const input = (label: string): HTMLInputElement => labelled(label) as HTMLInputElement;
export const select = (label: string): HTMLSelectElement => labelled(label) as HTMLSelectElement;

export async function type(label: string, value: string): Promise<void> {
  const field = input(label);
  field.focus();
  field.value = value;
  field.dispatchEvent(new InputEvent("input", { bubbles: true }));
  await settle();
}

export async function choose(label: string, value: string): Promise<void> {
  const field = select(label);
  field.value = value;
  field.dispatchEvent(new Event("change", { bubbles: true }));
  await settle();
}

export async function check(label: string): Promise<void> {
  input(label).click();
  await settle();
}

/** A plugin radio reads "Name id". */
export async function measurement(id: string): Promise<void> {
  const label = all<HTMLLabelElement>("label").find((candidate) =>
    candidate.textContent?.endsWith(id),
  );
  if (label === undefined) throw new Error(`no measurement ${id}`);
  label.click();
  await settle();
}

export async function tab(name: string): Promise<void> {
  all<HTMLElement>('[role="tab"]')
    .find((candidate) => candidate.textContent === name)
    ?.click();
  await settle();
}

export const runButton = (): HTMLButtonElement => {
  const found = document.querySelector<HTMLButtonElement>('[data-testid="measure-run"]');
  if (found === null) throw new Error(`no Measure button in ${text('[role="tabpanel"]')}`);
  return found;
};

export const result = (): string => text('[data-testid="measure-result"]');
export const outdated = (): boolean =>
  document.querySelector('[data-testid="measure-result"][data-outdated]') !== null;
