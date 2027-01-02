import { type JSX, Show } from "solid-js";
import {
  Badge,
  Button,
  CommandsIcon,
  IconButton,
  Menu,
  type MenuItem,
  MoreIcon,
  PlayIcon,
  SegmentedControl,
  SignalIcon,
  StopIcon,
  ThemeIcon,
} from "../ui-kit/index";
import {
  captureBlocked,
  controlReason,
  lockedReason,
  paletteShortcut,
  pressUsb,
  usbName,
  usbPending,
} from "./commands";
import { formatCountdown } from "./format";
import type { SignalFilter } from "./lanes";
import { viewMenuItems } from "./view_controls";
import { useWorkspace, type WorkspaceStatus } from "./workspace_model";

const FILTERS = [
  { value: "mso", label: "MSO" },
  { value: "analog", label: "Analog" },
  { value: "digital", label: "Digital" },
] as const satisfies readonly { value: SignalFilter; label: string }[];

const TONE: Record<WorkspaceStatus["tone"], { text: string; dot: string }> = {
  live: { text: "text-live", dot: "bg-live" },
  idle: { text: "text-text-secondary", dot: "bg-text-muted" },
  waiting: { text: "text-warning", dot: "bg-warning" },
  problem: { text: "text-problem", dot: "border-2 border-problem" },
};

/** Zone A. `top_bar.css` decides per width what fits; the order in the page never changes. */
export function TopBar(): JSX.Element {
  const ws = useWorkspace();
  const { app } = ws;
  const small = (): boolean => ws.displayClass() === "4" || ws.displayClass() === "5";
  const deviceStatus = app.device.status;

  const blocked = (): string | undefined => captureBlocked(ws);
  const locked = (): string | undefined => lockedReason(ws);
  const controlBlocked = (): string | undefined => controlReason(ws);
  const countdown = (): string | undefined => {
    const lease = app.control.lease();
    return lease.owner === "mine" ? formatCountdown(lease.remainingS) : undefined;
  };

  const usbLabel = (): string => usbName(ws);
  const usbBusy = (): boolean => usbPending(ws);
  const usbPressed = (): void => pressUsb(ws);

  const menuItems = (): MenuItem[] => {
    const items: MenuItem[] = [
      {
        label: usbLabel(),
        onSelect: usbPressed,
        disabled: controlBlocked() !== undefined || usbBusy(),
      },
      { label: "Light or dark theme", onSelect: ws.toggleTheme },
      { label: "Commands", onSelect: ws.openPalette },
    ];
    if (ws.displayClass() === "5") {
      items.push(
        ...FILTERS.map(({ value, label }) => ({
          label: `Show ${label}`,
          checked: ws.filter() === value,
          onSelect: () => ws.setFilter(value),
        })),
        {
          label: ws.controlOwner() === "mine" ? "Switch to Observe" : "Switch to Manual",
          disabled: controlBlocked() !== undefined,
          onSelect: () => void ws.setManual(ws.controlOwner() !== "mine"),
        },
      );
    }
    items.push(...viewMenuItems(ws));
    return items;
  };

  const menu = (): JSX.Element => <Menu label="More" icon={<MoreIcon />} items={menuItems()} />;

  return (
    <header class="scope-top" data-class={ws.displayClass()}>
      <div class="scope-top-id">
        <SignalIcon />
        <h1 class="min-w-0 truncate text-sm font-semibold" title={deviceStatus()?.node_id}>
          {deviceStatus()?.node_id || "scope-lab"}
        </h1>
        <Show when={deviceStatus()}>
          {(status) => (
            <Badge class="scope-top-mode">
              {status().transport_mode === "local" ? "LOCAL" : "LAN"}
            </Badge>
          )}
        </Show>
        <Show when={deviceStatus()?.driver === "mock"}>
          <Badge
            variant="outline"
            title="The signals come from the simulator, not from an oscilloscope"
          >
            SIM<span class="scope-top-long">ULATED</span>
          </Badge>
        </Show>
      </div>
      <StatusText status={ws.status()} />
      <div class="flex flex-none items-center gap-control-gap">
        <Button
          class="scope-top-run"
          disabled={!ws.running() && blocked() !== undefined}
          title={ws.running() ? undefined : blocked()}
          aria-label={ws.running() ? "Stop" : "Run"}
          onClick={ws.toggleRun}
        >
          <Show when={ws.running()} fallback={<PlayIcon />}>
            <StopIcon />
          </Show>
          <span class="scope-top-run-text">{ws.running() ? "Stop" : "Run"}</span>
        </Button>
        <Button
          variant="primary"
          class="min-w-[70px]"
          disabled={!ws.waiting() && (blocked() ?? locked()) !== undefined}
          title={blocked() ?? locked()}
          busy={ws.waiting() && (app.capture.active()?.cancelling ?? false)}
          onClick={() => void ws.single()}
        >
          {ws.waiting() ? "Cancel" : "Single"}
        </Button>
      </div>
      <Show when={ws.displayClass() === "4"}>{menu()}</Show>
      <span class="scope-top-gap scope-top-gap-1" />
      <span class="scope-top-break" />
      <div class="scope-top-filter">
        <SegmentedControl
          label="Signals to show"
          options={FILTERS}
          value={ws.filter()}
          onSelect={ws.setFilter}
        />
      </div>
      <span class="scope-top-gap" />
      <div class="scope-top-control">
        <SegmentedControl
          label="Control"
          options={[
            { value: "observe", label: "Observe" },
            { value: "manual", label: "Manual", suffix: countdown() },
          ]}
          value={ws.controlOwner() === "mine" ? "manual" : "observe"}
          disabled={controlBlocked() !== undefined}
          title={controlBlocked()}
          onSelect={(value) => {
            if ((value === "manual") !== (ws.controlOwner() === "mine")) {
              void ws.setManual(value === "manual");
            }
          }}
        />
      </div>
      <Show when={!small()}>
        <Button
          variant="ghost"
          class="min-w-[98px]"
          disabled={controlBlocked() !== undefined}
          title={controlBlocked()}
          busy={usbBusy()}
          onClick={usbPressed}
        >
          {usbLabel()}
        </Button>
      </Show>
      <Show when={ws.inspectorIsDrawer()}>
        <Button
          data-opens-inspector=""
          aria-expanded={ws.drawerOpen()}
          onClick={() => ws.setDrawerOpen(!ws.drawerOpen())}
        >
          Inspector
        </Button>
      </Show>
      <Show when={!small()}>
        <IconButton
          variant="ghost"
          label="Commands"
          title={`Commands (${paletteShortcut()})`}
          data-testid="open-commands"
          onClick={ws.openPalette}
        >
          <CommandsIcon />
        </IconButton>
      </Show>
      <Show
        when={small()}
        fallback={
          <IconButton variant="ghost" label="Light or dark theme" onClick={ws.toggleTheme}>
            <ThemeIcon />
          </IconButton>
        }
      >
        <Show when={ws.displayClass() === "5"}>{menu()}</Show>
      </Show>
    </header>
  );
}

function StatusText(props: { readonly status: WorkspaceStatus }): JSX.Element {
  return (
    <p
      role="status"
      class={`scope-top-status ${TONE[props.status.tone].text}`}
      title={props.status.text}
    >
      <i class={`size-2 flex-none rounded-full ${TONE[props.status.tone].dot}`} />
      <span class="scope-top-status-long truncate">{props.status.text}</span>
      <span class="scope-top-status-short truncate">{props.status.short}</span>
    </p>
  );
}
