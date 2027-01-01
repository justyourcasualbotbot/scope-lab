import { describe, expect, it } from "vitest";
import { decodeEnvelopeFrame, envelopeToPlotFrame } from "../../src/client/index";
import type { ApiWire } from "../../src/types/index";
import { fixtureFrame } from "./fakes";

describe("SCPF decoder", () => {
  it("decodes the golden frame as views into the received buffer", () => {
    const buffer = fixtureFrame();
    const result = decodeEnvelopeFrame(buffer);
    if (!result.ok) {
      throw new Error(result.error.message);
    }
    const { frame, kind, clippedAny } = result.value;
    expect([kind, clippedAny, frame.triggerFired]).toEqual(["capture", true, true]);
    expect([frame.tStartNs, frame.tEndNs, frame.binCount]).toEqual([-10_000, 30_000, 4]);
    const [a, c] = frame.analog;
    expect(a).toMatchObject({
      channel: "A",
      voltsPerUnit: 2 ** -13,
      offsetVolts: 0,
      probeAttenuation: 1,
      clipped: true,
    });
    expect(c).toMatchObject({
      channel: "C",
      voltsPerUnit: 2 ** -9,
      offsetVolts: -0.25,
      probeAttenuation: 10,
      clipped: false,
    });
    expect(Array.from(a?.minMax ?? [])).toEqual([
      -16384, 8192, -8192, 16384, 0, 32512, -32512, 4096,
    ]);
    expect(Array.from(c?.minMax ?? [])).toEqual([-512, 512, -256, 256, 128, 1024, -1024, -128]);
    expect(frame.digital?.mask).toBe(0x0103);
    expect(Array.from(frame.digital?.lowHighToggle ?? [])).toEqual([
      0x103, 1, 1, 0x101, 2, 0, 2, 0x103, 0x103, 0, 0x103, 0,
    ]);
    expect(a?.minMax.buffer).toBe(buffer);
    expect(frame.digital?.lowHighToggle.buffer).toBe(buffer);
  });

  // Offsets: docs/api_projection.md §4.3. Scale record 0 starts at byte 40.
  const broken: [string, (view: DataView) => void][] = [
    ["magic", (view) => view.setUint8(0, 0x00)],
    ["version", (view) => view.setUint16(4, 2, true)],
    ["kind", (view) => view.setUint8(6, 3)],
    ["reserved analog bits", (view) => view.setUint8(7, 0x15)],
    ["mask not matching length", (view) => view.setUint8(7, 0x07)],
    ["digital mask not matching length", (view) => view.setUint16(8, 0, true)],
    ["reserved flags", (view) => view.setUint16(10, 0x4, true)],
    ["zero bins", (view) => view.setUint32(12, 0, true)],
    ["bin count not matching length", (view) => view.setUint32(12, 5, true)],
    ["empty window", (view) => view.setBigInt64(32, -10_000n, true)],
    ["scale NaN", (view) => view.setFloat32(40, Number.NaN, true)],
    ["channel index", (view) => view.setUint8(52, 1)],
    ["probe", (view) => view.setUint8(53, 2)],
    ["channel flags", (view) => view.setUint8(54, 0x4)],
    ["reserved byte", (view) => view.setUint8(55, 1)],
  ];
  it.each(broken)("rejects a frame with a bad %s", (_name, damage) => {
    const buffer = fixtureFrame();
    damage(new DataView(buffer));
    expect(decodeEnvelopeFrame(buffer)).toMatchObject({
      ok: false,
      error: { code: "InvalidFrame" },
    });
  });

  it("rejects truncated and padded frames", () => {
    for (const length of [0, 39, 127, 129]) {
      const bytes = new Uint8Array(length);
      bytes.set(new Uint8Array(fixtureFrame()).subarray(0, length));
      expect(decodeEnvelopeFrame(bytes.buffer).ok).toBe(false);
    }
  });
});

describe("envelope conversion", () => {
  const envelope: ApiWire.EnvelopeResponse = {
    capture_id: "c",
    t_start_ns: 0,
    t_end_ns: 100,
    bin_count: 2,
    sample_rate_hz: 1,
    analog: [
      {
        channel: "B",
        scale: {
          channel: "B",
          volts_per_count: 0.001,
          offset_volts: 1,
          range_mv: 2000,
          probe_attenuation: 10,
          coupling: "DC",
          clip_low: -1000,
          clip_high: 1000,
        },
        min_v: [0.5, 1.5],
        max_v: [1.5, 2],
      },
    ],
    // D2 stays low in both bins: it is present although it is never high.
    digital_envelope: { low_mask: [5, 4], high_mask: [2, 3], toggle_mask: [0, 1] },
  };

  it("produces volts with a unit scale, clipping, and the present digital pins", () => {
    const result = envelopeToPlotFrame(envelope, { triggerFired: true });
    if (!result.ok) {
      throw new Error(result.error.message);
    }
    const [trace] = result.value.analog;
    expect(Array.from(trace?.minMax ?? [])).toEqual([0.5, 1.5, 1.5, 2]);
    expect(trace).toMatchObject({
      voltsPerUnit: 1,
      offsetVolts: 0,
      probeAttenuation: 10,
      clipped: true,
    });
    expect(result.value.digital?.mask).toBe(7);
    expect(Array.from(result.value.digital?.lowHighToggle ?? [])).toEqual([5, 2, 0, 4, 3, 1]);
    expect(result.value.triggerFired).toBe(true);
  });

  it("rejects series that do not match bin_count", () => {
    expect(envelopeToPlotFrame({ ...envelope, bin_count: 3 }).ok).toBe(false);
  });
});
