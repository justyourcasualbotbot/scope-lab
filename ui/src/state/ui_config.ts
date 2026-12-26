import { createSignal } from "solid-js";
import { err, ok, type Result } from "ws-error-typescript";
import { clientError } from "../client/index";
import type { ApiWire, ClientError } from "../types/index";
import type { KeyValueStorage } from "./env";

export type UiConfig = ApiWire.UiConfigResponse;
export type PreferenceKey = ApiWire.UiUserPreferenceKey;
export type UserPreferences = Pick<UiConfig, PreferenceKey>;

export interface ConfigProblem {
  readonly origin: "ui-config" | "preferences";
  readonly key: string;
  readonly message: string;
}

export const PREFERENCE_STORAGE_KEY = "scope-lab.prefs";

export const DEFAULT_UI_CONFIG: UiConfig = {
  schema_version: "0.1.0",
  theme: "dark",
  default_view_mode: "full",
  activity_log_limit: 1000,
  stream_max_fps: 60,
  ruler_units: "auto",
  activity_log_collapsed: false,
  unknown_keys: [],
  user_preference_whitelist: [
    "theme",
    "default_view_mode",
    "ruler_units",
    "activity_log_collapsed",
  ],
};

const oneOf =
  (...values: string[]) =>
  (value: unknown): boolean =>
    typeof value === "string" && values.includes(value);
const integerIn =
  (min: number, max: number) =>
  (value: unknown): boolean =>
    typeof value === "number" && Number.isInteger(value) && value >= min && value <= max;

const PREFERENCES = {
  theme: oneOf("dark", "light"),
  default_view_mode: oneOf("full", "agent"),
  ruler_units: oneOf("auto", "ns", "us", "ms", "s"),
  activity_log_collapsed: (value) => typeof value === "boolean",
} satisfies Record<PreferenceKey, (value: unknown) => boolean>;

const FIELDS = {
  ...PREFERENCES,
  schema_version: (value) => typeof value === "string",
  // The same limits as in `schemas/api.schema.json`.
  activity_log_limit: integerIn(100, 10_000),
  stream_max_fps: integerIn(1, 120),
  unknown_keys: (value) => Array.isArray(value) && value.every((key) => typeof key === "string"),
  user_preference_whitelist: (value) => Array.isArray(value),
} satisfies Record<keyof UiConfig, (value: unknown) => boolean>;

function isPreferenceKey(key: unknown): key is PreferenceKey {
  return typeof key === "string" && Object.hasOwn(PREFERENCES, key);
}

/** Validates `/api/v1/ui-config`. Bad or unknown entries are reported, never used. */
export function parseUiConfig(raw: Readonly<Record<string, unknown>>): {
  readonly config: UiConfig;
  readonly problems: ConfigProblem[];
} {
  const problems: ConfigProblem[] = [];
  const report = (key: string, message: string): void => {
    problems.push({ origin: "ui-config", key, message });
  };
  const config: Record<string, unknown> = { ...DEFAULT_UI_CONFIG };
  for (const [key, value] of Object.entries(raw)) {
    if (!Object.hasOwn(FIELDS, key)) {
      report(key, "Unknown setting; ignored.");
    } else if (!FIELDS[key as keyof UiConfig](value)) {
      report(key, "Invalid value; the built-in default is used.");
    } else {
      config[key] = value;
    }
  }
  for (const key of Object.keys(FIELDS)) {
    if (!Object.hasOwn(raw, key)) {
      report(key, "Missing; the built-in default is used.");
    }
  }
  const unknown = config["unknown_keys"] as string[];
  if (unknown.length > 0) {
    report(
      "unknown_keys",
      `config/ui.json has settings that scoped does not know: ${unknown.join(", ")}.`,
    );
  }
  const whitelist = config["user_preference_whitelist"] as unknown[];
  for (const key of whitelist.filter((entry) => !isPreferenceKey(entry))) {
    report("user_preference_whitelist", `Unknown preference '${String(key)}'; ignored.`);
  }
  config["user_preference_whitelist"] = whitelist.filter(isPreferenceKey);
  return { config: config as unknown as UiConfig, problems };
}

