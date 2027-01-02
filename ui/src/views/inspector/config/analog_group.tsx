import { createUniqueId, For, type JSX, Show } from "solid-js";
import type { ApiWire } from "../../../types/index";
import { formatRange } from "../../format";
import { useWorkspace } from "../../workspace_model";
import { Check, Group, Problem, Select } from "./fields";

const CHANNEL_MARK = { A: "bg-ch-a", B: "bg-ch-b", C: "bg-ch-c", D: "bg-ch-d" } as const;

/**
 * One row for each channel; a narrow phone puts coupling and probe on a second line. A rule of the
 * window, not of the panel: container queries slow down dragging the seam.
 */
const ROW =
  "grid items-center gap-x-2 gap-y-1 grid-cols-[3.5rem_minmax(0,1.3fr)_minmax(0,1fr)_minmax(0,1fr)] " +
  "max-[360px]:grid-cols-[3.5rem_minmax(0,1fr)_minmax(0,1fr)]";

export function AnalogGroup(props: { readonly disabled: boolean }): JSX.Element {
  const ws = useWorkspace();
  const names = (): ApiWire.AnalogChannelId[] =>
    ws.config.config()?.channels.map((entry) => entry.channel) ?? [];
  return (
    <Group title="Analog channels" disabled={props.disabled} problem={ws.config.problems().inputs}>
      <div class={`${ROW} text-xs text-text-muted max-[360px]:hidden`} aria-hidden="true">
        <span />
        <span>Range</span>
        <span>Coupling</span>
        <span>Probe</span>
      </div>
      <For each={names()}>{(name) => <Channel name={name} />}</For>
    </Group>
  );
}

function Channel(props: { readonly name: ApiWire.AnalogChannelId }): JSX.Element {
  const ws = useWorkspace();
  const id = createUniqueId();
  const channel = () => ws.config.config()?.channels.find((entry) => entry.channel === props.name);
  const caps = ws.app.device.capabilities;
  type Key = "enabled" | "range_mv" | "coupling" | "probe_attenuation";
  const path = <K extends Key>(key: K) => `channels.${props.name}.${key}` as const;
  const problem = (key: Key): string | undefined => ws.config.problems()[path(key)];
  const invalid = (key: Key): boolean => problem(key) !== undefined;
  return (
    <Show when={channel()}>
      {(current) => (
        <div class={ROW}>
          <Check
            label={`Channel ${props.name}`}
            checked={current().enabled}
            problemId={invalid("enabled") ? `${id}-problem` : undefined}
            onChange={(on) => ws.config.set({ [path("enabled")]: on })}
          >
            <i class={`h-4 w-1 rounded-sm ${CHANNEL_MARK[props.name]}`} />
            <span id={id}>{props.name}</span>
          </Check>
          <Select
            class="font-mono max-[360px]:col-span-2"
            aria-label={`Channel ${props.name} range`}
            aria-describedby={`${id}-problem`}
            aria-invalid={invalid("range_mv")}
            value={current().range_mv}
            options={caps()?.voltage_ranges_mv ?? [current().range_mv]}
            text={(range) => formatRange(range, current().probe_attenuation)}
            onChange={(range) => ws.config.set({ [path("range_mv")]: range })}
          />
          <Select
            class="max-[360px]:col-start-2"
            aria-label={`Channel ${props.name} coupling`}
            aria-describedby={`${id}-problem`}
            aria-invalid={invalid("coupling")}
            value={current().coupling}
            options={caps()?.couplings ?? [current().coupling]}
            onChange={(coupling) => ws.config.set({ [path("coupling")]: coupling })}
          />
          <Select
            aria-label={`Channel ${props.name} probe`}
            aria-describedby={`${id}-problem`}
            aria-invalid={invalid("probe_attenuation")}
            value={current().probe_attenuation}
            options={caps()?.probe_attenuations ?? [current().probe_attenuation]}
            text={(probe) => `${probe}x`}
            onChange={(probe) => ws.config.set({ [path("probe_attenuation")]: probe })}
          />
          <div class="col-span-full empty:hidden">
            <Problem
              id={`${id}-problem`}
              text={
                problem("enabled") ??
                problem("range_mv") ??
                problem("coupling") ??
                problem("probe_attenuation")
              }
            />
          </div>
        </div>
      )}
    </Show>
  );
}
