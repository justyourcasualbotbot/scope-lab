import { type Component, createMemo, type JSX, Match, onCleanup, Show, Switch } from "solid-js";
import { describeError } from "../state/index";
import { Button, type ButtonProps, DetailsDisclosure, StateMessage } from "../ui-kit/index";
import { levelKeyStep, OscilloscopePlot, type PlotEngine } from "../ui-kit/plot/index";
import { describeNoPicture, errorDetails } from "./problems";
import { createTriggerMarker } from "./trigger_marker";
import { useWorkspace } from "./workspace_model";

/** Zone C. The plot is created once and stays; messages lie on top of it. */
export function PlotView(): JSX.Element {
  const ws = useWorkspace();
  const { picture, view, cursors, lanes } = ws;

  const agentWindow = createMemo(() => {
    const mark = view.mark();
    if (mark === null) {
      return null;
    }
    const { tStartNs, tEndNs, tool } = mark;
    return { tStartNs, tEndNs, label: tool === null ? "AGENT" : `AGENT ${tool}` };
  });
  const trigger = createTriggerMarker(ws);
  let engine: PlotEngine | undefined;
  /** The plot drags within its lane, so the step of that lane rounds the value. */
  const setTriggerLevel = (volts: number): void => {
    const marker = trigger();
    const lane = lanes().analog.find(
      (candidate) => marker?.kind === "analog" && candidate.channel === marker.channel,
    );
    if (lane !== undefined) {
      ws.config.setLevel(volts, levelKeyStep(lane.maxVolts - lane.minVolts) / 10);
    }
    // The plot has moved its own marker, and the draft may have limited or rounded the level to the
    // one it had before: then nothing else would put the marker back.
    engine?.setTrigger(trigger());
  };
  const noRows = (): boolean => lanes().analog.length + lanes().digital.length === 0;
  const stale = (): boolean => {
    const old =
      ws.app.connection.state().phase === "stale" ||
      (ws.source().kind === "live" && (ws.app.live.quiet() === "no_data" || ws.usbMissing()));
    return old && picture.phase() === "data";
  };
  const label = (): string =>
    ws.source().kind === "live" ? "Live signal" : `Signal, ${ws.status().text}`;

  let overlays: HTMLElement | undefined;
  /**
   * A button in the middle of the plot goes away when it has done its work. The focus it had, and
   * only that, moves to the button that replaces it, or else to the plot.
   */
  const PlotAction = (props: ButtonProps): JSX.Element => {
    let button: HTMLButtonElement | undefined;
    onCleanup(() => {
      if (button !== undefined && button === document.activeElement) {
        // Once the button is gone.
        queueMicrotask(() => {
          const next = overlays?.querySelector<HTMLElement>("[data-plot-next]:not(:disabled)");
          if (next) next.focus();
          else engine?.focus();
        });
      }
    });
    return <Button {...props} ref={button} />;
  };

  return (
    <section
      ref={overlays}
      aria-label="Waveform"
      // The plot is dark in both themes, and so is everything on it.
      data-theme="dark"
      class="scope-plot-box"
      aria-busy={picture.phase() === "loading"}
    >
      <div class={`absolute inset-0 ${stale() ? "opacity-50" : ""}`}>
        <OscilloscopePlot
          lanes={lanes()}
          label={label()}
          compact={ws.displayClass() === "4" || ws.displayClass() === "5" ? true : undefined}
          onReady={(ready) => {
            engine = ready;
            picture.attach((next) => ready.showFrame(next));
            view.detail.attach((next) => ready.setDetail(next));
          }}
          onGridStepChange={ws.setGridStepNs}
          onColumnsChange={view.setColumns}
          view={view.view()}
          viewLimits={view.limits()}
          zoomEnabled={view.zoomable()}
          onViewChange={view.setView}
          displayMode={view.displayMode()}
          agentWindow={agentWindow()}
          cursors={cursors.time()}
          voltageCursors={cursors.voltage()}
          onCursorMove={cursors.move}
          trigger={trigger()}
          onTriggerLevelChange={setTriggerLevel}
        />
      </div>
      {/* Below the flags of T1 and T2. */}
      <div class="pointer-events-none absolute top-7 right-2 flex flex-col items-end gap-1">
        <Show when={stale()}>
          <p class="rounded-control border border-problem bg-plot px-2 py-0.5 font-semibold text-problem">
            Old data
          </p>
        </Show>
        <p role="status">
          <Show when={view.detail.error()} keyed>
            {(error) => (
              <span
                class="inline-block rounded-control border border-warning bg-plot px-2 py-0.5 text-warning"
                title={errorDetails(error)}
              >
                {view.displayMode() === "agent"
                  ? "This is not what the agent got: its view did not load."
                  : "Coarse picture: details did not load."}{" "}
                Zoom again to retry.
              </span>
            )}
          </Show>
        </p>
      </div>
      <Switch>
        <Match when={picture.phase() === "error"}>
          <Overlay>
            <CaptureError />
          </Overlay>
        </Match>
        <Match when={picture.phase() === "empty"}>
          <Overlay>
            <FirstStart action={PlotAction} />
          </Overlay>
        </Match>
        <Match when={picture.phase() === "loading"}>
          <Overlay>
            <StateMessage title={loadingText()}>
              {awaitsTrigger() ? "A picture appears as soon as the trigger happens." : null}
            </StateMessage>
          </Overlay>
        </Match>
        <Match when={noRows()}>
          <Overlay>
            <StateMessage title={noRowsText()}>{noDigitalReason()}</StateMessage>
          </Overlay>
        </Match>
      </Switch>
    </section>
  );

  /** The live view has no picture because the trigger has not happened. */
  function awaitsTrigger(): boolean {
    return ws.online() && ws.source().kind === "live" && ws.status().text === "Waiting for trigger";
  }

  function loadingText(): string {
    if (!ws.online()) return "Connecting to the daemon";
    if (awaitsTrigger()) return "Waiting for trigger";
    if (ws.source().kind === "stopping") return "Taking the capture";
    return ws.source().kind === "live" ? "Waiting for the signal" : "Loading the capture";
  }

  function noDigitalReason(): string | null {
    if (ws.filter() !== "digital") return null;
    if (picture.setup()?.ports.length) {
      return "This browser hides every digital row; show them again under HW Config, This browser only.";
    }
    return ws.source().kind === "capture"
      ? "This capture was taken with no digital port on; switch one on under HW Config, then capture again."
      : "No digital port is on; switch one on under HW Config.";
  }

  function noRowsText(): string {
    if (ws.filter() === "analog") return "No analog channel is on";
    if (ws.filter() === "digital") return "No digital row to show";
    return "No channel is on";
  }
}

