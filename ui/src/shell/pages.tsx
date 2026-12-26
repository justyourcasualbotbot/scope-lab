import { A } from "@solidjs/router";
import type { JSX } from "solid-js";
import { Button, DetailsDisclosure } from "../ui-kit/index";

function Page(props: { readonly title: string; readonly children: JSX.Element }): JSX.Element {
  return (
    <main class="flex min-h-dvh flex-col items-start justify-center gap-4 bg-bg-canvas px-6 py-10 sm:items-center sm:text-center">
      <h1 class="text-xl font-semibold">{props.title}</h1>
      {props.children}
    </main>
  );
}

export function NotFoundPage(): JSX.Element {
  return (
    <Page title="Page not found">
      <p class="max-w-[46ch] text-text-secondary">There is nothing at this address.</p>
      <A
        href="/"
        class="inline-flex h-control items-center rounded-control bg-accent px-3 font-semibold text-accent-text"
      >
        Open the oscilloscope
      </A>
    </Page>
  );
}

/** Shown when the page itself fails, so that nobody ever sees a blank screen. */
export function CrashPage(props: { readonly error: unknown }): JSX.Element {
  const details = (): string => {
    const { error } = props;
    const text = error instanceof Error ? (error.stack ?? `${error.name}: ${error.message}`) : "";
    return `${text || String(error)}\nPage: ${location.pathname}\nTime: ${new Date().toISOString()}`;
  };
  return (
    <Page title="This page stopped working">
      <p class="max-w-[46ch] text-text-secondary">
        The oscilloscope and saved captures are not affected. Reload the page to continue. If it
        happens again, copy the details into a bug report.
      </p>
      <Button variant="primary" onClick={() => location.reload()}>
        Reload
      </Button>
      <div class="w-full max-w-xl text-left" role="alert">
        <DetailsDisclosure text={details()} />
      </div>
    </Page>
  );
}
