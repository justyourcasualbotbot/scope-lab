import { describe, expect, it } from "vitest";
import { stackedHeight } from "../../src/shell/stacked_height";

/** Readings, view bar, and margins that take 150 px of the plot zone. */
const room = (free: number) => ({ free, around: 150 });

describe("the inspector below the plot", () => {
  it("gets what it wants while there is room", () => {
    expect(stackedHeight(room(700), 260, false)).toBe(260);
  });

  it("gives way first, so that the plot keeps 182 px, down to 160", () => {
    expect(stackedHeight(room(560), 260, false)).toBe(228);
    expect(stackedHeight(room(450), 260, false)).toBe(160);
  });

  it("gives way further only so that the plot keeps 122 px", () => {
    expect(stackedHeight(room(420), 260, false)).toBe(148);
    expect(stackedHeight(room(200), 260, false)).toBe(0);
  });

  it("takes a chosen height as far as the plot can spare it", () => {
    expect(stackedHeight(room(560), 260, true)).toBe(260);
    expect(stackedHeight(room(560), 500, true)).toBe(288);
    expect(stackedHeight(room(700), 180, true)).toBe(180);
  });
});