function Overlay(props: { readonly children: JSX.Element }): JSX.Element {
  return (
    <div class="absolute inset-0 flex overflow-auto bg-plot text-text-primary">
      {props.children}
    </div>
  );
}

function FirstStart(props: { readonly action: Component<ButtonProps> }): JSX.Element {
  const ws = useWorkspace();
  const Action = props.action;
  const connecting = (): boolean => ws.app.connection.state().phase === "connecting";
  const off = (): boolean => !ws.online() || ws.usbMissing();
  const why = (): string => {
    const source = ws.source();
    return source.kind === "none" && source.reason !== null
      ? `${describeNoPicture(source.reason)} `
      : "";
  };
  return (
    <Show when={!connecting()} fallback={<StateMessage title="Connecting to the daemon" />}>
      <Show
        when={!ws.waiting()}
        fallback={
          <StateMessage
            title="Waiting for trigger"
            actions={
              <Action
                data-plot-next=""
                busy={ws.app.capture.active()?.cancelling ?? false}
                onClick={() => void ws.single()}
              >
                Cancel
              </Action>
            }
          >
            The capture starts when the trigger happens.
          </StateMessage>
        }
      >
        <StateMessage
          title={ws.picture.seen() && why() === "" ? "No picture" : "No signal yet"}
          actions={
            <>
              <Action disabled={off()} onClick={ws.toggleRun}>
                Run
              </Action>
              <Action
                data-plot-next=""
                variant="primary"
                disabled={off() || ws.lockedByOther()}
                onClick={() => void ws.single()}
              >
                Single
              </Action>
            </>
          }
        >
          {why()}Run shows the live signal. Single takes one capture and opens it.
        </StateMessage>
      </Show>
    </Show>
  );
}

function CaptureError(): JSX.Element {
  const ws = useWorkspace();
  return (
    <Show when={ws.picture.error()} keyed>
      {(error) => {
        const { title, explanation, action, code } = describeError(error);
        const gone = code === "CaptureNotFound" || code === "InvalidCaptureId";
        return (
          <StateMessage
            title={title}
            actions={
              <>
                <Show when={!gone}>
                  <Button onClick={ws.picture.retry}>Try again</Button>
                </Show>
                <Button variant="primary" onClick={ws.openLive}>
                  Back to live view
                </Button>
              </>
            }
          >
            <p>
              {explanation} {action}
            </p>
            <DetailsDisclosure text={errorDetails(error)} />
          </StateMessage>
        );
      }}
    </Show>
  );
}
