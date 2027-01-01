import type { PlotAnalogTrace, PlotFrame } from "../../../src/types/index";
import type { AnalogChannelId, PlotLanes } from "../../../src/ui-kit/plot/index";

export interface SignalOptions {
  readonly analog: number;
  readonly digital: number;
  readonly bins: number;
  /** Noise amplitude in volts. */
  readonly noise: number;
  readonly clipped: boolean;
  /** Moves the analog signals up, in volts. */
  readonly offset: number;
}

const CHANNELS: readonly AnalogChannelId[] = ["A", "B", "C", "D"];
const COUNTS_PER_VOLT = 32767 / 2;
const T_START_NS = -125_000;
const T_END_NS = 375_000;
const SAMPLES_PER_BIN = 8;

/** Repeatable pseudo-random numbers from 0 to 1. */
function randomSource(seed: number): () => number {
  let state = seed;
  return () => {
    state = (Math.imul(state, 1664525) + 1013904223) >>> 0;
    return state / 2 ** 32;
  };
}

function volts(channel: number, tUs: number): number {
  const phase = (((tUs / 100) % 1) + 1) % 1;
  switch (channel) {
    case 0:
      return 1.65 * Math.sin(2 * Math.PI * phase);
    case 1:
      return phase < 0.5
        ? 0.9 - 1.8 * Math.exp(-phase * 25)
        : -0.9 + 1.8 * Math.exp(-(phase - 0.5) * 25);
    case 2:
      // Steep edges: the worst case for gaps between columns.
      return phase < 0.5 ? 1.5 : -1.5;
    default:
      return 1.8 * (2 * phase - 1);
  }
}

function digitalLevel(bit: number, tUs: number): number {
  // D0 toggles several times per bin, the others get slower and slower.
  const periodUs = bit === 0 ? 0.3 : 25 * 1.35 ** (bit - 1);
  const phase = (((tUs / periodUs) % 1) + 1) % 1;
  return phase < 0.5 ? 1 : 0;
}

function toCounts(value: number): number {
  return Math.min(32767, Math.max(-32767, Math.round(value * COUNTS_PER_VOLT)));
}

function analogTrace(index: number, options: SignalOptions, random: () => number): PlotAnalogTrace {
  const { bins, noise, clipped, offset } = options;
  const minMax = new Int16Array(2 * bins);
  const usPerBin = (T_END_NS - T_START_NS) / 1000 / bins;
  for (let bin = 0; bin < bins; bin++) {
    let low = Infinity;
    let high = -Infinity;
    for (let sample = 0; sample < SAMPLES_PER_BIN; sample++) {
      const tUs = T_START_NS / 1000 + (bin + sample / SAMPLES_PER_BIN) * usPerBin;
      const gain = clipped && index === 0 ? 1.6 : 1;
      const value = volts(index, tUs) * gain + (random() * 2 - 1) * noise;
      low = Math.min(low, value);
      high = Math.max(high, value);
    }
    minMax[2 * bin] = toCounts(low);
    minMax[2 * bin + 1] = toCounts(high);
  }
  return {
    channel: CHANNELS[index] ?? "A",
    minMax,
    voltsPerUnit: 1 / COUNTS_PER_VOLT,
    offsetVolts: offset,
    probeAttenuation: 1,
    clipped: clipped && index === 0,
  };
}

/** One triggered picture. Different seeds give different noise and a little edge jitter. */
export function createFrame(options: SignalOptions, seed: number): PlotFrame {
  const random = randomSource(seed + 1);
  const { analog, digital, bins } = options;
  const lowHighToggle = new Uint16Array(3 * bins);
  const usPerBin = (T_END_NS - T_START_NS) / 1000 / bins;
  const jitterUs = random() * 0.8;
  for (let bin = 0; bin < bins && digital > 0; bin++) {
    let low = 0;
    let high = 0;
    for (let sample = 0; sample < SAMPLES_PER_BIN; sample++) {
      const tUs = T_START_NS / 1000 + jitterUs + (bin + sample / SAMPLES_PER_BIN) * usPerBin;
      for (let bit = 0; bit < digital; bit++) {
        if (digitalLevel(bit, tUs) === 1) high |= 1 << bit;
        else low |= 1 << bit;
      }
    }
    lowHighToggle[3 * bin] = low;
    lowHighToggle[3 * bin + 1] = high;
    lowHighToggle[3 * bin + 2] = low & high;
  }
  return {
    tStartNs: T_START_NS,
    tEndNs: T_END_NS,
    binCount: bins,
    triggerFired: true,
    analog: Array.from({ length: analog }, (_, index) => analogTrace(index, options, random)),
    digital: digital > 0 ? { mask: 2 ** digital - 1, lowHighToggle } : null,
  };
}

export function createLanes(analog: number, digital: number): PlotLanes {
  return {
    analog: CHANNELS.slice(0, analog).map((channel, index) => ({
      channel,
      tag: `${channel} ${index === 0 ? "10x ±20 V" : "1x ±2 V"}`,
      minVolts: -2,
      maxVolts: 2,
    })),
    digital: Array.from({ length: digital }, (_, bit) => ({ bit, label: `D${bit}` })),
  };
}
