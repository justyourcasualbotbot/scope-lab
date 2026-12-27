import { readFileSync } from "node:fs";
import { afterEach, beforeEach, vi } from "vitest";
import { apiError, type Call } from "../contract/fakes";
import { hardwareConfig, openPage, plot, press, settle, text } from "./app_page";

/** The settings form on a scripted daemon. A test file that uses it mocks the plot. */

type Page = Awaited<ReturnType<typeof openPage>>;
export type Config = ReturnType<typeof hardwareConfig>["config"];

/** Set anew for each test by `useLab`. */
export const lab = {
  page: {} as Page,
  /** What the fake daemon has; a test changes it like another client would. */
  server: hardwareConfig(),
  /** The code with which the daemon refuses a configuration, or null. */
  refuse: (_config: Config): string | null => null,
};

export function useLab(): void {
  beforeEach(() => {
    vi.useFakeTimers();
    localStorage.clear();
    lab.server = hardwareConfig();
    lab.refuse = () => null;
  });
  afterEach(() => {
    lab.page.dispose();
    vi.useRealTimers();
  });
}

export const APPLY = "PUT /api/v1/config";

export const puts = (dry: boolean): Call[] =>
  lab.page.daemon.calls.filter(
    (call) =>
      call.method === "PUT" &&
      call.path === "/api/v1/config" &&
      (call.query.get("dry_run") === "true") === dry,
  );
export const applied = (): Config => puts(false).at(-1)?.body?.["config"] as Config;

export const fixture = (name: string): Record<string, unknown> =>
  JSON.parse(readFileSync(`../tests/fixtures/wire/${name}`, "utf8"));

export async function open(
  options: Parameters<typeof openPage>[0] = {},
  manual = true,
): Promise<void> {
  lab.page = await openPage({
    ...options,
    prepare(prepared) {
      const { routes } = prepared.daemon;
      routes["GET /api/v1/config"] = () => ({ body: structuredClone(lab.server) });
      routes[APPLY] = (call) => {
        const config = call.body?.["config"] as Config;
        const dry = call.query.get("dry_run") === "true";
        const expected = call.body?.["expected_config_revision"];
        if (expected !== undefined && expected !== lab.server.config_revision) {
          return apiError("ConfigRevisionMismatch", 409);
        }
        const refusal = lab.refuse(config);
        if (refusal !== null) return apiError(refusal, 400);
        if (!dry) lab.server = { config_revision: lab.server.config_revision + 1, config };
        return {
          body: {
            config_revision: lab.server.config_revision,
            applied: !dry,
            dry_run: dry,
            config,
            warnings: [],
          },
        };
      };
      let held: Record<string, unknown> = { mode: "observe" };
      routes["POST /api/v1/lock"] = (call) => {
        held =
          call.body?.["action"] === "release"
            ? { mode: "observe" }
            : { mode: "manual", holder_id: call.body?.["holder_id"], remaining_s: 300 };
        return { body: { lease: held } };
      };
      // Also asked again after a write and after a resync.
      routes["GET /api/v1/lock"] = () => ({ body: held });
      routes["GET /api/v1/status"] = () => ({
        body: { ...fixture("status.json"), lease: held },
      });
      options.prepare?.(prepared);
    },
  });
  if (manual) await press("Manual", "header");
}

/** Another client changes the settings. */
export async function foreign(change: (config: Config) => void): Promise<void> {
  const config = structuredClone(lab.server.config);
  change(config);
  lab.server = { config_revision: lab.server.config_revision + 1, config };
  lab.page.sockets.current.event("hardware.config_applied", structuredClone(lab.server));
  await settle();
}

export async function lease(holder: string | null): Promise<void> {
  const value =
    holder === null ? { mode: "observe" } : { mode: "manual", holder_id: holder, remaining_s: 90 };
  lab.page.sockets.current.event("lease.changed", { lease: value });
  await settle();
}

export function control<T extends HTMLElement = HTMLInputElement>(name: string): T {
  const found = document.querySelector<HTMLElement>(`[aria-label="${name}"]`);
  if (found !== null) return found as T;
  const label = [...document.querySelectorAll("label")].find((l) => l.textContent === name);
  const labelled = label && document.getElementById(label.htmlFor);
  if (!labelled) throw new Error(`no control "${name}"`);
  return labelled as T;
}

export async function choose(name: string, value: string | number): Promise<void> {
  const select = control<HTMLSelectElement>(name);
  select.value = String(value);
  select.dispatchEvent(new Event("change", { bubbles: true }));
  await settle();
}

export async function type(name: string, value: string): Promise<HTMLInputElement> {
  const input = control(name);
  input.focus();
  input.value = value;
  input.dispatchEvent(new Event("input", { bubbles: true }));
  await settle();
  return input;
}

export async function key(target: HTMLElement, name: string, shiftKey = false): Promise<void> {
  target.dispatchEvent(new KeyboardEvent("keydown", { key: name, shiftKey, bubbles: true }));
  await settle();
}

export async function toggle(name: string): Promise<void> {
  control(name).click();
  await settle();
}

export const bar = (): HTMLElement => document.querySelector(".scope-unsaved") as HTMLElement;
export const barShown = (): boolean => !bar().hidden;
export const barText = (): string => text(".scope-unsaved");
export const errorOf = (name: string): string => {
  const ids = control(name).getAttribute("aria-describedby")?.split(" ") ?? [];
  return ids.map((id) => document.getElementById(id)?.textContent ?? "").join("");
};
export const level = (): string => control("Trigger level in volts").value;
export const slider = (): HTMLInputElement => control("Trigger level");
export const marker = () => plot.marker;
