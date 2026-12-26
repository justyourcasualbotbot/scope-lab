import { For, type JSX, Show } from "solid-js";
import type { ApiWire } from "../../types/index";
import { FourState, StateMessage } from "../../ui-kit/index";
import { formatCount, formatDuration, formatRange, formatSampleRate } from "../format";
import { useWorkspace } from "../workspace_model";
import { TabBody } from "./tab_body";

const CHANNEL_MARK = { A: "bg-ch-a", B: "bg-ch-b", C: "bg-ch-c", D: "bg-ch-d" } as const;
const PINS = { PORT0: "D0–D7", PORT1: "D8–D15" } as const;
const MODE = { auto: "Auto", normal: "Normal", single: "Single", none: "None" } as const;
const EDGE = { rising: "Rising", falling: "Falling", either: "Either" } as const;

/** The active configuration, read-only. The form of the next stage replaces this summary. */
export function ConfigTab(): JSX.Element {
  const ws = useWorkspace();
  const active = (): ApiWire.HardwareConfigResponse | null => ws.app.device.config();
  return (
    <TabBody>
      <FourState
        phase={active() !== null ? "data" : ws.online() ? "error" : "loading"}
        loading="Loading the settings"
        empty={null}
        error={
          <StateMessage title="No settings">The daemon did not send its settings.</StateMessage>
        }
      >
        <Show when={active()}>{(response) => <Summary config={response().config} />}</Show>
      </FourState>
    </TabBody>
  );
}

function Summary(props: { readonly config: ApiWire.AcquisitionConfig }): JSX.Element {
  const trigger = (): ApiWire.TriggerConfig => props.config.trigger;
  return (
    <div class="grid grid-cols-[repeat(auto-fit,minmax(min(100%,280px),1fr))] gap-x-9">
      <Group title="Analog channels">
        <For each={props.config.channels ?? []}>
          {(channel) => (
            <Row
              name={
                <span class="flex items-center gap-2">
                  <i class={`h-4 w-1 rounded-sm ${CHANNEL_MARK[channel.channel]}`} />
                  {channel.channel}
                </span>
              }
              off={!channel.enabled}
            >
              {channel.enabled
                ? `${formatRange(channel.range_mv, channel.probe_attenuation)}  ${channel.coupling}  ${channel.probe_attenuation}x`
                : "Off"}
            </Row>
          )}
        </For>
      </Group>
      <Group title="Digital ports">
        <For each={props.config.digital_ports ?? []}>
          {(port) => (
            <Row
              name={
                <>
                  {port.port} <span class="text-text-muted">{PINS[port.port]}</span>
                </>
              }
              off={!port.enabled}
            >
              {port.enabled ? `Threshold ${port.threshold_v} V` : "Off"}
            </Row>
          )}
        </For>
      </Group>
      <Group title="Trigger">
        <Row name="Source">
          {trigger().source}
          {trigger().digital_pin === undefined ? "" : ` D${trigger().digital_pin}`}
        </Row>
        <Row name="Mode">{MODE[trigger().mode]}</Row>
        <Row name="Edge">{EDGE[trigger().direction]}</Row>
        <Row name="Level">{trigger().threshold_v} V</Row>
      </Group>
      <Group title="Time">
        <Row name="Sample rate">{formatSampleRate(props.config.sample_rate_hz)}</Row>
        <Row name="Samples">{formatCount(props.config.num_samples)}</Row>
        <Row name="Resolution">{props.config.resolution_bits} bit</Row>
        <Row name="Captured time">
          {formatDuration((props.config.num_samples / props.config.sample_rate_hz) * 1e9)}
        </Row>
      </Group>
    </div>
  );
}

function Group(props: { readonly title: string; readonly children: JSX.Element }): JSX.Element {
  return (
    <section class="mb-5 min-w-0">
      <h2 class="mb-1.5 font-semibold">{props.title}</h2>
      <dl>{props.children}</dl>
    </section>
  );
}

function Row(props: {
  readonly name: JSX.Element;
  readonly off?: boolean;
  readonly children: JSX.Element;
}): JSX.Element {
  return (
    <div class="flex min-h-8 items-center justify-between gap-3">
      <dt class="text-text-secondary">{props.name}</dt>
      <dd
        class={`text-right font-mono whitespace-pre-wrap ${props.off ? "text-text-muted" : "text-text-primary"}`}
      >
        {props.children}
      </dd>
    </div>
  );
}
