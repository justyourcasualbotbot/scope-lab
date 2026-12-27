import { For, type JSX, Show } from "solid-js";
import type { ApiWire } from "../../../types/index";
import { useWorkspace } from "../../workspace_model";
import { Check, Group } from "./fields";
import { NumberField } from "./number_field";

/** `D0–D7`. */
export const pinRange = (port: ApiWire.DigitalPortId): string =>
  port === "PORT0" ? "D0–D7" : "D8–D15";

export function DigitalGroup(props: { readonly disabled: boolean }): JSX.Element {
  const ws = useWorkspace();
  const names = (): ApiWire.DigitalPortId[] =>
    ws.config.config()?.digital_ports.map((entry) => entry.port) ?? [];
  return (
    <Group title="Digital ports" disabled={props.disabled}>
      <For each={names()}>{(name) => <Port name={name} />}</For>
    </Group>
  );
}

function Port(props: { readonly name: ApiWire.DigitalPortId }): JSX.Element {
  const ws = useWorkspace();
  const port = () => ws.config.config()?.digital_ports.find((entry) => entry.port === props.name);
  const threshold = () => `digital_ports.${props.name}.threshold_v` as const;
  return (
    <Show when={port()}>
      {(current) => (
        <div class="flex flex-wrap items-start justify-between gap-x-2">
          <Check
            label={`${props.name} ${pinRange(props.name)}`}
            checked={current().enabled}
            onChange={(on) => ws.config.set({ [`digital_ports.${props.name}.enabled`]: on })}
          >
            {props.name} <span class="text-text-muted">{pinRange(props.name)}</span>
          </Check>
          <div class="ml-auto flex items-start gap-2">
            <span class="leading-(--scope-control-size) text-text-muted" aria-hidden="true">
              Threshold
            </span>
            <NumberField
              bare
              class="w-16"
              name={`${props.name} threshold in volts`}
              unit="V"
              step={0.1}
              number={ws.config.number(threshold())}
              problem={ws.config.problems()[threshold()]}
            />
          </div>
        </div>
      )}
    </Show>
  );
}
