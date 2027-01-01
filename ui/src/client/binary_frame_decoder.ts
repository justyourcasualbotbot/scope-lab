import { err, ok, type Result } from "ws-error-typescript";
import type {
  ApiWire,
  ClientError,
  PlotAnalogTrace,
  PlotDigitalTrace,
  PlotFrame,
} from "../types/index";
import { clientError } from "./errors";

/** `SCPF` frame layout: `docs/api_projection.md` §4.3. */
const HEADER_BYTES = 40;
const SCALE_BYTES = 16;
const MAGIC = 0x46504353;
const CHANNELS = ["A", "B", "C", "D"] as const;
const LITTLE_ENDIAN_HOST = new Uint8Array(new Uint16Array([1]).buffer)[0] === 1;

export interface DecodedFrame {
  readonly kind: "preview" | "capture";
  /** FNV-1a 64 hash of the capture ID; 0 for live preview. */
  readonly captureIdHash: bigint;
  readonly clippedAny: boolean;
  readonly frame: PlotFrame;
}

function reject(message: string): Result<never, ClientError> {
  return err(clientError("invalid_response", "InvalidFrame", message));
}

function isProbe(value: number): value is ApiWire.ProbeAttenuation {
  return value === 1 || value === 10 || value === 100;
}

/** Decodes one binary frame. The traces are views into `buffer`, not copies. */
export function decodeEnvelopeFrame(buffer: ArrayBuffer): Result<DecodedFrame, ClientError> {
  if (!LITTLE_ENDIAN_HOST) {
    return reject("Big-endian browsers are not supported.");
  }
  if (buffer.byteLength < HEADER_BYTES) {
    return reject("Frame is shorter than its header.");
  }
  const view = new DataView(buffer);
  if (view.getUint32(0, true) !== MAGIC) {
    return reject("Frame has the wrong magic.");
  }
  if (view.getUint16(4, true) !== 1) {
    return reject("Frame has an unsupported version.");
  }
  const kind = view.getUint8(6);
  if (kind !== 1 && kind !== 2) {
    return reject("Frame has an unknown kind.");
  }
  const analogMask = view.getUint8(7);
  if ((analogMask & 0xf0) !== 0) {
    return reject("Frame sets reserved analog mask bits.");
  }
  const digitalMask = view.getUint16(8, true);
  const flags = view.getUint16(10, true);
  if ((flags & ~0x3) !== 0) {
    return reject("Frame sets reserved flag bits.");
  }
  const binCount = view.getUint32(12, true);
  if (binCount === 0) {
    return reject("Frame has no bins.");
  }
  const channelIndexes = CHANNELS.map((_, index) => index).filter(
    (index) => (analogMask & (1 << index)) !== 0,
  );
  const analogStart = HEADER_BYTES + SCALE_BYTES * channelIndexes.length;
  const digitalStart = analogStart + 4 * channelIndexes.length * binCount;
  const expected = digitalStart + (digitalMask === 0 ? 0 : 6 * binCount);
  if (buffer.byteLength !== expected) {
    return reject(`Frame is ${buffer.byteLength} bytes long, expected ${expected}.`);
  }
  const tStartNs = Number(view.getBigInt64(24, true));
  const tEndNs = Number(view.getBigInt64(32, true));
  if (tEndNs <= tStartNs) {
    return reject("Frame has an empty time window.");
  }

  const analog: PlotAnalogTrace[] = [];
  for (const [position, channelIndex] of channelIndexes.entries()) {
    const record = HEADER_BYTES + SCALE_BYTES * position;
    const voltsPerUnit = view.getFloat32(record, true);
    const offsetVolts = view.getFloat32(record + 4, true);
    const probeAttenuation = view.getUint8(record + 13);
    const channelFlags = view.getUint8(record + 14);
    const channel = CHANNELS[channelIndex];
    if (channel === undefined || view.getUint8(record + 12) !== channelIndex) {
      return reject("Channel record does not match the analog mask.");
    }
    if (!isProbe(probeAttenuation)) {
      return reject("Channel record has an unknown probe attenuation.");
    }
    if ((channelFlags & ~0x3) !== 0 || view.getUint8(record + 15) !== 0) {
      return reject("Channel record sets reserved bits.");
    }
    if (!Number.isFinite(voltsPerUnit) || !Number.isFinite(offsetVolts)) {
      return reject("Channel record has a scale that is not finite.");
    }
    analog.push({
      channel,
      minMax: new Int16Array(buffer, analogStart + 4 * binCount * position, 2 * binCount),
      voltsPerUnit,
      offsetVolts,
      probeAttenuation,
      clipped: (channelFlags & 0x1) !== 0,
      // The highest count is the edge of the range.
      halfRangeVolts: voltsPerUnit * view.getInt16(record + 10, true),
    });
  }

  return ok({
    kind: kind === 1 ? "preview" : "capture",
    captureIdHash: view.getBigUint64(16, true),
    clippedAny: (flags & 0x1) !== 0,
    frame: {
      tStartNs,
      tEndNs,
      binCount,
      triggerFired: (flags & 0x2) !== 0,
      analog,
      digital:
        digitalMask === 0
          ? null
          : {
              mask: digitalMask,
              lowHighToggle: new Uint16Array(buffer, digitalStart, 3 * binCount),
            },
    },
  });
}

