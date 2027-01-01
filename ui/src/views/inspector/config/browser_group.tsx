import { For, type JSX } from "solid-js";
import { Button } from "../../../ui-kit/index";
import { useWorkspace } from "../../workspace_model";
import { pinRange } from "./digital_group";
import { Check, Group } from "./fields";
import { NumberField } from "./number_field";

const PORTS = ["PORT0", "PORT1"] as const;
const ALL_PINS = 0xffff;

/** Choices that act at once and stay in this browser, so they work in Observe too. */
export function BrowserGroup(): JSX.Element {
  const ws = useWorkspace();
  const view = ws.app.ui.view;
  const hidden = (): number => view().hiddenDigitalMask;
  const setHidden = (mask: number): void => ws.app.ui.updateView({ hiddenDigitalMask: mask });
  return (
    <Group title="This browser only">
      <p class="text-xs text-text-muted">These act at once. Apply is not needed.</p>
      <NumberField
        name="Wait for Single"
        unit="s"
        placeholder="Default"
        step={1}
        number={ws.singleWait}
      />
      <div>
        <div class="flex flex-wrap items-center justify-between gap-control-gap">
          <span class="text-text-secondary">Digital rows shown</span>
          <span class="flex gap-control-gap">
            <Button class="min-w-control" onClick={() => setHidden(0)}>
              All
            </Button>
            <Button class="min-w-control" onClick={() => setHidden(ALL_PINS)}>
              None
            </Button>
          </span>
        </div>
        <For each={PORTS}>
          {(port) => (
            <fieldset class="mt-1 min-w-0">
              <legend class="text-xs text-text-muted">
                {port} {pinRange(port)}
              </legend>
              <div class="grid grid-cols-4 gap-x-2">
                <For each={Array.from({ length: 8 }, (_, i) => (port === "PORT0" ? i : 8 + i))}>
                  {(pin) => (
                    <Check
                      checked={(hidden() & (1 << pin)) === 0}
                      onChange={(shown) =>
                        setHidden(shown ? hidden() & ~(1 << pin) : hidden() | (1 << pin))
                      }
                    >
                      <span class="font-mono">D{pin}</span>
                    </Check>
                  )}
                </For>
              </div>
            </fieldset>
          )}
        </For>
      </div>
    </Group>
  );
}