/** Server settings, with the whitelisted choices this browser stored on top. */
export function createUiSettings(storage: KeyValueStorage | null) {
  const [server, setServer] = createSignal<UiConfig>(DEFAULT_UI_CONFIG);
  const [configProblems, setConfigProblems] = createSignal<readonly ConfigProblem[]>([]);
  const [preferenceProblems, setPreferenceProblems] = createSignal<readonly ConfigProblem[]>([]);
  const [stored, setStored] = createSignal<Readonly<Record<string, unknown>>>(read());

  function reportPreference(key: string, message: string): void {
    setPreferenceProblems((current) => [
      ...current.filter((problem) => problem.key !== key),
      { origin: "preferences", key, message },
    ]);
  }

  function read(): Record<string, unknown> {
    let text: string | null = null;
    try {
      text = storage?.getItem(PREFERENCE_STORAGE_KEY) ?? null;
      const value: unknown = text === null ? {} : JSON.parse(text);
      if (typeof value === "object" && value !== null && !Array.isArray(value)) {
        return value as Record<string, unknown>;
      }
    } catch {
      // Reported below.
    }
    if (text !== null) {
      reportPreference(PREFERENCE_STORAGE_KEY, "Stored preferences are unreadable; discarded.");
      write({});
    }
    return {};
  }

  function write(value: Record<string, unknown>): void {
    try {
      if (Object.keys(value).length === 0) {
        storage?.removeItem(PREFERENCE_STORAGE_KEY);
      } else {
        storage?.setItem(PREFERENCE_STORAGE_KEY, JSON.stringify(value));
      }
    } catch {
      reportPreference(PREFERENCE_STORAGE_KEY, "This browser cannot store preferences.");
    }
  }

  function allowed(key: string, value: unknown, config: UiConfig): key is PreferenceKey {
    return (
      isPreferenceKey(key) &&
      config.user_preference_whitelist.includes(key) &&
      PREFERENCES[key](value)
    );
  }

  function effective(): UiConfig {
    const config = server();
    const chosen = Object.entries(stored()).filter(([key, value]) => allowed(key, value, config));
    return { ...config, ...Object.fromEntries(chosen) };
  }

  return {
    /** What views use: server value, or the stored preference. */
    effective,
    server,
    problems: (): readonly ConfigProblem[] => [...configProblems(), ...preferenceProblems()],
    /** True while the served `ui-config` is partly unusable. */
    degraded: (): boolean => configProblems().length > 0,

    /** Takes a fresh `ui-config` body and drops stored values it does not allow. */
    applyServerConfig(raw: Readonly<Record<string, unknown>>): void {
      const { config, problems } = parseUiConfig(raw);
      setServer(config);
      setConfigProblems(problems);
      const kept: Record<string, unknown> = {};
      let changed = false;
      for (const [key, value] of Object.entries(stored())) {
        if (allowed(key, value, config)) {
          kept[key] = value;
        } else {
          changed = true;
          reportPreference(key, "Stored preference is not allowed or invalid; discarded.");
        }
      }
      if (changed) {
        setStored(kept);
        write(kept);
      }
    },

    reportRejectedConfig(key: string, message: string): void {
      setConfigProblems((current) => [
        ...current.filter((problem) => problem.key !== key),
        { origin: "ui-config", key, message },
      ]);
    },

    setPreference<K extends PreferenceKey>(
      key: K,
      value: UserPreferences[K] | null,
    ): Result<void, ClientError> {
      const next = { ...stored() };
      if (value === null) {
        delete next[key];
      } else if (allowed(key, value, server())) {
        next[key] = value;
      } else {
        const message = `The preference '${key}' cannot be changed to this value.`;
        reportPreference(key, message);
        return err(clientError("api", "PreferenceRejected", message));
      }
      setStored(next);
      write(next);
      setPreferenceProblems((current) => current.filter((problem) => problem.key !== key));
      return ok();
    },
  };
}
