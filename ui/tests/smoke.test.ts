import { createMemo, createRoot, createSignal } from "solid-js";
import { describe, expect, it } from "vitest";
import {
  createErrorDisplayMap,
  err,
  isErr,
  isOk,
  makeError,
  ok,
  type Result,
  type WsError,
} from "ws-error-typescript";
import type { ControlMode, ThemeMode, UiBuildMetadata, ViewMode } from "../src/types/index";

type SmokeErrorCode = "Disconnected" | "CaptureTimeout";

describe("ws-error-typescript smoke", () => {
  it("constructs and narrows ok/err Result values", () => {
    const success: Result<number, WsError<SmokeErrorCode>> = ok(42);
    expect(isOk(success)).toBe(true);
    expect(isErr(success)).toBe(false);
    if (isOk(success)) {
      expect(success.value).toBe(42);
    }

    const failure: Result<number, WsError<SmokeErrorCode>> = err(
      makeError("CaptureTimeout", "Timed out waiting for trigger", "AcquisitionSystem"),
    );
    expect(isOk(failure)).toBe(false);
    expect(isErr(failure)).toBe(true);
    if (isErr(failure)) {
      expect(failure.error.code).toBe("CaptureTimeout");
      expect(failure.error.message).toBe("Timed out waiting for trigger");
      expect(failure.error.source).toBe("AcquisitionSystem");
    }
  });

  it("resolves known codes and falls back cleanly for unknown error codes", () => {
    const displayMap = createErrorDisplayMap<SmokeErrorCode>({
      entries: {
        Disconnected: {
          title: "Stream disconnected",
          message: "Reconnecting to oscilloscope daemon.",
        },
        CaptureTimeout: {
          title: "Capture timed out",
          message: "No trigger event arrived before the deadline.",
        },
      },
      fallback: (error) => ({
        title: "Something went wrong",
        message: `Unexpected error (${error.code})`,
      }),
    });

    expect(displayMap.has("Disconnected")).toBe(true);
    expect(displayMap.resolve(makeError("Disconnected")).title).toBe("Stream disconnected");

    const unknownError = makeError("UnknownBackendCode", "Raw detail");
    expect(displayMap.has(unknownError.code)).toBe(false);
    expect(displayMap.resolve(unknownError)).toEqual({
      title: "Something went wrong",
      message: "Unexpected error (UnknownBackendCode)",
    });
  });
});

describe("SolidJS reactivity smoke", () => {
  it("tracks signal updates through memos inside a reactive root", () => {
    createRoot((dispose) => {
      const [theme, setTheme] = createSignal<ThemeMode>("dark");
      const [mode, setMode] = createSignal<ControlMode>("observe");
      const [view, setView] = createSignal<ViewMode>("full");
      const summary = createMemo(() => `${theme()}:${mode()}:${view()}`);

      expect(summary()).toBe("dark:observe:full");

      setTheme("light");
      setMode("manual");
      setView("agent");
      expect(summary()).toBe("light:manual:agent");

      dispose();
    });
  });

  it("validates pure UI metadata contract shape", () => {
    const meta: UiBuildMetadata = {
      appName: "scope-lab",
      uiVersion: "0.1.0",
      contractVersion: "0.1.0",
    };
    expect(meta.appName).toBe("scope-lab");
    expect(meta.contractVersion).toBe("0.1.0");
  });
});
