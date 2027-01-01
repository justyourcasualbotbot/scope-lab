// @vitest-environment happy-dom
import { beforeAll, describe, expect, it, vi } from "vitest";
import type { PlotFrame } from "../../src/types/index";
import { TracePainter } from "../../src/ui-kit/plot/draw_traces";
import { layoutLanes } from "../../src/ui-kit/plot/lane_layout";
import type { PlotScene } from "../../src/ui-kit/plot/plot_geometry";

/**
 * Where the loaded detail ends, the picture of the whole capture goes on. There is no canvas in the
 * test DOM, so this one only remembers which pixels have ink.
 */
const WIDTH = 400;
const HEIGHT = 200;

interface Box {
  readonly x: number;
  readonly y: number;
  readonly width: number;
  readonly height: number;
}

function inkCanvas() {
  const ink = new Uint8Array(WIDTH * HEIGHT);
  const clips: Box[] = [{ x: 0, y: 0, width: WIDTH, height: HEIGHT }];
  let path: Box | null = null;
  const fill = (value: number, box: Box, clipped = true): void => {
    const clip = clipped ? (clips.at(-1) as Box) : box;
    const right = Math.min(WIDTH, box.x + box.width, clip.x + clip.width);
    const bottom = Math.min(HEIGHT, box.y + box.height, clip.y + clip.height);
    for (let y = Math.max(0, box.y, clip.y); y < bottom; y++) {
      for (let x = Math.max(0, box.x, clip.x); x < right; x++) {
        ink[y * WIDTH + x] = value;
      }
    }
  };
  const context = {
    canvas: { width: WIDTH, height: HEIGHT },
    fillStyle: "#000000",
    save: () => clips.push(clips.at(-1) as Box),
    restore: () => clips.pop(),
    beginPath: () => {
      path = null;
    },
    rect: (x: number, y: number, width: number, height: number) => {
      path = { x, y, width, height };
    },
    clip: () => {
      if (path !== null) clips[clips.length - 1] = path;
    },
    fillRect: (x: number, y: number, width: number, height: number) =>
      fill(1, { x, y, width, height }),
    clearRect: (x: number, y: number, width: number, height: number) =>
      fill(0, { x, y, width, height }),
    // Ignores the clip and replaces what is there, as the real one does.
    putImageData: (
      image: ImageData,
      dx: number,
      dy: number,
      dirtyX: number,
      dirtyY: number,
      dirtyWidth: number,
      dirtyHeight: number,
    ) => {
      for (let y = dirtyY; y < dirtyY + dirtyHeight; y++) {
        for (let x = dirtyX; x < dirtyX + dirtyWidth; x++) {
          const alpha = image.data[4 * (y * image.width + x) + 3] ?? 0;
          fill(alpha > 0 ? 1 : 0, { x: dx + x, y: dy + y, width: 1, height: 1 }, false);
        }
      }
    },
    fillText: () => {},
  };
  return { ink, context: context as unknown as CanvasRenderingContext2D };
}

beforeAll(() => {
  vi.stubGlobal(
    "ImageData",
    class {
      readonly data: Uint8ClampedArray;
      constructor(
        readonly width: number,
        readonly height: number,
      ) {
        this.data = new Uint8ClampedArray(4 * width * height);
      }
    },
  );
});

const lanes = {
  analog: [{ channel: "A" as const, tag: "A", minVolts: -1, maxVolts: 1 }],
  digital: [{ bit: 0, label: "D0" }],
};
const layout = layoutLanes(WIDTH, HEIGHT, lanes, false);
const scene: PlotScene = {
  layout,
  lanes,
  tokens: {
    channels: { A: "#ff0000", B: "#000000", C: "#000000", D: "#000000" },
    digital: "#ffffff",
    warning: "#ffff00",
    background: "#000000",
  } as PlotScene["tokens"],
  scale: 1,
  deviceWidth: WIDTH,
  deviceHeight: HEIGHT,
  font: "11px monospace",
  charWidth: 7,
  scrollTop: 0,
  view: { tStartNs: 0, tEndNs: 1000 },
  agentWindow: null,
};

/** A flat analog level and a digital level. */
function frame(
  tStartNs: number,
  tEndNs: number,
  volts: number,
  high: boolean,
  clipped = false,
): PlotFrame {
  const binCount = (tEndNs - tStartNs) / 10;
  return {
    tStartNs,
    tEndNs,
    binCount,
    triggerFired: false,
    analog: [
      {
        channel: "A",
        minMax: new Float32Array(2 * binCount).fill(volts),
        voltsPerUnit: 1,
        offsetVolts: 0,
        probeAttenuation: 1,
        clipped,
      },
    ],
    digital: {
      mask: 1,
      lowHighToggle: Uint16Array.from({ length: 3 * binCount }, (_, index) =>
        index % 3 === (high ? 1 : 0) ? 1 : 0,
      ),
    },
  };
}

