import { type Accessor, createEffect, createSignal, on, onCleanup } from "solid-js";
import type { AppState } from "../state/index";
import type { ClientError } from "../types/index";
import { type AcquisitionConfig, type FieldProblems, PROBES } from "./config_fields";

export const CHECK_DELAY_MS = 300;

/**
 * Whether the daemon refused these settings, not merely did not answer: `BadRequest` is a value
 * that its parser does not take, `ConfigInvalid` one that does not suit the oscilloscope.
 */
export const isRefusal = (error: ClientError): boolean =>
  error.code === "ConfigInvalid" || error.code === "BadRequest";

export interface CheckResult {
  readonly problems: FieldProblems;
  /** Refused, but no single field explains it. */
  readonly unexplained: boolean;
}

const FINE: CheckResult = { problems: {}, unexplained: false };

/**
 * Asks the daemon in the background whether it would take the changed settings, so that a bad
 * combination is seen before Apply. It only reports: nothing waits for it.
 */
export function createConfigCheck(app: AppState, draft: Accessor<AcquisitionConfig | null>) {
  const [result, setResult] = createSignal(FINE);

  /**
   * The daemon's errors name no field, so one setting at a time is relaxed until a dry run accepts
   * the rest. Null: outdated.
   */
  async function check(
    config: AcquisitionConfig,
    wanted: () => boolean,
  ): Promise<CheckResult | null> {
    const answer = await app.device.dryRunConfig(config);
    if (answer.ok || !isRefusal(answer.error)) return FINE;
    const bits = app.device.capabilities()?.flexres_resolutions_bits ?? [config.resolution_bits];
    for (const probe of PROBES) {
      const relaxed = probe.relax(config, Math.min(...bits));
      if (relaxed === null) continue;
      if (!wanted()) return null;
      if ((await app.device.dryRunConfig(relaxed)).ok) {
        return { problems: { [probe.place]: probe.text }, unexplained: false };
      }
    }
    return { problems: {}, unexplained: true };
  }

  createEffect(
    on(draft, (config) => {
      if (config === null) {
        setResult(FINE);
        return;
      }
      let wanted = true;
      const timer = setTimeout(async () => {
        const found = await check(config, () => wanted);
        if (wanted && found !== null) setResult(found);
      }, CHECK_DELAY_MS);
      onCleanup(() => {
        wanted = false;
        clearTimeout(timer);
      });
    }),
  );

  return {
    problems: (): FieldProblems => result().problems,
    unexplained: (): boolean => result().unexplained,
  };
}
