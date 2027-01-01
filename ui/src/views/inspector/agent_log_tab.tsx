import { type JSX, Show } from "solid-js";
import type { AgentLogEntry } from "../../state/index";
import { Button, FourState, StateMessage, VirtualList } from "../../ui-kit/index";
import { formatTime } from "../../ui-kit/plot/index";
import { formatWhen } from "../format";
import { useWorkspace } from "../workspace_model";
import { ListRow, ROW_HEIGHT } from "./list_row";

export function AgentLogTab(): JSX.Element {
  const ws = useWorkspace();
  const entries = ws.app.agentLog.entries;
  return (
    <FourState
      phase={entries().length > 0 ? "data" : "empty"}
      loading=""
      error={null}
      empty={
        <StateMessage title="Nothing yet">
          What an AI agent captures or measures from now on appears here. The log starts empty when
          the page is opened.
        </StateMessage>
      }
    >
      <div class="flex-none pt-1.5" />
      <VirtualList
        label="Agent log, newest first"
        items={entries()}
        itemKey={(entry) => entry.id}
        rowHeight={ROW_HEIGHT}
      >
        {(entry) => (
          <ListRow
            title={
              <>
                <span class="font-mono">{formatWhen(entry().timestampNs)}</span> {titleOf(entry())}
              </>
            }
            subtitle={<span title={entry().summary ?? undefined}>{subtitleOf(entry())}</span>}
          >
            {/* A capture's window is all of it: there is no part to show. */}
            <Show
              when={entry().kind !== "capture" && entry().window}
              fallback={
                <Button
                  aria-label={`Open the capture of ${formatWhen(entry().timestampNs)}`}
                  onClick={() => ws.openCapture(entry().captureId)}
                >
                  Open
                </Button>
              }
            >
              {(window) => (
                <Button
                  aria-label={`Show the part of ${formatWhen(entry().timestampNs)}`}
                  onClick={() =>
                    ws.showWindow({
                      captureId: entry().captureId,
                      window: window(),
                      tool: entry().tool,
                    })
                  }
                >
                  Show
                </Button>
              )}
            </Show>
          </ListRow>
        )}
      </VirtualList>
    </FourState>
  );
}

function titleOf(entry: AgentLogEntry): string {
  switch (entry.kind) {
    case "capture":
      return "Took a capture";
    case "analysis":
      return `Measured ${entry.tool ?? "the signal"}`;
    case "inspection":
      return `Looked at a part${entry.tool === null ? "" : ` (${entry.tool})`}`;
  }
}

/** Channels and time window, for example `A, D0 · −40 µs to 30 µs`. */
function subtitleOf(entry: AgentLogEntry): string {
  const { window, channels } = entry;
  const parts = [channels.join(", ")];
  if (window !== null) {
    const step = Math.max(1, (window.tEndNs - window.tStartNs) / 100);
    parts.push(`${formatTime(window.tStartNs, step)} to ${formatTime(window.tEndNs, step)}`);
  }
  return parts.filter((part) => part !== "").join(" · ") || entry.captureId;
}
