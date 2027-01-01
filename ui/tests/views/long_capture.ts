import { type Call, type harness, metadata } from "../contract/fakes";

/** A capture of 100 000 samples, 10 ns apart, long enough to zoom in. */
const SAMPLE_NS = 10;
export const WHOLE = { tStartNs: -100_000, tEndNs: 899_990 };

const scale = (channel: string) => ({
  channel,
  volts_per_count: 0.001,
  offset_volts: 0,
  range_mv: 2000,
  probe_attenuation: 10,
  coupling: "DC",
  clip_low: -32000,
  clip_high: 32000,
});

/** As the daemon answers: at most one bin per sample. */
export function envelopeRoute(call: Call) {
  const number = (name: string, fallback: number): number =>
    Number(call.query.get(name) ?? fallback);
  const start = number("t_start_ns", WHOLE.tStartNs);
  const end = number("t_end_ns", WHOLE.tEndNs);
  const samples = Math.floor((end - start) / SAMPLE_NS) + 1;
  const bins = Math.min(number("bins", 1200), samples);
  const series = (value: number) => Array.from({ length: bins }, () => value);
  return {
    body: {
      capture_id: call.path.split("/").at(-2),
      t_start_ns: start,
      t_end_ns: end,
      bin_count: bins,
      sample_rate_hz: 1e8,
      analog: ["A", "B"].map((channel) => ({
        channel,
        scale: scale(channel),
        min_v: series(-1),
        max_v: series(1),
      })),
    },
  };
}

export function serveLongCapture(
  { daemon }: { daemon: ReturnType<typeof harness>["daemon"] },
  id = "cap-long",
) {
  daemon.routes[`GET /api/v1/captures/${id}`] = () => ({
    body: {
      metadata: {
        ...metadata(id),
        sample_rate_hz: 1e8,
        sample_interval_ns: SAMPLE_NS,
        num_samples: 100_000,
        t_start_ns: WHOLE.tStartNs,
        t_end_ns: WHOLE.tEndNs,
        analog_scales: [scale("A"), scale("B")],
      },
      capture_id: id,
      persisted: true,
      in_ram: true,
      temporary: false,
    },
  });
  daemon.routes[`GET /api/v1/captures/${id}/envelope`] = envelopeRoute;
}
