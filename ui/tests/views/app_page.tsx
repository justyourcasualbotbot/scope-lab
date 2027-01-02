import { readFileSync } from "node:fs";
import { render } from "solid-js/web";
import { vi } from "vitest";
import { AppShell } from "../../src/shell/app_shell";
import type { PlotFrame } from "../../src/types/index";
import type { OscilloscopePlotProps, PlotLanes, TriggerMarker } from "../../src/ui-kit/plot/index";
import { flush, harness, listItem, metadata } from "../contract/fakes";

/** The width of the stand-in's time axis. */
export const PLOT_COLUMNS = 1000;

/** What the stand-in for the canvas plot (see `plot_stub.tsx`) was given. */
export const plot = {
  mounts: 0,
  frames: [] as (PlotFrame | null)[],
  lanes: (): PlotLanes => ({ analog: [], digital: [] }),
  setGridStep: (_stepNs: number | null): void => {},
  /** The live props of the plot: reading one gives what the page passes now. */
  props: {} as OscilloscopePlotProps,
  detail: null as PlotFrame | null,
  /** The marker as the plot shows it: its own copy, not the prop. */
  marker: null as TriggerMarker | null,
  dragTrigger: (_levelVolts: number): void => {},
  get frame(): PlotFrame | null {
    return plot.frames.at(-1) ?? null;
  },
};

/** By path: the file URLs that `fixtureJson` uses do not work in the test DOM. */
const fixture = (name: string): Record<string, unknown> =>
  JSON.parse(readFileSync(`../tests/fixtures/wire/${name}`, "utf8"));

const channel = (id: string, enabled: boolean, probe = 1) => ({
  channel: id,
  enabled,
  coupling: "DC",
  range_mv: 2000,
  offset_v: 0,
  probe_attenuation: probe,
});

export const hardwareConfig = () => ({
  config_revision: 3,
  config: {
    resolution_bits: 12,
    sample_rate_hz: 1e6,
    num_samples: 100,
    pre_trigger_ratio: 0.1,
    channels: [channel("A", true, 10), channel("B", false)],
    digital_ports: [{ port: "PORT0", enabled: true, threshold_v: 1.5 }],
    trigger: {
      mode: "auto",
      source: "A",
      direction: "rising",
      threshold_v: 0,
      auto_trigger_ms: 100,
    },
  },
});

const scale = {
  channel: "A",
  volts_per_count: 0.001,
  offset_volts: 0,
  range_mv: 2000,
  probe_attenuation: 10,
  coupling: "DC",
  clip_low: -32000,
  clip_high: 32000,
};
const sample = (id: string) => ({ ...metadata(id), analog_scales: [scale] });

export const captureResponse = (id: string) => ({
  capture_id: id,
  deduplicated: false,
  config_revision: 3,
  metadata: sample(id),
  analog_stats: [],
  digital_summary: [],
  persisted: true,
});

/** Lets the daemon answer for a capture. Its envelope is recognisable by `binCount` 3. */
export function serveCapture(page: { daemon: ReturnType<typeof harness>["daemon"] }, id: string) {
  const { routes } = page.daemon;
  routes[`GET /api/v1/captures/${id}`] = () => ({
    body: { ...captureResponse(id), in_ram: true, temporary: false },
  });
  routes[`GET /api/v1/captures/${id}/envelope`] = () => ({
    body: {
      capture_id: id,
      t_start_ns: -10,
      t_end_ns: 90,
      bin_count: 3,
      sample_rate_hz: 1e6,
      analog: [{ channel: "A", scale, min_v: [0, 0, 0], max_v: [1, 1, 1] }],
    },
  });
}

/** The whole page on a scripted daemon. Needs fake timers. */
export async function openPage(
  options: {
    path?: string;
    size?: [number, number];
    prepare?: (page: ReturnType<typeof harness>) => void;
  } = {},
) {
  plot.mounts = 0;
  plot.frames = [];
  plot.detail = null;
  plot.marker = null;
  const page = harness();
  page.daemon.routes["GET /api/v1/status"] = () => ({ body: fixture("status.json") });
  page.daemon.routes["GET /api/v1/capabilities"] = () => ({ body: fixture("capabilities.json") });
  page.daemon.routes["GET /api/v1/config"] = () => ({ body: hardwareConfig() });
  page.daemon.routes["GET /api/v1/settings-profiles"] = () => ({
    body: {
      active: "Default",
      profiles: [{ name: "Default", built_in: true, config: hardwareConfig().config }],
    },
  });
  page.daemon.routes["GET /api/v1/captures"] = () => ({
    body: { captures: [listItem("cap-1", { num_samples: 100 })] },
  });
  options.prepare?.(page);
  setSize(...(options.size ?? [1600, 900]));
  window.history.replaceState(null, "", options.path ?? "/");
  document.body.innerHTML = '<div id="root"></div>';
  const root = document.getElementById("root") as HTMLElement;
  const dispose = render(() => <AppShell app={page.app} />, root);
  await flush();
  if (page.sockets.all.length > 0) {
    page.sockets.current.hello();
  }
  await settle();
  return { ...page, dispose };
}

export async function settle(): Promise<void> {
  for (let round = 0; round < 4; round += 1) {
    await flush();
  }
}

export const wait = (ms: number) => vi.advanceTimersByTimeAsync(ms);

export function setSize(width: number, height: number): void {
  Object.assign(window, { innerWidth: width, innerHeight: height });
  window.dispatchEvent(new Event("resize"));
}

export const text = (selector = "body"): string =>
  (document.querySelector(selector)?.textContent ?? "").replace(/\s+/g, " ");

export const status = (): string | null | undefined =>
  document.querySelector("header [role=status]")?.getAttribute("title");

function named(name: string, scope = "body"): HTMLButtonElement | undefined {
  return [...document.querySelectorAll<HTMLButtonElement>(`${scope} button`)].find(
    (candidate) => (candidate.getAttribute("aria-label") ?? candidate.textContent) === name,
  );
}

export const hasButton = (name: string, scope?: string): boolean =>
  named(name, scope) !== undefined;

export function button(name: string, scope?: string): HTMLButtonElement {
  const found = named(name, scope);
  if (found === undefined) {
    throw new Error(`no button "${name}" in ${text(scope)}`);
  }
  return found;
}

export async function press(name: string, scope?: string): Promise<void> {
  button(name, scope).click();
  await settle();
}
