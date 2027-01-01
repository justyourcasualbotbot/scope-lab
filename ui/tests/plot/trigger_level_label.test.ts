import { describe, expect, it } from "vitest";
import { drawOverlay } from "../../src/ui-kit/plot/draw_overlay";
import { layoutLanes } from "../../src/ui-kit/plot/lane_layout";
import type { PlotScene } from "../../src/ui-kit/plot/plot_geometry";

const lanes = {
  analog: [{ channel: "A" as const, tag: "A", minVolts: -1, maxVolts: 1 }],
  digital: [],
};
const scene: PlotScene = {
  layout: layoutLanes(400, 200, lanes, false),
  lanes,
  tokens: {
    channels: { A: "#ff0000", B: "#000000", C: "#000000", D: "#000000" },
    background: "#000000",
    cursor: "#ffffff",
  } as PlotScene["tokens"],
  scale: 1,
  deviceWidth: 400,
  deviceHeight: 200,
  font: "11px monospace",
  charWidth: 7,
  scrollTop: 0,
  view: { tStartNs: 0, tEndNs: 1000 },
  agentWindow: null,
};

describe("voltage beside T", () => {
  it("is drawn on its own background after the cursor lines", () => {
    const drawn: string[] = [];
    const context = new Proxy({ canvas: { width: 400, height: 200 } } as Record<string, unknown>, {
      get: (target, name: string) =>
        name in target
          ? target[name]
          : (...args: unknown[]) => {
              drawn.push(name === "fillText" ? String(args[0]) : `${name} ${target["fillStyle"]}`);
            },
    }) as unknown as CanvasRenderingContext2D;
    drawOverlay(context, scene, {
      trigger: {
        kind: "analog",
        channel: "A",
        levelVolts: 0,
        locked: false,
        unsaved: true,
        note: undefined,
      },
      showTriggerLevel: false,
      voltage: { channel: "A", v1Volts: 0, v2Volts: 0.5 },
      cursors: { t1Ns: 200, t2Ns: 800 },
    });
    const label = drawn.findIndex((entry) => entry.endsWith(" V"));
    expect(label).toBeGreaterThan(drawn.lastIndexOf("T2"));
    expect(drawn[label - 1]).toBe("fillRect #000000");
  });
});
