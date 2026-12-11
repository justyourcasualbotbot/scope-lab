export * from "./generated/index";

export type ThemeMode = "dark" | "light";

export type ViewMode = "full" | "agent";

export type ControlMode = "observe" | "manual";

export interface UiBuildMetadata {
  readonly appName: string;
  readonly uiVersion: string;
  readonly contractVersion: string;
}
