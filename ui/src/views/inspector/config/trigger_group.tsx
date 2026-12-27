import {
  createEffect,
  createMemo,
  createUniqueId,
  type JSX,
  Match,
  on,
  Show,
  Switch,
} from "solid-js";
import type { CommonWire } from "../../../types/index";
import { levelKeyStep } from "../../../ui-kit/plot/index";
import { firstPin, isAnalog, type LevelLimits, levelLimits } from "../../config_fields";
import { formatVoltSetting } from "../../format";
import { useWorkspace } from "../../workspace_model";
import { Group, Problem, Row, Select } from "./fields";
import { NumberField } from "./number_field";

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
            <Row name="Mode" for={ids.mode}>
              <Select
                class="w-32"
                id={ids.mode}
                value={current().mode}
                options={caps()?.trigger_modes ?? [current().mode]}
                text={(mode) => MODE[mode]}
                onChange={(mode) => ws.config.set({ "trigger.mode": mode })}
              />
            </Row>
            <Row name="Edge" for={ids.edge}>
              <Select
                class="w-32"
                id={ids.edge}
                disabled={current().mode === "none"}
                value={current().direction}
                options={caps()?.trigger_directions ?? [current().direction]}
                text={(edge) => EDGE[edge]}
                onChange={(edge) => ws.config.set({ "trigger.direction": edge })}
              />
            </Row>
            <Level />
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
          <Row name="Pin" for={id}>
            <Select
              class="w-32"
              id={id}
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
            {(range) => <LevelSlider limits={range()} step={step()} disabled={off()} />}
          </Show>
          <Problem id={`${id}-note`} text={ws.config.levelNote()} tone="note" />
        </div>
      </Match>
    </Switch>
  );
}

/**
 * The steps are made here, not by the browser: it would only take levels that are whole steps, and
 * the thumb would stand beside a typed level.
 */
function LevelSlider(props: {
  readonly limits: LevelLimits;
  readonly step: number;
  readonly disabled: boolean;
}): JSX.Element {
  const ws = useWorkspace();
  let slider: HTMLInputElement | undefined;
  const level = (): number => ws.config.config()?.trigger.threshold_v ?? 0;
  const show = (): void => {
    if (slider !== undefined) slider.value = String(level());
  };
  // Again with new limits: the browser may have moved the thumb into the old ones.
  createEffect(on([level, () => props.limits], show));

  function move(volts: number, step: number): void {
    ws.config.setLevel(volts, step);
    // The draft may have the same level as before, and then nothing else puts the thumb back.
    show();
  }

  function onKeyDown(event: KeyboardEvent): void {
    const { min, max } = props.limits;
    const steps = {
      ArrowUp: 1,
      ArrowRight: 1,
      ArrowDown: -1,
      ArrowLeft: -1,
      PageUp: 10,
      PageDown: -10,
    };
    const count = steps[event.key as keyof typeof steps] as number | undefined;
    const target =
      event.key === "Home"
        ? min
        : event.key === "End"
          ? max
          : count && level() + count * props.step * (event.shiftKey ? 10 : 1);
    if (target === undefined || event.ctrlKey || event.metaKey || event.altKey) return;
    event.preventDefault();
    move(target, 1e-6);
  }

  return (
    <input
      ref={slider}
      type="range"
      class="scope-level-slider"
      aria-label="Trigger level"
      aria-valuetext={formatVoltSetting(level())}
      disabled={props.disabled}
      min={props.limits.min}
      max={props.limits.max}
      step="any"
      onInput={(event) => move(event.currentTarget.valueAsNumber, props.step)}
      onKeyDown={onKeyDown}
    />
  );
}
