import { type JSX, Match, Show, Switch } from "solid-js";
import { CloseIcon, IconButton, type TabItem, Tabs } from "../../ui-kit/index";
import { type InspectorTab, useWorkspace } from "../workspace_model";
import { AgentLogTab } from "./agent_log_tab";
import { CapturesTab } from "./captures_tab";
import { ConfigTab } from "./config_tab";
import { JsonTab } from "./json_tab";
import { MeasureTab } from "./measure_tab";

const TABS: readonly TabItem<InspectorTab>[] = [
  { id: "config", label: "HW Config" },
  { id: "measure", label: "Measure" },
  { id: "captures", label: "Captures" },
  { id: "log", label: "Agent Log" },
  { id: "json", label: "JSON" },
];

/** Zone D. The shell places and sizes it. */
export function Inspector(props: { readonly onCloseDrawer: () => void }): JSX.Element {
  const ws = useWorkspace();
  return (
    <Tabs
      label="Inspector"
      items={TABS}
      selected={ws.tab()}
      onSelect={ws.setTab}
      listClass={ws.inspectorIsDrawer() ? "mr-11 pt-1" : ws.inspectorIsBelow() ? "pt-4.5" : "pt-1"}
      afterTabs={
        <Show when={ws.inspectorIsDrawer()}>
          <div class="absolute top-1.5 right-1 z-3">
            <IconButton variant="ghost" label="Close inspector" onClick={props.onCloseDrawer}>
              <CloseIcon />
            </IconButton>
          </div>
        </Show>
      }
    >
      <Switch>
        <Match when={ws.tab() === "config"}>
          <ConfigTab />
        </Match>
        <Match when={ws.tab() === "measure"}>
          <MeasureTab />
        </Match>
        <Match when={ws.tab() === "captures"}>
          <CapturesTab />
        </Match>
        <Match when={ws.tab() === "log"}>
          <AgentLogTab />
        </Match>
        <Match when={ws.tab() === "json"}>
          <JsonTab />
        </Match>
      </Switch>
    </Tabs>
  );
}
