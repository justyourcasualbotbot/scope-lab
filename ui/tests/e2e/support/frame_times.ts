import { expect, type Page } from "@playwright/test";
import {
  type LayerName,
  PLOT_STATS_KEY,
  type PlotStats,
} from "../../../src/ui-kit/plot/plot_stats";

export interface FrameReport {
  /** Canvas pixels per CSS pixel: shows that the wanted density was really drawn. */
  readonly density: number;
  readonly durationMs: number;
  /** New pictures that reached the screen, per second. */
  readonly drawnPerSecond: number;
  readonly displayFrames: number;
  readonly intervalP50: number;
  readonly intervalP95: number;
  readonly drawP50: number;
  readonly drawP95: number;
  readonly drawMax: number;
  readonly redraws: Readonly<Record<LayerName, number>>;
  readonly framesReceived: number;
  readonly framesDrawn: number;
  readonly framesDropped: number;
}

export interface FrameLimits {
  readonly intervalP95: number;
  readonly drawP95: number;
  /** For a live view. */
  readonly minDrawnPerSecond?: number;
  /**
   * For a live view on a machine whose display rate is not steady: the drawn part of the pictures
   * that the display could have shown, with 60 sent per second. `framesReceived` is no measure for
   * that, because late pictures are dropped before the plot counts them.
   */
  readonly minDrawnShare?: number;
}

interface Recording {
  readonly startedMs: number;
  readonly intervals: number[];
  readonly draws: number[];
  readonly before: PlotStats;
  running: boolean;
}

type RecordingWindow = Window & { plotRecording?: Recording };

/** Runs `action` while recording every display frame of the page that shows the plot. */
export async function recordFrames(page: Page, action: () => Promise<void>): Promise<FrameReport> {
  await startRecording(page);
  await action();
  return stopRecording(page);
}

/** The plot's counters, or null before there is a plot. */
export function plotStats(page: Page): Promise<PlotStats | null> {
  return page.evaluate((key) => {
    const host = document.querySelector("[data-scope-plot]");
    return host === null ? null : (Reflect.get(host, Symbol.for(key)) as PlotStats);
  }, PLOT_STATS_KEY);
}

async function startRecording(page: Page): Promise<void> {
  await expect.poll(async () => (await plotStats(page))?.framesDrawn ?? 0).toBeGreaterThan(0);
  // Loading fonts and compiling are not part of the measurement.
  await page.evaluate(async () => {
    await document.fonts.ready;
  });
  await page.waitForTimeout(300);
  await page.evaluate((key) => {
    const host = document.querySelector("[data-scope-plot]") as Element;
    const stats = Reflect.get(host, Symbol.for(key)) as PlotStats;
    const total = (): number =>
      stats.layers.grid.totalMs + stats.layers.traces.totalMs + stats.layers.overlay.totalMs;
    const recording: Recording = {
      startedMs: performance.now(),
      intervals: [],
      draws: [],
      before: structuredClone(stats),
      running: true,
    };
    (window as RecordingWindow).plotRecording = recording;
    let lastTime = -1;
    let lastTotal = total();
    const sample = (time: number): void => {
      if (!recording.running) {
        return;
      }
      const currentTotal = total();
      if (lastTime >= 0) {
        recording.intervals.push(time - lastTime);
        recording.draws.push(currentTotal - lastTotal);
      }
      lastTime = time;
      lastTotal = currentTotal;
      requestAnimationFrame(sample);
    };
    requestAnimationFrame(sample);
  }, PLOT_STATS_KEY);
}

