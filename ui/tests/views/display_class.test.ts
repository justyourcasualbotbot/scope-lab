import { describe, expect, it } from "vitest";
import { displayClassFor } from "../../src/shell/display_class";

describe("display class", () => {
  it.each([
    [2560, 1080, "1"],
    [1600, 900, "1"],
    [1599, 900, "2"],
    [1280, 720, "2"],
    [1279, 800, "3a"],
    [900, 640, "3a"],
    [900, 900, "3a"],
    [899, 700, "3b"],
    [900, 901, "3b"],
    [1080, 1920, "3b"],
    [1700, 2000, "3b"],
    [640, 900, "3b"],
    [639, 900, "4"],
    [320, 640, "4"],
    // Narrow windows are only "sideways" when they are wider than high.
    [400, 450, "4"],
    [600, 501, "4"],
    [600, 500, "5"],
    [800, 480, "5"],
    [1280, 500, "5"],
    [1280, 501, "2"],
  ])("%i x %i is Class %s", (width, height, expected) => {
    expect(displayClassFor(width, height)).toBe(expected);
  });
});
