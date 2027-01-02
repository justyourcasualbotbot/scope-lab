import { fileName, type Part } from "./download";
import { NEEDS_CAPTURE } from "./measure/model";
import { LEAVE_REFUSED, leaveBar } from "./unsaved_bar";
import {
  AGENT_NEEDS_CAPTURE,
  agentViewOn,
  copyReadings,
  VOLTAGE_NEEDS_CHANNEL,
  voltagePressed,
  ZOOM_NEEDS_CAPTURE,
  zoomIn,
  zoomOut,
} from "./view_controls";
import type { InspectorTab, WorkspaceModel } from "./workspace_model";

/**
 * What the command palette offers. The rules for why something cannot run are here too, so that
 * buttons, menus, and the palette say the same.
 */

export interface Command {
  readonly id: string;
  readonly label: string;
  /** Why it cannot run now. */
  readonly blocked?: string | undefined;
  /** Switched on, or the present choice. */
  readonly on?: boolean;
  /** Only shortcuts that exist. */
  readonly shortcut?: string;
  readonly run: () => void;
}

const isMac = (): boolean => /Mac|iPhone|iPad/.test(navigator.platform);
export const paletteShortcut = (): string => (isMac() ? "⌘K" : "Ctrl+K");

/** Why commands that need the oscilloscope are off. */
export function captureBlocked(ws: WorkspaceModel): string | undefined {
  if (!ws.online()) return "Not connected";
  if (ws.usbMissing()) return "Acquire USB first";
  return undefined;
}

export const lockedReason = (ws: WorkspaceModel): string | undefined =>
  ws.lockedByOther() ? "Someone else is in control" : undefined;

export const singleBlocked = (ws: WorkspaceModel): string | undefined =>
  captureBlocked(ws) ?? lockedReason(ws);

/** For taking and giving up control, and for the USB device. */
export const controlReason = (ws: WorkspaceModel): string | undefined =>
  ws.online() ? lockedReason(ws) : "Not connected";

export const usbName = (ws: WorkspaceModel): string =>
  ws.usbMissing() ? "Acquire USB" : "Release USB";

export const usbPending = (ws: WorkspaceModel): boolean =>
  ws.app.pending.isPending("usb_release") || ws.app.pending.isPending("usb_acquire");

/** Releasing asks first. */
export function pressUsb(ws: WorkspaceModel): void {
  if (ws.usbMissing()) void ws.acquireUsb();
  else ws.askRelease();
}

const TABS: readonly (readonly [InspectorTab, string])[] = [
  ["config", "HW Config"],
  ["measure", "Measure"],
  ["captures", "Captures"],
  ["log", "Agent Log"],
  ["json", "JSON"],
];

function deviceCommands(ws: WorkspaceModel): Command[] {
  const manual = ws.controlOwner() === "mine";
  const waiting = ws.waiting();
  return [
    {
      id: "run",
      label: ws.running() ? "Stop" : "Run",
      blocked: ws.running() ? undefined : captureBlocked(ws),
      run: ws.toggleRun,
    },
    {
      id: "single",
      label: waiting ? "Cancel Single" : "Single",
      blocked: !waiting
        ? singleBlocked(ws)
        : ws.app.capture.active()?.cancelling
          ? "Still working"
          : undefined,
      run: () => void ws.single(),
    },
    {
      id: "control",
      label: manual ? "Switch to Observe" : "Switch to Manual",
      blocked: controlReason(ws) ?? (manual && ws.config.dirty() ? LEAVE_REFUSED : undefined),
      run: () => void ws.setManual(!manual),
    },
    {
      id: "usb",
      label: usbName(ws),
      blocked: controlReason(ws) ?? (usbPending(ws) ? "Still working" : undefined),
      run: () => pressUsb(ws),
    },
  ];
}

function viewCommands(ws: WorkspaceModel): Command[] {
  const zoomable = ws.view.zoomable();
  const zoom = zoomable ? undefined : ZOOM_NEEDS_CAPTURE;
  const agent = agentViewOn(ws);
  return [
    ...(
      [
        ["mso", "MSO"],
        ["analog", "Analog"],
        ["digital", "Digital"],
      ] as const
    ).map(([value, label]) => ({
      id: `show-${value}`,
      label: `Show ${label}`,
      on: ws.filter() === value,
      run: () => void ws.setFilter(value),
    })),
    {
      id: "zoom-in",
      label: "Zoom in",
      blocked: zoom,
      shortcut: "+ on the plot",
      run: () => zoomIn(ws),
    },
    {
      id: "zoom-out",
      label: "Zoom out",
      blocked: zoom,
      shortcut: "− on the plot",
      run: () => zoomOut(ws),
    },
    { id: "fit", label: "Fit the whole capture", blocked: zoom, run: ws.view.fit },
    {
      id: "cursors-t",
      label: "Cursors T1 T2",
      on: ws.cursors.timeOn(),
      run: ws.cursors.toggleTime,
    },
    {
      id: "cursors-v",
      label: "Cursors V1 V2",
      on: voltagePressed(ws),
      blocked: ws.cursors.channels().length === 0 ? VOLTAGE_NEEDS_CHANNEL : undefined,
      run: ws.cursors.toggleVoltage,
    },
    { id: "view-full", label: "Full view", on: !agent, run: () => void ws.view.setMode("full") },
    {
      id: "view-agent",
      label: "Agent view",
      on: agent,
      blocked: zoomable ? undefined : AGENT_NEEDS_CAPTURE,
      run: () => void ws.view.setMode("agent"),
    },
  ];
}

