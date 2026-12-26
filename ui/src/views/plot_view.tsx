import { createMemo, type JSX, Match, Show, Switch } from "solid-js";
import { describeError } from "../state/index";
import { Button, DetailsDisclosure, StateMessage } from "../ui-kit/index";
import { OscilloscopePlot } from "../ui-kit/plot/index";
import { lanesFor } from "./lanes";
import { errorDetails } from "./problems";
import { useWorkspace } from "./workspace_model";

/** Zone C. The plot is created once and stays; messages lie on top of it. */
export function PlotView(): JSX.Element {
  const ws = useWorkspace();
  const { picture } = ws;

  const lanes = createMemo(() => {
    const setup = picture.setup();
    return setup === null
      ? { analog: [], digital: [] }
      : lanesFor(setup, ws.filter(), ws.app.ui.view().hiddenDigitalMask);
  });
  const noRows = (): boolean => lanes().analog.length + lanes().digital.length === 0;
  const stale = (): boolean => {
    const old =
      ws.app.connection.state().phase === "stale" ||
      (ws.source().kind === "live" && ws.app.live.quiet() === "no_data");
    return old && picture.phase() === "data";
  };
  const label = (): string =>
    ws.source().kind === "live" ? "Live signal" : `Signal, ${ws.status().text}`;

  return (
    <section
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
          onReady={(engine) => picture.attach((next) => engine.showFrame(next))}
          onGridStepChange={ws.setGridStepNs}
        />
      </div>
      <Show when={stale()}>
        <p class="absolute top-2 right-2 rounded-control border border-problem bg-plot px-2 py-0.5 font-semibold text-problem">
          Old data
        </p>
      </Show>
      <Switch>
        <Match when={picture.phase() === "error"}>
          <Overlay>
            <CaptureError />
          </Overlay>
        </Match>
        <Match when={picture.phase() === "empty"}>
          <Overlay>
            <FirstStart />
          </Overlay>
        </Match>
        <Match when={picture.phase() === "loading"}>
          <Overlay>
            <StateMessage title={loadingText()} />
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

  function loadingText(): string {
    if (!ws.online()) return "Connecting to the daemon";
    return ws.source().kind === "live" ? "Waiting for the signal" : "Loading the capture";
  }

  function noDigitalReason(): string | null {
    if (ws.filter() !== "digital") return null;
    if (picture.setup()?.ports.length) {
      return "This browser hides every digital row; clear the stored data of this site to show them again.";
    }
    return ws.source().kind === "capture"
      ? "This capture was taken with no digital port on; switch one on with scope-cli, then capture again."
      : "No digital port is on; switch one on with scope-cli config --set digital_ports.PORT0.enabled=true.";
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

function FirstStart(): JSX.Element {
  const ws = useWorkspace();
  const connecting = (): boolean => ws.app.connection.state().phase === "connecting";
  const off = (): boolean => !ws.online() || ws.usbMissing();
  return (
    <Show when={!connecting()} fallback={<StateMessage title="Connecting to the daemon" />}>
      <Show
        when={!ws.waiting()}
        fallback={
          <StateMessage
            title="Waiting for trigger"
            actions={
              <Button
                busy={ws.app.capture.active()?.cancelling ?? false}
                onClick={() => void ws.single()}
              >
                Cancel
              </Button>
            }
          >
            The capture starts when the trigger happens.
          </StateMessage>
        }
      >
        <StateMessage
          title={ws.picture.seen() ? "No picture" : "No signal yet"}
          actions={
            <>
              <Button disabled={off()} onClick={ws.toggleRun}>
                Run
              </Button>
              <Button
                variant="primary"
                disabled={off() || ws.lockedByOther()}
                onClick={() => void ws.single()}
              >
                Single
              </Button>
            </>
          }
        >
          Run shows the live signal. Single takes one capture and opens it.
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
