import { createMemo, Index, type JSX, Show } from "solid-js";
import { ChevronIcon } from "../ui-kit/index";
import { formatPeakToPeak } from "./format";
import type { ChannelReading } from "./readings_data";
import { useWorkspace } from "./workspace_model";

const CHANNEL_COLOUR = {
  A: "border-l-ch-a text-ch-a",
  B: "border-l-ch-b text-ch-b",
  C: "border-l-ch-c text-ch-c",
  D: "border-l-ch-d text-ch-d",
} as const;

/** Zone B: one chip per switched-on analog channel. */
export function Readings(): JSX.Element {
  const ws = useWorkspace();
  const phone = (): boolean => ws.displayClass() === "4";
  const collapsed = (): boolean => ws.app.ui.view().readingsCollapsed && !phone();
  return (
    <section
      aria-label="Readings"
      class={`relative z-2 flex-none items-center border-border-subtle ${phone() ? "px-2 pt-1.5" : "border-b px-3.5"} ${collapsed() ? "h-2.5" : "flex min-h-9 py-1"}`}
    >
      <Show when={!collapsed()}>
        <Show
          when={ws.picture.readings().length > 0}
          fallback={
            <p class="text-xs text-text-muted">
              {ws.picture.setup() === null ? "" : "No analog channel is on."}
            </p>
          }
        >
          <ul class="flex min-w-0 flex-wrap items-center gap-x-2 gap-y-1">
            <Index each={ws.picture.readings()}>
              {(reading) => <Chip reading={reading()} short={phone()} />}
            </Index>
          </ul>
        </Show>
      </Show>
      <Show when={!phone()}>
        <button
          type="button"
          // The target is as high as a control. It reaches up over the chips, which do nothing, and
          // only 4 px down, short of the plot. Collapsed, the top bar is in the way: it reaches down.
          class={`absolute -bottom-2 left-1/2 -ml-6 grid h-[15px] w-12 cursor-pointer place-items-center rounded-control bg-bg-surface text-text-secondary before:absolute before:-inset-x-2 hover:text-accent ${
            collapsed()
              ? "before:-top-0.5 before:bottom-[calc(17px-var(--scope-control-size))]"
              : "before:top-[calc(19px-var(--scope-control-size))] before:-bottom-1"
          }`}
          aria-label={collapsed() ? "Show readings" : "Hide readings"}
          aria-expanded={!collapsed()}
          onClick={() => ws.app.ui.updateView({ readingsCollapsed: !collapsed() })}
        >
          <ChevronIcon direction={collapsed() ? "down" : "up"} />
        </button>
      </Show>
    </section>
  );
}

function Chip(props: { readonly reading: ChannelReading; readonly short: boolean }): JSX.Element {
  // A memo, so that an unchanged text does not touch the page.
  const value = createMemo(() => {
    const volts = props.reading.peakToPeakVolts;
    return volts === null ? "–" : formatPeakToPeak(volts);
  });
  return (
    <li
      class={`rounded-control border-l-3 bg-plot px-2 font-mono text-xs leading-[18px] whitespace-nowrap ${CHANNEL_COLOUR[props.reading.channel]}`}
    >
      {props.reading.channel}
      {props.short ? "" : ` ${props.reading.probe}x:`} {value()}
      <Show when={props.reading.clipped}>
        <span title="The signal leaves the range, so the real value is larger. Choose a larger range.">
          {" "}
          clipped
        </span>
      </Show>
    </li>
  );
}