function measureCommands(ws: WorkspaceModel): Command[] {
  const { measure } = ws;
  return (measure.plugins() ?? []).map((plugin) => {
    const loading = ws.source().kind === "capture" && ws.picture.error() === null;
    const reason = ws.view.zoomable()
      ? measure.blockedFor(plugin)
      : loading
        ? "The capture is still loading"
        : NEEDS_CAPTURE;
    return {
      id: `measure-${plugin.id}`,
      label: `Measure: ${plugin.name}`,
      blocked: reason ?? (measure.running() ? "A measurement is running" : undefined),
      run: () => {
        measure.choose(plugin.id);
        ws.showTab("measure");
        void measure.run();
      },
    };
  });
}

function settingCommands(ws: WorkspaceModel): Command[] {
  const draft = ws.config;
  const none = draft.dirty() ? undefined : "There are no changes";
  const busy = draft.applying() ? "Applying" : undefined;
  return [
    {
      id: "apply",
      label: "Apply changes",
      blocked: none ?? busy ?? draft.locked() ?? draft.incorrect() ?? undefined,
      run: () => void draft.apply().then(() => leaveBar(draft.dirty())),
    },
    {
      id: "discard",
      label: "Discard changes",
      blocked: none ?? busy,
      run: () => {
        draft.discard();
        leaveBar(draft.dirty());
      },
    },
  ];
}

function profileCommands(ws: WorkspaceModel): Command[] {
  const { profiles } = ws;
  const active = profiles.active()?.name;
  return profiles
    .list()
    .filter((profile) => profile.name !== active)
    .map(({ name }) => ({
      // Safe in a selector, and the same for a name whatever else changes.
      id: `profile-${encodeURIComponent(name)}`,
      label: `Load profile ${name}`,
      blocked: profiles.blocked() ?? undefined,
      run: () => profiles.choose(name),
    }));
}

function fileCommands(ws: WorkspaceModel): Command[] {
  const captureId = ws.picture.details()?.capture_id;
  const download = (part: Part, label: string): Command => ({
    id: `download-${part}`,
    label,
    blocked:
      captureId === undefined
        ? "No capture is on screen"
        : ws.downloads.busy(captureId, part)
          ? `${fileName({ captureId, part })} is downloading`
          : undefined,
    run: () => {
      if (captureId === undefined) return;
      // Progress and problems are shown there.
      ws.showTab("json");
      void ws.downloads.start(captureId, part);
    },
  });
  const nothing =
    ws.picture.readings().length === 0 &&
    ws.cursors.time() === null &&
    ws.cursors.voltage() === null;
  return [
    {
      id: "copy-readings",
      label: "Copy readings",
      blocked: nothing ? "There are no readings yet" : undefined,
      run: () => copyReadings(ws),
    },
    download("bin", "Download data (.bin)"),
    download("json", "Download description (.json)"),
  ];
}

export function commands(ws: WorkspaceModel): Command[] {
  return [
    ...deviceCommands(ws),
    ...viewCommands(ws),
    ...measureCommands(ws),
    ...TABS.map(([tab, label]) => ({
      id: `tab-${tab}`,
      label: `Open ${label}`,
      run: () => ws.showTab(tab),
    })),
    ...settingCommands(ws),
    ...profileCommands(ws),
    ...fileCommands(ws),
    { id: "theme", label: "Light or dark theme", run: ws.toggleTheme },
    {
      id: "live",
      label: "Back to live view",
      blocked: ws.routeCaptureId() === null ? "No saved capture is open" : undefined,
      run: ws.openLive,
    },
  ];
}

/** The commands whose words contain every typed word. */
export function matching(all: readonly Command[], query: string): Command[] {
  const words = query.toLowerCase().split(/\s+/).filter(Boolean);
  return all.filter((command) => {
    const label = command.label.toLowerCase();
    return words.every((word) => label.includes(word));
  });
}
