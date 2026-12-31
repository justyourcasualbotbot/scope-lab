import { createMemo, createUniqueId, For, type JSX, Match, Show, Switch } from "solid-js";
import { Button } from "../../../ui-kit/index";
import type { MeasurePlugin, MeasureRange } from "../../measure/model";
import { optionText, paramLabel, paramUnit } from "../../measure/plugins";
import { isChannelField, type ParamField } from "../../measure/schema";
import { useWorkspace } from "../../workspace_model";
import { CONTROL, Row, Select } from "../config/fields";
import { NumberField } from "../config/number_field";

/** The range, the inputs that are usually needed, and the rest under "More options". */
export function MeasureInputs(): JSX.Element {
  const ws = useWorkspace();
  const { measure } = ws;
  const plugin = (): MeasurePlugin | null => measure.plugin();
  /** Names only, so that a field stays while its value and its neighbours change. */
  const names = (main: boolean): string[] => {
    const current = plugin();
    if (current === null) return [];
    const order = measure.first(current);
    return current.fields
      .filter((param) => order.includes(param.name) === main && measure.takes(current, param.name))
      .map((param) => param.name)
      .sort((a, b) => order.indexOf(a) - order.indexOf(b));
  };
  // By plugin and name: another plugin's field of the same name is another field.
  const keys = (main: boolean): string[] => names(main).map((name) => `${plugin()?.id}\n${name}`);
  const fieldFor = (key: string): JSX.Element => {
    const [id = "", name = ""] = key.split("\n");
    const param = measure
      .plugins()
      ?.find((candidate) => candidate.id === id)
      ?.fields.find((candidate) => candidate.name === name);
    return param === undefined ? null : <Input plugin={id} param={param} />;
  };
  const main = createMemo(() => keys(true));
  const more = createMemo(() => keys(false));
  return (
    <div class="scope-form flex flex-col gap-control-gap">
      <RangeChoice />
      <For each={main()}>{fieldFor}</For>
      <Show when={more().length > 0}>
        <details
          data-testid="measure-more"
          open={measure.moreOpen()}
          onToggle={(event) => measure.setMoreOpen(event.currentTarget.open)}
        >
          {/* Not a flex box: that would drop the arrow. */}
          <summary class="min-h-control w-fit cursor-pointer content-center text-text-secondary">
            More options
          </summary>
          <div class="flex flex-col gap-control-gap pt-1">
            <For each={more()}>{fieldFor}</For>
          </div>
        </details>
      </Show>
    </div>
  );
}

function RangeChoice(): JSX.Element {
  const ws = useWorkspace();
  const { measure, cursors } = ws;
  const name = createUniqueId();
  const noteId = createUniqueId();
  const off = (): boolean => cursors.time() === null;
  const choice = (value: MeasureRange, label: string): JSX.Element => (
    <label class="flex min-h-control cursor-pointer items-center gap-2 has-disabled:cursor-not-allowed has-disabled:opacity-60">
      <input
        type="radio"
        name={name}
        class="size-4 flex-none accent-(--scope-accent)"
        checked={measure.range() === value}
        disabled={value === "cursors" && off()}
        aria-describedby={value === "cursors" && off() ? noteId : undefined}
        onChange={() => measure.setRange(value)}
      />
      {label}
    </label>
  );
  return (
    <fieldset class="min-w-0">
      <legend class="text-text-secondary">Range</legend>
      <div class="flex flex-wrap gap-x-4">
        {choice("whole", "Whole capture")}
        {choice("cursors", "T1 to T2")}
      </div>
      <Show when={off()}>
        <div class="flex flex-wrap items-center gap-x-3 gap-y-control-gap">
          <p id={noteId} class="text-xs text-text-muted">
            T1 to T2 needs the time cursors.
          </p>
          <Button onClick={cursors.toggleTime}>Switch T1 T2 on</Button>
        </div>
      </Show>
    </fieldset>
  );
}

