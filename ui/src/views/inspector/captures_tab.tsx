import { createMemo, type JSX, onMount, Show } from "solid-js";
import type { CaptureEntry } from "../../state/index";
import { Badge, Button, FourState, StateMessage, VirtualList } from "../../ui-kit/index";
import { formatCount, formatWhen } from "../format";
import { useWorkspace } from "../workspace_model";
import { ListRow, ROW_HEIGHT } from "./list_row";

export function CapturesTab(): JSX.Element {
  const ws = useWorkspace();
  // The list reads this once per row, and it filters all captures.
  const captures = createMemo(ws.app.captures.visible);
  const list = ws.app.captures.list;
  const reload = (): void => void ws.app.captures.refresh();
  // The daemon deletes old captures without saying so.
  onMount(() => {
    if (ws.online()) {
      reload();
    }
  });
  const phase = (): "data" | "error" | "empty" | "loading" => {
    if (captures().length > 0) return "data";
    if (list().error !== null) return "error";
    return list().loaded ? "empty" : "loading";
  };
  return (
    <FourState
      phase={phase()}
      loading="Loading captures"
      error={
        <StateMessage
          title="No capture list"
          actions={
            <Button busy={list().loading} onClick={reload}>
              Try again
            </Button>
          }
        >
          The list did not arrive. The page tries again by itself.
        </StateMessage>
      }
      empty={
        <StateMessage title="No captures yet">
          Press Single to take one. Captures by an AI agent appear here too.
        </StateMessage>
      }
    >
      <p class="flex-none pr-4 pl-5 pt-2.5 pb-1 text-xs text-text-muted">
        <Show
          when={list().error === null}
          fallback={<span class="text-warning">The list is old: it could not be read again.</span>}
        >
          {list().loaded
            ? "The oldest are deleted when the storage limit is reached."
            : "Loading older captures"}
        </Show>
      </p>
      <VirtualList
        label="Captures"
        items={captures()}
        itemKey={(capture) => capture.capture_id}
        rowHeight={ROW_HEIGHT}
      >
        {(capture) => <CaptureRow capture={capture()} />}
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
  const when = (): string => formatWhen(props.capture.captured_at_ns);
  return (
    <ListRow
      current={shown()}
      title={
        <>
          <span class="font-mono">{when()}</span> · {formatCount(props.capture.num_samples)} samples
        </>
      }
      subtitle={
        <div class="flex items-center gap-1.5">
          <Show when={props.capture.temporary}>
            <Badge title="Only in memory: it is not on disk and is lost when scoped stops">
              NOT SAVED
            </Badge>
          </Show>
          <Show when={props.capture.source === "agent"}>
            <Badge title="Taken by an AI agent or a script">AGENT</Badge>
          </Show>
          <span class="min-w-0 truncate font-mono" title={id()}>
            {id()}
          </span>
        </div>
      }
    >
      {/* Left of "Shown", which stays where "Open" was: a double click there must do nothing. */}
      <Show when={shown()}>
        <Button
          data-testid="row-files"
          aria-label={`Download the files of the capture of ${when()}`}
          onClick={() => ws.showTab("json")}
        >
          Files
        </Button>
      </Show>
      <Button
        class="min-w-[4.5rem]"
        disabled={shown()}
        aria-label={`Open the capture of ${when()}`}
        onClick={() => ws.openCapture(id())}
      >
        {shown() ? "Shown" : "Open"}
      </Button>
    </ListRow>
  );
}