/**
 * Converts a capture envelope (volts) into the same shape as a live frame.
 * The envelope does not say whether the trigger fired; pass it from the metadata.
 */
export function envelopeToPlotFrame(
  envelope: ApiWire.EnvelopeResponse,
  options: { readonly triggerFired?: boolean } = {},
): Result<PlotFrame, ClientError> {
  const { bin_count: binCount, t_start_ns: tStartNs, t_end_ns: tEndNs } = envelope;
  // A single sample has no width.
  if (
    !Number.isInteger(binCount) ||
    binCount < 1 ||
    !(tEndNs > tStartNs || (binCount === 1 && tEndNs === tStartNs))
  ) {
    return reject("Envelope has no usable bins or time window.");
  }
  const analog: PlotAnalogTrace[] = [];
  for (const series of envelope.analog ?? []) {
    if (series.min_v?.length !== binCount || series.max_v?.length !== binCount) {
      return reject("Envelope series length does not match bin_count.");
    }
    const { scale } = series;
    const halfStep = Math.abs(scale.volts_per_count) / 2;
    const low = scale.clip_low * scale.volts_per_count + scale.offset_volts + halfStep;
    const high = scale.clip_high * scale.volts_per_count + scale.offset_volts - halfStep;
    const minMax = new Float32Array(2 * binCount);
    let clipped = false;
    for (let bin = 0; bin < binCount; bin += 1) {
      const min = series.min_v[bin] ?? 0;
      const max = series.max_v[bin] ?? 0;
      minMax[2 * bin] = min;
      minMax[2 * bin + 1] = max;
      clipped ||= min <= low || max >= high;
    }
    analog.push({
      channel: series.channel,
      minMax,
      voltsPerUnit: 1,
      offsetVolts: 0,
      probeAttenuation: scale.probe_attenuation,
      clipped,
    });
  }

  let digital: PlotDigitalTrace | null = null;
  const masks = envelope.digital_envelope;
  if (masks !== undefined) {
    const { low_mask: low, high_mask: high, toggle_mask: toggle } = masks;
    if (low?.length !== binCount || high?.length !== binCount || toggle?.length !== binCount) {
      return reject("Digital envelope length does not match bin_count.");
    }
    const lowHighToggle = new Uint16Array(3 * binCount);
    let mask = 0;
    for (let bin = 0; bin < binCount; bin += 1) {
      const lowBits = low[bin] ?? 0;
      const highBits = high[bin] ?? 0;
      lowHighToggle[3 * bin] = lowBits;
      lowHighToggle[3 * bin + 1] = highBits;
      lowHighToggle[3 * bin + 2] = toggle[bin] ?? 0;
      // An enabled pin is low or high in every bin; a disabled pin is neither.
      mask |= lowBits | highBits;
    }
    digital = mask === 0 ? null : { mask, lowHighToggle };
  }

  return ok({
    tStartNs,
    tEndNs,
    binCount,
    triggerFired: options.triggerFired ?? false,
    analog,
    digital,
  });
}
