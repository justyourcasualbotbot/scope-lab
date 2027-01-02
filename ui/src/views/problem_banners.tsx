import {
  createComputed,
  createEffect,
  createMemo,
  createSignal,
  For,
  type JSX,
  on,
  Show,
} from "solid-js";
import { type AppState, describeError, type Notice, type RejectedSetting } from "../state/index";
import { Banner, Button } from "../ui-kit/index";
import { controlReason } from "./commands";
import { formatClock, formatCountdown } from "./format";
import { describeFrozen, type Problem, problemFromError } from "./problems";
import { useWorkspace, type WorkspaceModel } from "./workspace_model";

/** The daemon keeps what it had from a file that it does not accept. */
function rejectionText({ file, setting }: RejectedSetting): string {
  const path = { ui: "config/ui.json", user: "config/user.config.json" }[file];
  let refused: string;
  if (setting === null) {
    refused = `could not use ${path ?? `the ${file} settings`}`;
  } else if (path === undefined) {
    refused = `did not accept the ${file} setting "${setting}"`;
  } else {
    refused = `did not accept "${setting}" in ${path}`;
  }
  return `scoped ${refused}. It keeps the settings it had before.`;
}

function noticeProblem(app: AppState, notice: Notice): Problem {
  const dismiss = (): void => app.device.dismissNotice(notice.id);
  if (notice.rejected !== undefined) {
    return {
      id: notice.id,
      tone: "warning",
      title: "Setting rejected.",
      text: rejectionText(notice.rejected),
      details: notice.detail,
      dismiss,
    };
  }
  if (notice.error !== null) {
    const problem = { ...problemFromError(notice.id, notice.error), dismiss };
    const { capturedAtNs } = notice;
    if (capturedAtNs === undefined || capturedAtNs === null) {
      return problem;
    }
    const { action } = describeError(notice.error);
    return {
      ...problem,
      text: `The capture of ${formatClock(capturedAtNs)} is in memory but was not written to disk. ${action}`,
    };
  }
  return {
    id: notice.id,
    tone: "info",
    title: "Restart needed.",
    text: "Changed settings of the daemon take effect after scoped restarts.",
    details: notice.detail,
    dismiss,
  };
}

/** Most important first. */
function collectProblems(ws: WorkspaceModel, dismissedSettings: () => string): Problem[] {
  const { app } = ws;
  const problems: Problem[] = [];
  const { phase, error } = app.connection.state();
  // A refused address is not a daemon that does not answer.
  if (phase === "stale" && error?.code !== "ForbiddenOrigin") {
    problems.push({
      id: "stale",
      tone: "problem",
      title: "Stale data — reconnecting...",
      text: "The daemon does not answer, so what you see may be old.",
      action: { label: "Try now", run: app.connection.retryNow, busy: false },
    });
  } else if ((phase === "connecting" || phase === "stale") && error !== null) {
    problems.push({
      ...problemFromError("connecting", error),
      action: { label: "Try now", run: app.connection.retryNow, busy: false },
    });
  } else if (phase === "live" && error !== null) {
    problems.push(problemFromError("partial", error));
  }

  const hardware = app.device.status()?.hardware_state;
  if (phase === "live" && ws.usbMissing()) {
    const text = {
      released: "Other software can use the oscilloscope now. Saved captures still open.",
      disconnected: "No oscilloscope was found on USB. Connect it, then press Acquire USB.",
    };
    problems.push({
      id: `usb-${hardware}`,
      tone: hardware === "error" ? "problem" : "warning",
      title: hardware === "released" ? "USB released." : "Oscilloscope not ready.",
      text:
        hardware === "released" || hardware === "disconnected"
          ? text[hardware]
          : "The oscilloscope reported an error. Reconnect the cable, then press Acquire USB.",
      action: {
        label: "Acquire USB",
        run: () => void ws.acquireUsb(),
        busy: app.pending.isPending("usb_acquire"),
        blocked: controlReason(ws),
      },
    });
  }
  if (phase === "live" && ws.lockedByOther()) {
    problems.push({
      id: "locked",
      tone: "warning",
      title: "Someone else is in control.",
      text: "You can watch. Captures, settings and USB are locked.",
    });
  }
  const failure = ws.failure();
  if (failure !== null) {
    problems.push(failure);
  }
  const source = ws.source();
  if (source.kind === "frozen" && ws.displayClass() === "5") {
    // The view bar, which says this elsewhere, is hidden here.
    problems.push({
      id: "frozen",
      tone: "info",
      title: "Stopped.",
      text: describeFrozen(source.reason),
    });
  }
  problems.push(...app.device.notices().map((notice) => noticeProblem(app, notice)));
  return [...problems, ...settingsProblems(app, dismissedSettings)];
}

