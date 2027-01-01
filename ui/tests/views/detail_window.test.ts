import { expect, it } from "vitest";
import { sameSamples } from "../../src/views/detail";

it("asks for the same samples as the agent got, whatever the sample interval", () => {
  const wrong: number[][] = [];
  const origin = -1234;
  for (const rate of [1e9, 5e8, 1.3e8, 1.25e8, 6.25e7, 7e6, 3e6]) {
    const step = 1e9 / rate;
    const at = (index: number): number => origin + Math.round(index * step);
    const metadata = { t_start_ns: origin, t_end_ns: at(4999), sample_interval_ns: step };
    for (let first = 0; first < 4950; first += 1) {
      const last = first + 1 + (first % 41);
      const asked = sameSamples({ tStartNs: at(first), tEndNs: at(last) }, metadata);
      // As `resolve_sample_slice_bounds` of the daemon.
      const from = Math.floor((asked.tStartNs - origin) / step);
      const to = Math.ceil((asked.tEndNs - origin) / step);
      if (from !== first || to !== last) wrong.push([rate, first, last, from, to]);
    }
  }
  expect(wrong.slice(0, 5)).toEqual([]);
});
