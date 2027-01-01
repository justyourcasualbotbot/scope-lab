import type { MenuItem } from "../ui-kit/index";
import { readingsText } from "./cursor_readings";
import { ZOOM_STEP } from "./plot_view_state";
import type { WorkspaceModel } from "./workspace_model";

/** What the view bar and, on phones, the `…` menu offer. Both use the same words. */

export const ZOOM_NEEDS_CAPTURE = "Zoom works on a capture. Press Single or Stop.";
export const AGENT_NEEDS_CAPTURE = "The Agent view works on a capture. Press Single or Stop.";
export const VOLTAGE_NEEDS_CHANNEL = "V1 and V2 need an analog channel on screen.";

export const zoomIn = (ws: WorkspaceModel): void => ws.view.zoomBy(1 / ZOOM_STEP);
export const zoomOut = (ws: WorkspaceModel): void => ws.view.zoomBy(ZOOM_STEP);
export const agentViewOn = (ws: WorkspaceModel): boolean => ws.view.displayMode() === "agent";
export const voltagePressed = (ws: WorkspaceModel): boolean =>
  ws.cursors.voltageOn() && ws.cursors.channels().length > 0;

export function copyReadings(ws: WorkspaceModel): void {
  void ws.copy(
    readingsText(
      ws.picture.readings(),
      ws.cursors.time(),
      ws.cursors.voltage(),
      ws.app.ui.config().ruler_units,
    ),
  );
}

/**
 * Phones have no room for Copy beside the readings, nor for the agent mark in the view bar; held
 * sideways, they have no view bar at all.
 */
export function viewMenuItems(ws: WorkspaceModel): MenuItem[] {
  const copy: MenuItem = { label: "Copy readings", onSelect: () => copyReadings(ws) };
  const removeMark: MenuItem[] =
    ws.view.mark() === null
      ? []
      : [{ label: "Remove the agent mark", onSelect: ws.view.removeMark }];
  if (ws.displayClass() === "4") return [copy, ...removeMark];
  if (ws.displayClass() !== "5") return [];

  const zoomable = ws.view.zoomable();
  const zoom = (label: string, onSelect: () => void): MenuItem => ({
    label,
    onSelect,
    disabled: !zoomable,
  });
  const channels = ws.cursors.channels();
  const items: MenuItem[] = [
    copy,
    zoom("Zoom in", () => zoomIn(ws)),
    zoom("Zoom out", () => zoomOut(ws)),
    {
      ...zoom("Fit the whole capture", ws.view.fit),
      note: zoomable ? undefined : ZOOM_NEEDS_CAPTURE,
    },
    {
      label: "Cursors T1 T2",
      toggle: true,
      checked: ws.cursors.timeOn(),
      onSelect: ws.cursors.toggleTime,
    },
    {
      label: "Cursors V1 V2",
      toggle: true,
      checked: voltagePressed(ws),
      disabled: channels.length === 0,
      note: channels.length === 0 ? VOLTAGE_NEEDS_CHANNEL : undefined,
      onSelect: ws.cursors.toggleVoltage,
    },
    {
      label: "Agent view",
      toggle: true,
      checked: agentViewOn(ws),
      disabled: !zoomable,
      onSelect: () => ws.view.setMode(agentViewOn(ws) ? "full" : "agent"),
    },
  ];
  // The entries that come and go are last, so that the others keep their place.
  const voltage = ws.cursors.voltage();
  if (voltage !== null && channels.length > 1) {
    items.push(
      ...channels.map((channel) => ({
        label: `V1 V2 on channel ${channel}`,
        checked: voltage.channel === channel,
        onSelect: () => ws.cursors.selectChannel(channel),
      })),
    );
  }
  items.push(...removeMark);
  return items;
}
