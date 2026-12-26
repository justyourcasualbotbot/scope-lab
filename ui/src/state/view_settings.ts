import { createSignal } from "solid-js";
import type { KeyValueStorage, PageEnv } from "./env";

export const VIEW_STORAGE_KEY = "scope-lab.view";

/** Blueprint §2 and §4: choices that act at once and stay in this browser. */
export interface ViewSettings {
  /** Inspector at the side. Null: never resized. */
  readonly inspectorWidthPx: number | null;
  /** Inspector below the plot. Null: never resized. */
  readonly inspectorHeightPx: number | null;
  /** How long Single waits for the trigger. Null: the daemon default. */
  readonly singleTimeoutMs: number | null;
  /** Bit k hides the row of pin Dk. */
  readonly hiddenDigitalMask: number;
  readonly readingsCollapsed: boolean;
}

const DEFAULTS: ViewSettings = {
  inspectorWidthPx: null,
  inspectorHeightPx: null,
  singleTimeoutMs: null,
  hiddenDigitalMask: 0,
  readingsCollapsed: false,
};

const positive = (value: unknown): boolean =>
  typeof value === "number" && Number.isFinite(value) && value > 0;

const VALID = {
  inspectorWidthPx: positive,
  inspectorHeightPx: positive,
  singleTimeoutMs: (value) => positive(value) && Number.isInteger(value),
  hiddenDigitalMask: (value) =>
    typeof value === "number" && Number.isInteger(value) && value >= 0 && value <= 0xffff,
  readingsCollapsed: (value) => typeof value === "boolean",
} satisfies Record<keyof ViewSettings, (value: unknown) => boolean>;

const MIN_SIDE_WIDTH = 340;
const DEFAULT_SIDE_WIDTH = 392;
const MIN_BELOW_HEIGHT = 200;
const MAX_BELOW_FRACTION = 0.7;

const clamp = (value: number, min: number, max: number): number =>
  Math.round(Math.min(max, Math.max(min, value)));

export function createViewSettings(storage: KeyValueStorage | null, page: PageEnv) {
  const [settings, setSettings] = createSignal<ViewSettings>(read());
  const [viewport, setViewport] = createSignal(page.viewport());
  const stopResize = page.onResize(() => setViewport(page.viewport()));

  function read(): ViewSettings {
    const result: Record<string, unknown> = { ...DEFAULTS };
    try {
      const raw: unknown = JSON.parse(storage?.getItem(VIEW_STORAGE_KEY) ?? "{}");
      for (const [key, value] of Object.entries(raw ?? {})) {
        if (Object.hasOwn(VALID, key) && VALID[key as keyof ViewSettings](value)) {
          result[key] = value;
        }
      }
    } catch {
      // Unreadable layout settings are not worth a message; defaults apply.
    }
    return result as unknown as ViewSettings;
  }

  return {
    settings,
    viewport,
    /** Ignores invalid values. The stored size is kept; clamping happens on read. */
    update(change: Partial<ViewSettings>): void {
      const next: Record<string, unknown> = { ...settings() };
      for (const [key, value] of Object.entries(change)) {
        const valid = value === null || VALID[key as keyof ViewSettings]?.(value);
        if (valid) {
          next[key] = value;
        }
      }
      setSettings(next as unknown as ViewSettings);
      try {
        storage?.setItem(VIEW_STORAGE_KEY, JSON.stringify(next));
      } catch {
        // The choice still holds for this session.
      }
    },
    /** Width of a side inspector that fits the window: 340 px to half of it. */
    inspectorWidth(): number {
      const { width } = viewport();
      const wanted = settings().inspectorWidthPx ?? DEFAULT_SIDE_WIDTH;
      return Math.min(width, clamp(wanted, MIN_SIDE_WIDTH, Math.max(MIN_SIDE_WIDTH, width / 2)));
    },
    /** Height of an inspector below the plot: 46 %, or 40 % on phones. */
    inspectorHeight(): number {
      const { width, height } = viewport();
      const wanted = settings().inspectorHeightPx ?? height * (width < 640 ? 0.4 : 0.46);
      const max = height * MAX_BELOW_FRACTION;
      return clamp(wanted, Math.min(MIN_BELOW_HEIGHT, max), max);
    },
    dispose: stopResize,
  };
}