function draw(whole: PlotFrame, detail: PlotFrame | null) {
  const { ink, context } = inkCanvas();
  new TracePainter().draw(context, scene, whole, detail, "full");
  const left = layout.plotLeft;
  const columns = layout.plotRight - left;
  /** The rows with ink in the column of a time, between two heights. */
  const rows = (tNs: number, from: number, to: number): number[] => {
    const x = left + Math.floor((tNs / 1000) * columns);
    const found: number[] = [];
    for (let y = from; y < to; y++) {
      if (ink[y * WIDTH + x] === 1) found.push(y);
    }
    return found;
  };
  const [analog, digital] = [layout.analog[0], layout.digital[0]];
  if (analog === undefined || digital === undefined) throw new Error("no lanes");
  const top = layout.lanesTop;
  return {
    analog: (tNs: number) => rows(tNs, top + analog.signalTop, top + analog.signalBottom),
    digital: (tNs: number) => rows(tNs, top + digital.top, top + digital.top + digital.height),
    /** The tag band, where the word CLIPPED stands. */
    badge: () => {
      const found = [...Array(WIDTH).keys()].filter(
        (x) => ink[(top + analog.top + 5) * WIDTH + x] === 1,
      );
      return found.length;
    },
    everyColumn: () =>
      [...Array(columns).keys()].every(
        (column) => rows((column * 1000) / columns + 0.5, top, layout.lanesBottom).length > 0,
      ),
  };
}

describe("detail over the whole capture", () => {
  // High level and top of the lane outside; the detail is low, at the bottom.
  const whole = frame(0, 1000, 0.5, true);
  const detail = frame(300, 700, -0.5, false);
  const alone = (only: PlotFrame) => draw(only, null);

  it("shows only the detail where it is, and only the whole around it, without a gap", () => {
    const both = draw(whole, detail);
    const coarse = alone(whole);
    const fine = alone(frame(0, 1000, -0.5, false));
    expect(coarse.analog(500)).not.toEqual(fine.analog(500));
    for (const tNs of [305, 500, 695]) {
      expect(both.analog(tNs), `analog ${tNs}`).toEqual(fine.analog(tNs));
      expect(both.digital(tNs), `digital ${tNs}`).toEqual(fine.digital(tNs));
    }
    for (const tNs of [100, 290, 710, 900]) {
      expect(both.analog(tNs), `analog ${tNs}`).toEqual(coarse.analog(tNs));
      expect(both.digital(tNs), `digital ${tNs}`).toEqual(coarse.digital(tNs));
    }
    expect(both.everyColumn()).toBe(true);
  });

  it("marks a clipped channel also where the detail covers it", () => {
    const clipped = frame(0, 1000, 1, true, true);
    // From the left edge, under the badge.
    const covered = draw(clipped, frame(0, 600, -0.5, false));
    expect(covered.badge()).toBeGreaterThan(20);
    expect(draw(whole, frame(0, 600, -0.5, false)).badge()).toBe(0);
    // The clipped level is the edge of the lane, on both sides of the seam.
    expect(covered.analog(800)).toEqual(alone(clipped).analog(800));
  });

  it("draws nothing around a detail that stands alone", () => {
    const only = draw(whole, { ...detail, standsAlone: true });
    for (const tNs of [100, 290, 710, 900]) {
      expect(only.analog(tNs), `analog ${tNs}`).toEqual([]);
      expect(only.digital(tNs), `digital ${tNs}`).toEqual([]);
    }
    expect(only.analog(500)).toEqual(alone(detail).analog(500));
    // Also when it is out of view altogether, and no badge of the whole capture stays.
    const away = draw(frame(0, 1000, 1, true, true), {
      ...frame(2000, 2400, -0.5, false),
      standsAlone: true,
    });
    expect(away.analog(500)).toEqual([]);
    expect(away.badge()).toBe(0);
  });

  it("draws the detail alone when it covers everything", () => {
    const covered = draw(whole, frame(0, 1000, -0.5, false));
    expect(covered.analog(500)).toEqual(alone(detail).analog(500));
    expect(covered.everyColumn()).toBe(true);
  });
});
