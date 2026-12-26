import { Route, Router } from "@solidjs/router";
import { createEffect, ErrorBoundary, type JSX, onCleanup, onMount } from "solid-js";
import type { AppState } from "../state/index";
import { createDisplayClass } from "./display_class";
import { CrashPage, NotFoundPage } from "./pages";
import { Workspace } from "./workspace";

/** One route for both addresses, so that opening a capture keeps the plot and the view state. */
const WORKSPACE_PATHS = ["/", "/captures/:id"];

/** Theme, routes, and the error page around everything. */
export function AppShell(props: { readonly app: AppState }): JSX.Element {
  const { app } = props;
  const displayClass = createDisplayClass();

  createEffect(() => {
    document.documentElement.dataset["theme"] = app.ui.config().theme;
  });
  onMount(() => app.start());
  onCleanup(() => app.dispose());

  return (
    <ErrorBoundary
      fallback={(error: unknown) => {
        console.error(error);
        return <CrashPage error={error} />;
      }}
    >
      <Router>
        <Route
          path={WORKSPACE_PATHS}
          component={() => <Workspace app={app} displayClass={displayClass} />}
        />
        <Route path="*" component={NotFoundPage} />
      </Router>
    </ErrorBoundary>
  );
}
