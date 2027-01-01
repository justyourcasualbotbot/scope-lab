import { createMemo, type JSX, Show } from "solid-js";
import { Button, FourState, StateMessage } from "../../ui-kit/index";
import { useWorkspace } from "../workspace_model";
import { DownloadPanel } from "./download_panel";
import { TabBody } from "./tab_body";

/** What the daemon sent: details of the capture on screen, or the active configuration. */
export function JsonTab(): JSX.Element {
  const ws = useWorkspace();
  const capture = ws.picture.details;
  const text = createMemo(() => {
    const value = capture() ?? ws.app.device.config();
    return value === null ? null : JSON.stringify(value, null, 2);
  });
  return (
    <TabBody>
      <DownloadPanel class="mb-3" />
      <FourState
        phase={text() !== null ? "data" : ws.online() ? "empty" : "loading"}
        loading="Loading"
        error={null}
        empty={<StateMessage title="Nothing to show">There are no details yet.</StateMessage>}
      >
        <Show when={text()}>
          {(json) => (
            <>
              <div class="mb-2 flex flex-none items-center justify-between gap-3">
                <h2 class="font-semibold">
                  {capture() === null ? "Active configuration" : "Capture details"}
                </h2>
                <Button onClick={() => void ws.copy(json())}>Copy</Button>
              </div>
              <pre class="font-mono text-xs leading-relaxed whitespace-pre-wrap text-text-secondary select-text [overflow-wrap:anywhere]">
                {json()}
              </pre>
            </>
          )}
        </Show>
      </FourState>
    </TabBody>
  );
}
