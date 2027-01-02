import { type Accessor, createEffect, createSignal, on, onCleanup } from "solid-js";
import type { AppState } from "../state/index";
import type { ClientError } from "../types/index";
import { type AcquisitionConfig, type FieldProblems, refusedField } from "./config_fields";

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

/** What a refusal of `config` says about the form. */
export function refusal(config: AcquisitionConfig, error: ClientError): CheckResult {
  const problems = refusedField(config, error.fieldPath);
  return { problems, unexplained: Object.keys(problems).length === 0 };
}

/**
 * Asks the daemon in the background whether it would take the changed settings, so that a bad
 * combination is seen before Apply. It only reports: nothing waits for it.
 */
export function createConfigCheck(app: AppState, draft: Accessor<AcquisitionConfig | null>) {
  const [result, setResult] = createSignal(FINE);

  createEffect(
    on(draft, (config) => {
      if (config === null) {
        setResult(FINE);
        return;
      }
      let wanted = true;
      const timer = setTimeout(async () => {
        const answer = await app.device.dryRunConfig(config);
        if (!wanted) return;
        const refused = !answer.ok && isRefusal(answer.error);
        setResult(refused ? refusal(config, answer.error) : FINE);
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
