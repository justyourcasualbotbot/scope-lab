import { createMemo, createUniqueId, type JSX, Show } from "solid-js";
import { formatDuration, formatSampleRate } from "../../format";
import { useWorkspace } from "../../workspace_model";
import { Group, Row, Select } from "./fields";
import { NumberField } from "./number_field";

/** 1-2-5 steps from 1 kS/s up to the fastest rate. */
export function sampleRates(maximum: number, present: readonly number[]): number[] {
  const steps: number[] = [];
  for (let decade = 1e3; decade <= maximum; decade *= 10) {
    steps.push(...[1, 2, 5].map((n) => n * decade).filter((rate) => rate <= maximum));
  }
  return [...new Set([...steps, maximum, ...present])].sort((a, b) => a - b);
}

export function TimeGroup(props: { readonly disabled: boolean }): JSX.Element {
  const ws = useWorkspace();
  const ids = { rate: createUniqueId(), bits: createUniqueId() };
  const caps = ws.app.device.capabilities;
  const config = ws.config.config;
  const rates = createMemo(
    () => {
      const present = [
        config()?.sample_rate_hz ?? 1e6,
        ws.app.device.config()?.config.sample_rate_hz ?? 1e6,
      ];
      return sampleRates(caps()?.max_sample_rate_hz ?? Math.max(...present), present);
    },
    undefined,
    { equals: (a, b) => a.join() === b.join() },
  );
  return (
    <Group title="Time" disabled={props.disabled}>
      <Show when={config()}>
        {(current) => (
          <>
            <Row
              name="Sample rate"
              for={ids.rate}
              problem={ws.config.problems().sample_rate_hz}
              problemId={`${ids.rate}-problem`}
            >
              <Select
                class="w-32 font-mono"
                id={ids.rate}
                aria-describedby={`${ids.rate}-problem`}
                aria-invalid={ws.config.problems().sample_rate_hz !== undefined}
                value={current().sample_rate_hz}
                options={rates()}
                text={formatSampleRate}
                onChange={(rate) => ws.config.set({ sample_rate_hz: rate })}
              />
            </Row>
            <NumberField
              name="Samples"
              step={1000}
              number={ws.config.number("num_samples")}
              problem={ws.config.problems().num_samples}
            />
            <Row
              name="Resolution"
              for={ids.bits}
              problem={ws.config.problems().resolution_bits}
              problemId={`${ids.bits}-problem`}
            >
              <Select
                class="w-32 font-mono"
                id={ids.bits}
                aria-describedby={`${ids.bits}-problem`}
                aria-invalid={ws.config.problems().resolution_bits !== undefined}
                value={current().resolution_bits}
                options={caps()?.flexres_resolutions_bits ?? [current().resolution_bits]}
                text={(bits) => `${bits} bit`}
                onChange={(bits) => ws.config.set({ resolution_bits: bits })}
              />
            </Row>
            <Row name="Capture time">
              <output class="font-mono">
                {formatDuration((current().num_samples / current().sample_rate_hz) * 1e9)}
              </output>
            </Row>
          </>
        )}
      </Show>
    </Group>
  );
}
