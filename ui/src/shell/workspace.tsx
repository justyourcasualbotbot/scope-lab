import { useNavigate, useParams } from "@solidjs/router";
import { createEffect, type JSX, on, Show } from "solid-js";
import type { AppState } from "../state/index";
import { ResizeSeam, Toast } from "../ui-kit/index";
import {
  createWorkspaceModel,
  type DisplayClass,
  Inspector,
  PlotView,
  ProblemBanners,
  Readings,
  TopBar,
  UnsavedBar,
  ViewBar,
  WorkspaceDialogs,
  WorkspaceProvider,
} from "../views/index";
import { createRoom, INSPECTOR_FLOOR, inspectorFloor, stackedHeight } from "./stacked_height";

export interface WorkspaceProps {
  readonly app: AppState;
  readonly displayClass: () => DisplayClass;
}

const MIN_SIDE_WIDTH = 340;
const MAX_BELOW_SHARE = 0.7;

/** The one screen (blueprint section 1), for `/` and for `/captures/:id`. */
export function Workspace(props: WorkspaceProps): JSX.Element {
  const params = useParams<{ id?: string }>();
  const navigate = useNavigate();
  const { app } = props;
  const ws = createWorkspaceModel({
    app,
    displayClass: () => props.displayClass(),
    routeCaptureId: () => params.id ?? null,
    openLive: () => navigate("/"),
    openCapture: (captureId) => navigate(`/captures/${encodeURIComponent(captureId)}`),
  });
  let inspector: HTMLElement | undefined;
  let root: HTMLDivElement | undefined;

  const below = ws.inspectorIsBelow;
  const drawer = ws.inspectorIsDrawer;
  // Functions, because the seam reads these on every move: for a condition written in the JSX,
  // Solid would create a computation on each read, and nothing disposes it.
  const room = createRoom(() => root);
  /**
   * What the inspector gets, together with the unsaved bar; below the plot this can be less than
   * was chosen.
   */
  const size = (): number => {
    if (!below()) return app.ui.inspectorWidth();
    const measured = room();
    const wanted = app.ui.inspectorHeight();
    const chosen = app.ui.view().inspectorHeightPx !== null;
    return measured === null ? wanted : stackedHeight(measured, wanted, chosen);
  };
  const orientation = (): "vertical" | "horizontal" => (below() ? "horizontal" : "vertical");
  const minSize = (): number => (below() ? INSPECTOR_FLOOR : MIN_SIDE_WIDTH);
  const maxSize = (): number =>
    below() ? window.innerHeight * MAX_BELOW_SHARE : window.innerWidth / 2;
  const visible = (): boolean =>
    drawer() ? ws.drawerOpen() : !ws.inspectorCollapsed() && !ws.plotFull();

  // The focus stays where it is when a docked inspector turns into a drawer.
  createEffect(
    on(
      drawer,
      (isDrawer) => {
        if (isDrawer && inspector?.contains(document.activeElement)) {
          ws.setDrawerOpen(true);
        }
      },
      { defer: true },
    ),
  );
  createEffect(
    on(
      ws.drawerOpen,
      (open) => {
        if (drawer()) {
          const target = open
            ? inspector?.querySelector<HTMLElement>('[role="tab"][aria-selected="true"]')
            : root?.querySelector<HTMLElement>("[data-opens-inspector]");
          if (open !== (inspector?.contains(document.activeElement) ?? false)) {
            target?.focus();
          }
        }
      },
      { defer: true },
    ),
  );

  function onInspectorKeyDown(event: KeyboardEvent): void {
    if (event.key === "Escape" && drawer()) {
      ws.setDrawerOpen(false);
    }
  }

  function resize(next: number): void {
    app.ui.updateView(below() ? { inspectorHeightPx: next } : { inspectorWidthPx: next });
  }

  return (
    <WorkspaceProvider value={ws}>
      <div
        ref={root}
        class="scope-workspace"
        data-class={ws.displayClass()}
        data-inspector-hidden={!drawer() && !visible() ? "" : undefined}
        data-drawer-open={drawer() && visible() ? "" : undefined}
        style={{ "--inspector-size": visible() ? `${size()}px` : "0px" }}
      >
        <Show when={!ws.plotFull()}>
          <TopBar />
        </Show>
        <main class="scope-main">
          <Show when={ws.displayClass() !== "5" && !ws.plotFull()}>
            <Readings />
          </Show>
          <ProblemBanners />
          <PlotView />
          <Show when={ws.displayClass() !== "5"}>
            <ViewBar />
          </Show>
        </main>
        <Show when={!drawer() && !ws.plotFull()}>
          <ResizeSeam
            orientation={orientation()}
            panel="inspector"
            size={size()}
            min={minSize()}
            max={maxSize()}
            collapsed={ws.inspectorCollapsed()}
            onResize={resize}
            onCollapsedChange={ws.setInspectorCollapsed}
          />
        </Show>
        {/* One box, so that the unsaved bar takes its room from the inspector, not from the plot. */}
        {/* biome-ignore lint/a11y/noStaticElementInteractions: Escape from any control inside. */}
        <div
          class="scope-panel"
          data-open={visible() ? "" : undefined}
          onKeyDown={onInspectorKeyDown}
        >
          <aside
            ref={inspector}
            aria-label="Inspector"
            class="scope-inspector"
            style={{
              "min-height": below() ? `${inspectorFloor(size())}px` : undefined,
            }}
            hidden={!visible()}
          >
            <Inspector onCloseDrawer={() => ws.setDrawerOpen(false)} />
          </aside>
          <div class="scope-toast-line">
            <Toast message={ws.toast()} />
          </div>
          <UnsavedBar />
        </div>
      </div>
      <WorkspaceDialogs />
    </WorkspaceProvider>
  );
}
