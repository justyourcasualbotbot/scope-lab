import { type Accessor, createMemo } from "solid-js";
import type { TriggerMarker } from "../ui-kit/plot/index";
import { LEVEL } from "./config_effective";
import { firstPin, isAnalog } from "./config_fields";
import type { WorkspaceModel } from "./workspace_model";

const NAME = "Trigger marker";

/**
 * Marker `T` shows the trigger of the settings form, saved or not. On a capture it is there to set
 * the level for the next one, so only with Manual: the capture does not record its own level.
 */
export function createTriggerMarker(ws: WorkspaceModel): Accessor<TriggerMarker | null> {
  const draft = ws.config;

  function note(onCapture: boolean): string | undefined {
    if (ws.lockedByOther()) return `${NAME}. Locked: someone else is in control.`;
    if (ws.controlOwner() === "none") return `${NAME}. Switch to Manual to move it.`;
    if (!draft.editable()) return `${NAME}. Locked for the moment.`;
    return onCapture ? `${NAME} for the next capture` : undefined;
  }

  return createMemo(
    (): TriggerMarker | null => {
      const config = draft.config();
      if (config === null || config.trigger.mode === "none") return null;
      const { source, threshold_v: levelVolts, digital_pin: pin } = config.trigger;
      const onCapture = ws.source().kind === "capture";
      if (onCapture && ws.controlOwner() !== "mine") return null;
      const first = firstPin(source);
      if (first !== null) {
        const bit = pin ?? first;
        const next = onCapture ? " for the next capture" : "";
        return {
          kind: "digital",
          bit,
          note: `${NAME}${next} on D${bit}. Choose the pin under HW Config.`,
        };
      }
      if (!isAnalog(source)) return null;
      return {
        kind: "analog",
        channel: source,
        levelVolts,
        locked: !draft.editable(),
        unsaved: draft.edited(LEVEL),
        note: note(onCapture),
      };
    },
    null,
    { equals: (a, b) => JSON.stringify(a) === JSON.stringify(b) },
  );
}