async function stopRecording(page: Page): Promise<FrameReport> {
  return page.evaluate((key) => {
    const recording = (window as RecordingWindow).plotRecording as Recording;
    recording.running = false;
    const host = document.querySelector("[data-scope-plot]") as Element;
    const stats = Reflect.get(host, Symbol.for(key)) as PlotStats;
    const { before } = recording;
    const quantile = (values: readonly number[], q: number): number => {
      const sorted = [...values].sort((a, b) => a - b);
      return sorted[Math.min(sorted.length - 1, Math.floor(q * sorted.length))] ?? 0;
    };
    const redraws = (layer: LayerName): number =>
      stats.layers[layer].redraws - before.layers[layer].redraws;
    const canvas = host.querySelector("canvas") as HTMLCanvasElement;
    const durationMs = performance.now() - recording.startedMs;
    return {
      density: canvas.width / canvas.getBoundingClientRect().width,
      durationMs,
      drawnPerSecond: ((stats.framesDrawn - before.framesDrawn) * 1000) / durationMs,
      displayFrames: recording.intervals.length,
      intervalP50: quantile(recording.intervals, 0.5),
      intervalP95: quantile(recording.intervals, 0.95),
      drawP50: quantile(recording.draws, 0.5),
      drawP95: quantile(recording.draws, 0.95),
      drawMax: quantile(recording.draws, 1),
      redraws: {
        grid: redraws("grid"),
        traces: redraws("traces"),
        overlay: redraws("overlay"),
      },
      framesReceived: stats.framesReceived - before.framesReceived,
      framesDrawn: stats.framesDrawn - before.framesDrawn,
      framesDropped: stats.framesDropped - before.framesDropped,
    };
  }, PLOT_STATS_KEY);
}

/** Every limit the report breaks, in words. Empty when the plot is smooth. */
export function findSlowness(report: FrameReport, limits: FrameLimits): string[] {
  const problems: string[] = [];
  if (report.displayFrames < 20) {
    problems.push(`only ${report.displayFrames} display frames recorded`);
  }
  if (report.drawP95 > limits.drawP95) {
    problems.push(`draw work p95 ${report.drawP95.toFixed(1)} ms > ${limits.drawP95} ms`);
  }
  if (report.intervalP95 > limits.intervalP95) {
    problems.push(
      `frame interval p95 ${report.intervalP95.toFixed(1)} ms > ${limits.intervalP95} ms`,
    );
  }
  return [...problems, ...findMissingPictures(report, limits)];
}

/** The limits about how many pictures were drawn that the report breaks. */
export function findMissingPictures(report: FrameReport, limits: FrameLimits): string[] {
  const problems: string[] = [];
  if (limits.minDrawnPerSecond !== undefined && report.drawnPerSecond < limits.minDrawnPerSecond) {
    problems.push(
      `only ${report.drawnPerSecond.toFixed(1)} pictures drawn per second, ` +
        `need ${limits.minDrawnPerSecond}`,
    );
  }
  if (limits.minDrawnShare !== undefined) {
    const possible = Math.min(report.displayFrames, (report.durationMs * 60) / 1000);
    const share = report.framesDrawn / Math.max(1, possible);
    if (share < limits.minDrawnShare) {
      problems.push(
        `drew ${(share * 100).toFixed(0)} % of the possible pictures, ` +
          `need ${limits.minDrawnShare * 100} %`,
      );
    }
  }
  return problems;
}

export function describeReport(name: string, report: FrameReport): string {
  const ms = (value: number): string => value.toFixed(1);
  const { redraws } = report;
  return (
    `${name}: drawn ${report.drawnPerSecond.toFixed(1)}/s, ` +
    `interval p50/p95 ${ms(report.intervalP50)}/${ms(report.intervalP95)} ms, ` +
    `draw p50/p95/max ${ms(report.drawP50)}/${ms(report.drawP95)}/${ms(report.drawMax)} ms, ` +
    `redraws grid/traces/overlay ${redraws.grid}/${redraws.traces}/${redraws.overlay}, ` +
    `display frames ${report.displayFrames}, ` +
    `frames received/drawn/dropped ${report.framesReceived}/${report.framesDrawn}/${report.framesDropped}`
  );
}
