import { type JSX, Show } from "solid-js";
import type { CaptureEntry } from "../../state/index";
import { Badge, Button, FourState, StateMessage, VirtualList } from "../../ui-kit/index";
import { formatClock, formatCount } from "../format";
import { useWorkspace } from "../workspace_model";
import { ListRow, ROW_HEIGHT } from "./list_row";

export function CapturesTab(): JSX.Element {
  const ws = useWorkspace();
  const captures = ws.app.captures.visible;
  const loaded = (): boolean => ws.app.device.status() !== null;
  return (
    <FourState
      phase={captures().length > 0 ? "data" : loaded() ? "empty" : "loading"}
      loading="Loading captures"
      error={null}
      empty={
        <StateMessage title="No captures yet">
          Press Single to take one. Captures by an AI agent appear here too.
        </StateMessage>
      }
    >
      <p class="flex-none pr-4 pl-5 pt-2.5 pb-1 text-xs text-text-muted">
        The oldest are deleted when the storage limit is reached.
      </p>
      <VirtualList label="Captures" items={captures()} rowHeight={ROW_HEIGHT}>
        {(capture) => <CaptureRow capture={capture} />}
      </VirtualList>
    </FourState>
  );
}

function CaptureRow(props: { readonly capture: CaptureEntry }): JSX.Element {
  const ws = useWorkspace();
  const id = (): string => props.capture.capture_id;
  const shown = (): boolean => {
    const source = ws.source();
    return source.kind === "capture" && source.captureId === id();
  };
  const clock = (): string => formatClock(props.capture.captured_at_ns);
  return (
    <ListRow
      current={shown()}
      title={
        <>
          <span class="font-mono">{clock()}</span> · {formatCount(props.capture.num_samples)}{" "}
          samples
        </>
      }
      subtitle={<span class="font-mono">{id()}</span>}
    >
      <Show when={props.capture.source === "agent"}>
        <Badge title="Taken by an AI agent or a script">AGENT</Badge>
      </Show>
      <Button
        disabled={shown()}
        aria-label={`Open the capture of ${clock()}`}
        onClick={() => ws.openCapture(id())}
      >
        {shown() ? "Shown" : "Open"}
      </Button>
    </ListRow>
  );
}
