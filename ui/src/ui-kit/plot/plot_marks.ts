import type { OverlayState } from "./draw_overlay";
import type {
  CursorId,
  PlotCallbacks,
  PlotCursors,
  TriggerMarker,
  VoltageCursors,
} from "./plot_types";

/**
 * Everything on the overlay that the user can move. Keeps the values, and reports a change that
 * the user made once per display frame.
 */
export class PlotMarks implements OverlayState {
  cursors: PlotCursors | null = null;
  voltage: VoltageCursors | null = null;
  trigger: TriggerMarker | null = null;
  showTriggerLevel = false;
  private readonly moved = new Set<CursorId | "trigger">();

  constructor(private readonly changed: () => void) {}

  setCursors(cursors: PlotCursors | null): void {
    const current = this.cursors;
    if (cursors?.t1Ns !== current?.t1Ns || cursors?.t2Ns !== current?.t2Ns) {
      this.cursors = cursors;
      this.changed();
    }
  }

  setVoltage(voltage: VoltageCursors | null): void {
    const current = this.voltage;
    if (
      voltage?.channel !== current?.channel ||
      voltage?.v1Volts !== current?.v1Volts ||
      voltage?.v2Volts !== current?.v2Volts
    ) {
      this.voltage = voltage;
      this.changed();
    }
  }

  setTrigger(trigger: TriggerMarker | null): void {
    if (trigger !== this.trigger) {
      this.trigger = trigger;
      this.changed();
    }
  }

  /** Time in ns of T1 and T2, volts of V1 and V2; null while that pair is off. */
  value(id: CursorId): number | null {
    if (id === "T1") return this.cursors?.t1Ns ?? null;
    if (id === "T2") return this.cursors?.t2Ns ?? null;
    if (id === "V1") return this.voltage?.v1Volts ?? null;
    return this.voltage?.v2Volts ?? null;
  }

  move(id: CursorId, value: number): void {
    const current = this.value(id);
    if (current === null || current === value) {
      return;
    }
    const { cursors, voltage } = this;
    if ((id === "T1" || id === "T2") && cursors !== null) {
      this.cursors = { ...cursors, [id === "T1" ? "t1Ns" : "t2Ns"]: value };
    } else if (voltage !== null) {
      this.voltage = { ...voltage, [id === "V1" ? "v1Volts" : "v2Volts"]: value };
    }
    this.moved.add(id);
    this.changed();
  }

  moveTriggerLevel(levelVolts: number): void {
    if (this.trigger?.kind === "analog" && this.trigger.levelVolts !== levelVolts) {
      this.trigger = { ...this.trigger, levelVolts };
      this.moved.add("trigger");
      this.changed();
    }
  }

  setLevelLine(visible: boolean): void {
    if (visible !== this.showTriggerLevel) {
      this.showTriggerLevel = visible;
      this.changed();
    }
  }

  report(callbacks: PlotCallbacks): void {
    // All values first: the page answers each call by handing the values back, and it does not know
    // yet about the next cursor.
    const moved = [...this.moved].map((id) => ({
      id,
      value: id === "trigger" ? null : this.value(id),
    }));
    this.moved.clear();
    for (const { id, value } of moved) {
      if (id === "trigger") {
        if (this.trigger?.kind === "analog") {
          callbacks.onTriggerLevelChange?.(this.trigger.levelVolts);
        }
      } else if (value !== null) {
        callbacks.onCursorMove?.(id, value);
      }
    }
  }
}
