import type { ApiWire, CommonWire, PlotFrame } from "../types/index";
import type { PlotLanes } from "../ui-kit/plot/index";
import { formatChannelScale } from "./format";

/** Which rows this browser shows. The oscilloscope still measures all of them. */
export type SignalFilter = "mso" | "analog" | "digital";

/** One switched-on analog channel, from the active configuration or from a capture. */
export interface ChannelSetup {
  readonly channel: ApiWire.AnalogChannelId;
  readonly rangeMv: number;
  readonly probe: ApiWire.ProbeAttenuation;
  /** Volts in the middle of the range, at the probe tip. */
  readonly centerVolts: number;
}

export interface SignalSetup {
  readonly analog: readonly ChannelSetup[];
  readonly ports: readonly ApiWire.DigitalPortId[];
}

const PINS_PER_PORT = 8;
const PORT_MASKS = [
  ["PORT0", 0x00ff],
  ["PORT1", 0xff00],
] as const;

/** Asked for every live frame. */
export function sameSetup(a: SignalSetup | null, b: SignalSetup | null): boolean {
  if (a === null || b === null) return a === b;
  return (
    a.analog.length === b.analog.length &&
    a.ports.length === b.ports.length &&
    a.ports.every((port, index) => port === b.ports[index]) &&
    a.analog.every((one, index) => {
      const other = b.analog[index];
      return (
        one.channel === other?.channel &&
        one.rangeMv === other.rangeMv &&
        one.probe === other.probe &&
        one.centerVolts === other.centerVolts
      );
    })
  );
}

/** A frame says itself what it was taken with; null if it does not. */
export function setupFromFrame(frame: PlotFrame): SignalSetup | null {
  const analog: ChannelSetup[] = [];
  for (const trace of frame.analog) {
    const { channel, probeAttenuation: probe, halfRangeVolts, offsetVolts } = trace;
    const rangeMv = Math.round(((halfRangeVolts ?? 0) / probe) * 1000);
    if (!(rangeMv > 0)) return null;
    analog.push({
      channel,
      rangeMv,
      probe,
      // The wire has single precision: 0.1 arrives as 0.10000000149.
      centerVolts: Number(offsetVolts.toPrecision(7)),
    });
  }
  const mask = frame.digital?.mask ?? 0;
  return { analog, ports: PORT_MASKS.filter(([, pins]) => mask & pins).map(([port]) => port) };
}

export function setupFromConfig(config: ApiWire.AcquisitionConfig): SignalSetup {
  return {
    analog: (config.channels ?? [])
      .filter((channel) => channel.enabled)
      .map((channel) => ({
        channel: channel.channel,
        rangeMv: channel.range_mv,
        probe: channel.probe_attenuation,
        centerVolts: channel.offset_v * channel.probe_attenuation,
      })),
    ports: (config.digital_ports ?? []).filter((port) => port.enabled).map((port) => port.port),
  };
}

export function setupFromMetadata(metadata: CommonWire.SampleMetadata): SignalSetup {
  return {
    analog: metadata.analog_scales.map((scale) => ({
      channel: scale.channel,
      rangeMv: scale.range_mv,
      probe: scale.probe_attenuation,
      centerVolts: scale.offset_volts,
    })),
    ports: metadata.enabled_digital_ports,
  };
}

export function lanesFor(
  setup: SignalSetup,
  filter: SignalFilter,
  hiddenDigitalMask: number,
): PlotLanes {
  const pins = setup.ports.flatMap((port) => {
    const first = port === "PORT0" ? 0 : PINS_PER_PORT;
    return Array.from({ length: PINS_PER_PORT }, (_, pin) => first + pin);
  });
  return {
    analog:
      filter === "digital"
        ? []
        : setup.analog.map(({ channel, rangeMv, probe, centerVolts }) => {
            const half = (rangeMv / 1000) * probe;
            return {
              channel,
              tag: `${channel} ${formatChannelScale(probe, rangeMv)}`,
              minVolts: centerVolts - half,
              maxVolts: centerVolts + half,
            };
          }),
    digital:
      filter === "analog"
        ? []
        : pins
            .filter((bit) => (hiddenDigitalMask & (1 << bit)) === 0)
            .map((bit) => ({ bit, label: `D${bit}` })),
  };
}