const settingsKey = (app: AppState): string =>
  app.ui
    .problems()
    .map(({ key, message }) => `${key}: ${message}`)
    .join("\n");

function settingsProblems(app: AppState, dismissed: () => string): Problem[] {
  const key = settingsKey(app);
  if (key === "" || key === dismissed()) {
    return [];
  }
  const all = app.ui.problems();
  // Already a sentence for the user; the other entries are details for a bug report.
  const unknown = all.find((problem) => problem.key === "unknown_keys");
  const others = all.filter((problem) => problem !== unknown);
  return [
    {
      id: "settings",
      tone: "warning",
      title: "Some display settings were not used.",
      text: [
        unknown?.message,
        others.length > 0
          ? `The page works with the default values for ${others.map(({ key }) => key).join(", ")} instead.`
          : null,
      ]
        .filter(Boolean)
        .join(" "),
      details:
        others.length > 0
          ? others.map((problem) => `${problem.key}: ${problem.message}`).join("\n")
          : null,
    },
  ];
}

/** Zone F, banners, above the plot. Only the first ones are open, so that enough of it stays. */
export function ProblemBanners(): JSX.Element {
  const ws = useWorkspace();
  const [showAll, setShowAll] = createSignal(false);
  const [dismissedSettings, setDismissedSettings] = createSignal("");
  // A problem that went away and comes back is news again.
  createEffect(() => {
    if (settingsKey(ws.app) === "") {
      setDismissedSettings("");
    }
  });
  const problems = createMemo(() => collectProblems(ws, dismissedSettings));
  const ids = createMemo(() => problems().map((problem) => problem.id), undefined, {
    equals: (a, b) => a.join("|") === b.join("|"),
  });
  const limit = (): number => (ws.displayClass() === "4" || ws.displayClass() === "5" ? 1 : 2);
  const visibleIds = (): readonly string[] => (showAll() ? ids() : ids().slice(0, limit()));
  // The next flood starts folded again.
  createEffect(() => {
    if (ids().length <= limit()) setShowAll(false);
  });

  // The button for the others sits in the last open banner. It is made anew when that is another
  // one, and the focus goes along: looked at before the page changes, given back after. The
  // display class changes which one is last, too.
  let region: HTMLDivElement | undefined;
  let focused = false;
  createComputed(
    on([ids, showAll, limit], () => {
      focused = document.activeElement?.hasAttribute("data-more") ?? false;
    }),
  );
  createEffect(
    on([ids, showAll, limit], () => {
      if (focused) region?.querySelector<HTMLElement>("[data-more]")?.focus();
    }),
  );

  return (
    <div
      ref={region}
      aria-live="polite"
      aria-relevant="additions"
      class="scope-banners max-h-[35dvh] overflow-y-auto overscroll-contain"
    >
      <For each={visibleIds()}>
        {(id) => {
          const problem = createMemo<Problem | undefined>(
            (before) => problems().find((candidate) => candidate.id === id) ?? before,
          );
          return (
            <Show when={problem()}>
              {(current) => (
                <Banner
                  tone={current().tone}
                  title={current().title}
                  details={current().details}
                  actions={
                    <>
                      <ProblemAction problem={current()} />
                      <Show when={ids().length > limit() && id === visibleIds().at(-1)}>
                        <Button
                          data-more=""
                          aria-expanded={showAll()}
                          onClick={() => setShowAll(!showAll())}
                        >
                          {showAll() ? "Show fewer" : `${ids().length - limit()} more`}
                        </Button>
                      </Show>
                    </>
                  }
                  onDismiss={
                    id === "settings"
                      ? () => setDismissedSettings(settingsKey(ws.app))
                      : current().dismiss
                  }
                >
                  {current().text}
                  <Show when={id === "locked"}>
                    {" "}
                    <span aria-hidden="true">
                      Time left:{" "}
                      <span class="font-mono">
                        {formatCountdown(ws.app.control.lease().remainingS)}
                      </span>
                    </span>
                  </Show>
                </Banner>
              )}
            </Show>
          );
        }}
      </For>
    </div>
  );
}

function ProblemAction(props: { readonly problem: Problem }): JSX.Element {
  return (
    <Show when={props.problem.action}>
      {(action) => (
        <Button
          busy={action().busy}
          disabled={action().blocked !== undefined}
          title={action().blocked}
          onClick={() => action().run()}
        >
          {action().label}
        </Button>
      )}
    </Show>
  );
}