/** One input of the schema. Choosing "Default" sends nothing. */
function Input(props: { readonly plugin: string; readonly param: ParamField }): JSX.Element {
  const ws = useWorkspace();
  const { measure } = ws;
  const id = createUniqueId();
  const { plugin, param } = props;
  const label = paramLabel(param.name);
  const note = (): string | null => param.help;
  const value = () => measure.userValue(plugin, param.name);
  const current = (): MeasurePlugin | undefined =>
    measure.plugins()?.find((candidate) => candidate.id === plugin);
  const main = (): boolean => {
    const found = current();
    return found !== undefined && measure.first(found).includes(param.name);
  };
  const channel = measure.isMainChannel(param);
  /** Under "More options" the daemon's words say what the input does. */
  const help = (): JSX.Element => (
    <Show when={!main() && note()}>
      {(text) => <p class="-mt-1 text-xs text-text-muted">{text()}</p>}
    </Show>
  );

  return (
    <Switch>
      <Match when={param.kind === "enum" && param}>
        {(field) => {
          const channels = isChannelField(field());
          /** "": nothing is sent. */
          const options = (): (string | number)[] => {
            const all = channels
              ? field().options.filter((option) => measure.channels().includes(option as string))
              : [...field().options];
            // What is shown is sent, so the channel to measure has no "Default".
            return channel || field().required ? all : ["", ...all];
          };
          const selected = (): string | number => {
            const found = current();
            if (channel) return (found && measure.channelFor(found, field())) ?? "";
            const preset = field().required ? field().fallback : null;
            const own = (value() ?? preset) as string | number | null;
            return own !== null && options().includes(own) ? own : "";
          };
          const text = (option: string | number): string => {
            if (option !== "") return optionText(param.name, option);
            const fallback = field().fallback;
            return fallback === null
              ? "Not set"
              : `Default (${optionText(param.name, fallback as string)})`;
          };
          return (
            <>
              <Row name={label} for={id}>
                <Select
                  id={id}
                  value={selected()}
                  options={options()}
                  text={text}
                  disabled={channel && options().length === 0}
                  onChange={(next) =>
                    measure.setValue(plugin, param.name, next === "" ? null : next)
                  }
                />
              </Row>
              {help()}
            </>
          );
        }}
      </Match>
      <Match when={param.kind === "number" && param}>
        {(field) => {
          const { name, rule, fallback } = field();
          // Outside the JSX: a condition there creates a computation on every read.
          const step = rule.integer || name.endsWith("_pct") ? 1 : 0.1;
          return (
            <>
              <NumberField
                name={label}
                number={measure.number(plugin, field())}
                step={step}
                start={typeof fallback === "number" ? fallback : undefined}
                unit={paramUnit(name)}
                placeholder={fallback === null ? "auto" : String(fallback)}
              />
              {help()}
            </>
          );
        }}
      </Match>
      <Match when={param.kind === "boolean"}>
        <Row name={label} for={id}>
          <select
            id={id}
            class={`${CONTROL} pr-1 pl-2`}
            onChange={(event) => {
              const chosen = event.currentTarget.value;
              measure.setValue(plugin, param.name, chosen === "" ? null : chosen === "true");
            }}
          >
            <option value="" selected={value() === null}>
              Default
            </option>
            <option value="true" selected={value() === true}>
              Yes
            </option>
            <option value="false" selected={value() === false}>
              No
            </option>
          </select>
        </Row>
        {help()}
      </Match>
      <Match when={param.kind === "pins" && param}>
        {(field) => <Pins plugin={plugin} label={label} name={param.name} allowed={field().pins} />}
      </Match>
    </Switch>
  );
}

/** D0 to D15 as switches. None switched on means all pins that were captured. */
function Pins(props: {
  readonly plugin: string;
  readonly name: string;
  readonly label: string;
  readonly allowed: readonly number[];
}): JSX.Element {
  const ws = useWorkspace();
  const { measure } = ws;
  const shown = (): number[] => props.allowed.filter((pin) => measure.pins().includes(pin));
  const chosen = (): readonly number[] =>
    (measure.userValue(props.plugin, props.name) as readonly number[] | null) ?? [];
  /** Marked pins that this capture has; others are not sent. */
  const marked = (): number => shown().filter((pin) => chosen().includes(pin)).length;
  const toggle = (pin: number): void => {
    const next = chosen().includes(pin)
      ? chosen().filter((other) => other !== pin)
      : [...chosen(), pin].sort((a, b) => a - b);
    measure.setValue(props.plugin, props.name, next.length > 0 ? next : null);
  };
  return (
    <fieldset class="min-w-0">
      <legend class="text-text-secondary">{props.label}</legend>
      <Show
        when={shown().length > 0}
        fallback={<p class="text-xs text-text-muted">This capture has no digital pins.</p>}
      >
        <div class="grid grid-cols-[repeat(auto-fill,minmax(max(2.75rem,var(--scope-control-size)),1fr))] gap-1">
          <For each={shown()}>
            {(pin) => (
              <button
                type="button"
                class="h-control cursor-pointer rounded-control border border-border-control font-mono text-xs text-text-secondary aria-pressed:border-accent aria-pressed:font-semibold aria-pressed:text-accent aria-pressed:underline aria-pressed:decoration-2 aria-pressed:underline-offset-4"
                aria-pressed={chosen().includes(pin)}
                onClick={() => toggle(pin)}
              >
                D{pin}
              </button>
            )}
          </For>
        </div>
        <p class="mt-1 text-xs text-text-muted">
          {marked() === 0 ? "All captured pins are measured." : "Only the marked pins."}
        </p>
      </Show>
    </fieldset>
  );
}
