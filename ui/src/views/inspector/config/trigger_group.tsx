import { createMemo, createUniqueId, type JSX, Match, Show, Switch } from "solid-js";
import type { CommonWire } from "../../../types/index";
import { levelKeyStep } from "../../../ui-kit/plot/index";
import { firstPin, isAnalog, type LevelLimits, levelLimits } from "../../config_fields";
import { formatVoltSetting } from "../../format";
import { roundTo, writeNumber } from "../../number_text";
import { useWorkspace } from "../../workspace_model";
import { Group, Problem, Row, Select } from "./fields";
import { NumberField } from "./number_field";
import { Slider } from "./slider";

const MODE = { auto: "Auto", normal: "Normal", single: "Single", none: "None" } as const;
const EDGE = { rising: "Rising", falling: "Falling", either: "Either" } as const;

export function TriggerGroup(props: { readonly disabled: boolean }): JSX.Element {
  const ws = useWorkspace();
  const ids = { source: createUniqueId(), mode: createUniqueId(), edge: createUniqueId() };
  const trigger = (): CommonWire.TriggerConfig | undefined => ws.config.config()?.trigger;
  const caps = ws.app.device.capabilities;
  return (
    <Group title="Trigger" disabled={props.disabled}>
      <Show when={trigger()}>
        {(current) => (
          <>
            <Row
              name="Source"
              for={ids.source}
              problem={ws.config.problems()["trigger.source"]}
              problemId={`${ids.source}-problem`}
            >
              <Select
                class="w-32"
                id={ids.source}
                aria-describedby={`${ids.source}-problem`}
                aria-invalid={ws.config.problems()["trigger.source"] !== undefined}
                value={current().source}
                options={caps()?.trigger_sources ?? [current().source]}
                text={(source) => (isAnalog(source) ? `Channel ${source}` : source)}
                onChange={(source) => ws.config.set({ "trigger.source": source })}
              />
            </Row>
            <Row
              name="Mode"
              for={ids.mode}
              problem={ws.config.problems()["trigger.mode"]}
              problemId={`${ids.mode}-problem`}
            >
              <Select
                class="w-32"
                id={ids.mode}
                aria-describedby={`${ids.mode}-problem`}
                aria-invalid={ws.config.problems()["trigger.mode"] !== undefined}
                value={current().mode}
                options={caps()?.trigger_modes ?? [current().mode]}
                text={(mode) => MODE[mode]}
                onChange={(mode) => ws.config.set({ "trigger.mode": mode })}
              />
            </Row>
            <Row
              name="Edge"
              for={ids.edge}
              problem={ws.config.problems()["trigger.direction"]}
              problemId={`${ids.edge}-problem`}
            >
              <Select
                class="w-32"
                id={ids.edge}
                aria-describedby={`${ids.edge}-problem`}
                aria-invalid={ws.config.problems()["trigger.direction"] !== undefined}
                disabled={current().mode === "none"}
                value={current().direction}
                options={caps()?.trigger_directions ?? [current().direction]}
                text={(edge) => EDGE[edge]}
                onChange={(edge) => ws.config.set({ "trigger.direction": edge })}
              />
            </Row>
            <Level />
            <Position />
            <Show when={current().mode === "auto"}>
              <NumberField
                name="Trigger by itself after"
                unit="ms"
                step={10}
                number={ws.config.number("trigger.auto_trigger_ms")}
                problem={ws.config.problems()["trigger.auto_trigger_ms"]}
              />
            </Show>
          </>
        )}
      </Show>
    </Group>
  );
}

/** The level in volts, or for a digital port its pin. */
function Level(): JSX.Element {
  const ws = useWorkspace();
  const id = createUniqueId();
  const trigger = () => ws.config.config()?.trigger;
  const off = (): boolean => trigger()?.mode === "none";
  const port = createMemo(() => {
    const source = trigger()?.source;
    return source === "PORT0" || source === "PORT1" ? source : null;
  });
  const limits = createMemo((): LevelLimits | null => {
    const config = ws.config.config();
    return config === null ? null : levelLimits(config);
  });
  const step = (): number => {
    const range = limits();
    return range === null ? 0.01 : levelKeyStep(range.max - range.min);
  };
  return (
    <Switch>
      <Match when={port()}>
        {(source) => (
          <Row
            name="Pin"
            for={id}
            problem={ws.config.problems()["trigger.digital_pin"]}
            problemId={`${id}-problem`}
          >
            <Select
              class="w-32"
              id={id}
              aria-describedby={`${id}-problem`}
              aria-invalid={ws.config.problems()["trigger.digital_pin"] !== undefined}
              disabled={off()}
              value={trigger()?.digital_pin ?? firstPin(source()) ?? 0}
              options={Array.from({ length: 8 }, (_, pin) => (firstPin(source()) ?? 0) + pin)}
              text={(pin) => `D${pin}`}
              onChange={(pin) => ws.config.set({ "trigger.digital_pin": pin })}
            />
          </Row>
        )}
      </Match>
      <Match when={true}>
        <div class="min-w-0">
          <Row name="Level">
            <NumberField
              bare
              class="w-28"
              name="Trigger level in volts"
              unit="V"
              step={step()}
              number={ws.config.number("trigger.threshold_v")}
              problem={ws.config.problems()["trigger.threshold_v"]}
              disabled={off()}
              noteId={`${id}-note`}
            />
          </Row>
          <Show when={limits()}>
            {(range) => (
              <Slider
                label="Trigger level"
                value={trigger()?.threshold_v ?? 0}
                valueText={formatVoltSetting(trigger()?.threshold_v ?? 0)}
                min={range().min}
                max={range().max}
                step={step()}
                disabled={off()}
                onMove={ws.config.setLevel}
              />
            )}
          </Show>
          <Problem id={`${id}-note`} text={ws.config.levelNote()} tone="note" />
        </div>
      </Match>
    </Switch>
  );
}

/**
 * Where `t = 0` lies in the capture: 0 % at the left edge, 100 % at the right. It moves the time
 * axis in mode `None` too, so it is never off.
 */
function Position(): JSX.Element {
  const ws = useWorkspace();
  const id = createUniqueId();
  const percent = (): number => roundTo((ws.config.config()?.pre_trigger_ratio ?? 0) * 100, 1e-6);
  const note = (): string => {
    const zero = ws.config.config()?.trigger.mode === "none" ? "time zero" : "the trigger";
    return `${writeNumber(percent())} % of the capture is before ${zero}`;
  };
  return (
    <div class="min-w-0">
      <Row name="Position">
        <NumberField
          bare
          class="w-28"
          name="Trigger position in percent"
          unit="%"
          step={1}
          number={ws.config.number("pre_trigger_ratio")}
          problem={ws.config.problems().pre_trigger_ratio}
          noteId={`${id}-note`}
        />
      </Row>
      <Slider
        label="Trigger position"
        value={percent()}
        valueText={note()}
        min={0}
        max={100}
        step={1}
        onMove={(value, grid) => {
          const kept = Math.min(100, Math.max(0, roundTo(value, grid)));
          ws.config.set({ pre_trigger_ratio: roundTo(kept / 100, 1e-8) });
        }}
      />
      <p id={`${id}-note`} class="text-xs text-text-muted">
        {note()}
      </p>
    </div>
  );
}
