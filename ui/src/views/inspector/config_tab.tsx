import { type JSX, Match, Show, Switch } from "solid-js";
import { Button, FourState, StateMessage } from "../../ui-kit/index";
import { leaveBar } from "../unsaved_bar";
import { useWorkspace } from "../workspace_model";
import { AnalogGroup } from "./config/analog_group";
import { BrowserGroup } from "./config/browser_group";
import { DigitalGroup } from "./config/digital_group";
import { ProfileGroup } from "./config/profile_group";
import { TimeGroup } from "./config/time_group";
import { TriggerGroup } from "./config/trigger_group";
import { TabBody } from "./tab_body";

/** The settings form. What is between the profile and "This browser only" waits for Apply. */
export function ConfigTab(): JSX.Element {
  const ws = useWorkspace();
  const ready = (): boolean => ws.config.config() !== null;
  const off = (): boolean => !ws.config.editable();

  /** Enter in a field applies; the browser-only fields have nothing to apply. */
  function onKeyDown(event: KeyboardEvent): void {
    const field = event.target as HTMLElement;
    if (event.key === "Enter" && !event.isComposing && field.matches("[data-number]")) {
      event.preventDefault();
      // The field is off while applying, which drops the focus: give it back, unless it moved on.
      void ws.config.apply().then(() => {
        if (document.activeElement !== document.body) return;
        if (field.isConnected) field.focus();
        else leaveBar(false);
      });
    }
  }

  return (
    <TabBody>
      <FourState
        phase={ready() ? "data" : ws.online() ? "error" : "loading"}
        loading="Loading the settings"
        empty={null}
        error={
          <StateMessage title="No settings">The daemon did not send its settings.</StateMessage>
        }
      >
        <ReadOnlyReason />
        {/* Only catches Enter; the fields inside are what can be reached. */}
        {/* biome-ignore lint/a11y/noStaticElementInteractions: see above. */}
        <div class="scope-form" onKeyDown={onKeyDown}>
          <ProfileGroup />
          <AnalogGroup disabled={off()} />
          <DigitalGroup disabled={off()} />
          <TriggerGroup disabled={off()} />
          <TimeGroup disabled={off()} />
        </div>
        <BrowserGroup />
      </FourState>
    </TabBody>
  );
}

/** Browser tabs have random IDs that tell a reader nothing; other holders choose a name. */
const holderName = (id: string | null): string => {
  if (id === null) return "someone else";
  return id.startsWith("ui-") ? "another browser tab" : `“${id}”`;
};

/** Why the form cannot be changed, and what helps. */
function ReadOnlyReason(): JSX.Element {
  const ws = useWorkspace();
  return (
    <Show when={ws.online() && ws.controlOwner() !== "mine"}>
      <div class="mb-3 flex flex-wrap items-center justify-between gap-control-gap text-text-secondary">
        <Switch>
          <Match when={ws.lockedByOther()}>
            <p>
              Read only: {holderName(ws.app.control.lease().holderId)} holds Manual control. It has
              to be released first.
            </p>
          </Match>
          <Match when={true}>
            <p>You are watching. Switch to Manual to change the settings.</p>
            <Button onClick={() => void ws.setManual(true)}>Switch to Manual</Button>
          </Match>
        </Switch>
      </div>
    </Show>
  );
}
