import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { describeError } from "../../src/state/index";
import { PREFERENCE_STORAGE_KEY } from "../../src/state/ui_config";
import { fixtureJson, flush, harness, uiConfig } from "./fakes";

beforeEach(() => vi.useFakeTimers());
afterEach(() => vi.useRealTimers());

describe("ui-config and preferences", () => {
  it("shows a degraded state and keeps safe values for a bad ui-config", async () => {
    const h = harness();
    h.daemon.routes["GET /api/v1/ui-config"] = () => ({
      body: {
        theme: "midnight",
        stream_max_fps: 30,
        surprise: 1,
        user_preference_whitelist: ["theme", "activity_log_limit"],
      },
    });
    h.app.start();
    await flush();
    expect(h.app.ui.degraded()).toBe(true);
    expect(h.app.ui.config()).toMatchObject({
      theme: "dark",
      stream_max_fps: 30,
      user_preference_whitelist: ["theme"],
    });
    expect(h.app.ui.problems().map((problem) => problem.key)).toEqual(
      expect.arrayContaining(["theme", "surprise", "user_preference_whitelist"]),
    );
  });

  it("accepts the limits of the schema and nothing beyond them", async () => {
    const start = async (values: Record<string, number>) => {
      const h = harness();
      h.daemon.routes["GET /api/v1/ui-config"] = () => ({ body: { ...uiConfig(), ...values } });
      h.app.start();
      await flush();
      return h.app.ui;
    };
    for (const [activity_log_limit, stream_max_fps] of [
      [100, 1],
      [10_000, 120],
    ] as const) {
      const ui = await start({ activity_log_limit, stream_max_fps });
      expect(ui.degraded()).toBe(false);
      expect(ui.config()).toMatchObject({ activity_log_limit, stream_max_fps });
    }
    for (const [activity_log_limit, stream_max_fps] of [
      [99, 0],
      [10_001, 121],
    ] as const) {
      const ui = await start({ activity_log_limit, stream_max_fps });
      expect(ui.degraded()).toBe(true);
      expect(ui.config()).toMatchObject({ activity_log_limit: 1000, stream_max_fps: 60 });
      expect(ui.problems().map((problem) => problem.key)).toEqual(
        expect.arrayContaining(["activity_log_limit", "stream_max_fps"]),
      );
    }
  });

  it("names unknown ui.json keys, and forgets them when the file is fixed", async () => {
    const h = harness();
    let unknown = ["colour", "zoom"];
    h.daemon.routes["GET /api/v1/ui-config"] = () => ({
      body: { ...uiConfig(), unknown_keys: unknown },
    });
    await h.live();
    expect(h.app.ui.degraded()).toBe(true);
    expect(h.app.ui.problems().map((problem) => problem.message)).toEqual([
      "config/ui.json has settings that scoped does not know: colour, zoom.",
    ]);

    unknown = [];
    h.sockets.current.event("config.changed", { target: "ui" });
    await flush();
    expect(h.app.ui.degraded()).toBe(false);
    expect(h.app.ui.problems()).toEqual([]);
  });

  it("applies valid stored preferences and reports and removes the others", async () => {
    const h = harness({
      storage: {
        [PREFERENCE_STORAGE_KEY]: JSON.stringify({
          theme: "light",
          ruler_units: "parsec",
          stream_max_fps: 1,
        }),
      },
    });
    expect(h.app.ui.config().theme).toBe("light");
    h.app.start();
    await flush();

    expect(h.app.ui.config()).toMatchObject({
      theme: "light",
      ruler_units: "auto",
      stream_max_fps: 60,
    });
    expect(h.app.ui.problems().map((problem) => [problem.origin, problem.key])).toEqual([
      ["preferences", "ruler_units"],
      ["preferences", "stream_max_fps"],
    ]);
    expect(h.app.ui.degraded()).toBe(false);
    expect(JSON.parse(h.storage.values.get(PREFERENCE_STORAGE_KEY) ?? "")).toEqual({
      theme: "light",
    });
    expect(h.app.ui.setPreference("theme", "blue" as never).ok).toBe(false);
  });

  it("survives unreadable storage", () => {
    const h = harness({ storage: { [PREFERENCE_STORAGE_KEY]: "{not json" } });
    expect(h.app.ui.config().theme).toBe("dark");
    expect(h.app.ui.problems()).toHaveLength(1);
  });

  it("clamps panel sizes to the window without forgetting the choice", () => {
    const h = harness();
    expect(h.app.ui.inspectorWidth()).toBe(392);
    h.app.ui.updateView({ inspectorWidthPx: 700, inspectorHeightPx: 600 });
    expect(h.app.ui.inspectorWidth()).toBe(700);
    h.page.resize(900, 640);
    expect(h.app.ui.inspectorWidth()).toBe(450);
    expect(h.app.ui.inspectorHeight()).toBe(448);
    h.page.resize(320, 640);
    expect(h.app.ui.inspectorWidth()).toBe(320);
    h.page.resize(1600, 900);
    expect(h.app.ui.inspectorWidth()).toBe(700);
    h.app.ui.updateView({ inspectorWidthPx: -5 });
    expect(h.app.ui.view().inspectorWidthPx).toBe(700);
  });
});

describe("error display", () => {
  it("names both usual causes of a capture that was not saved", () => {
    const error = { kind: "api", code: "PersistenceFailed", severity: "degraded", message: "" };
    expect(describeError(error as Parameters<typeof describeError>[0]).action).toBe(
      "Check the disk space and the folder permissions.",
    );
  });

  it("takes the severity from the wire and keeps the correlation ID", () => {
    const wire = fixtureJson("error_lock.json") as never as Parameters<typeof describeError>[0];
    for (const severity of ["recoverable", "degraded", "fatal"] as const) {
      expect(describeError({ ...wire, severity })).toMatchObject({
        title: "Someone else is in control",
        severity,
        correlationId: "corr-fixture-lock",
      });
    }
  });

  it("falls back for a code from a newer daemon, including prototype names", () => {
    for (const code of ["QuantumFlux", "toString"]) {
      expect(describeError({ kind: "api", code, severity: "fatal", message: "raw" })).toMatchObject(
        { title: "Something went wrong", code, detail: "raw", severity: "fatal" },
      );
    }
  });
});
