import "../styles/tokens.css";

import type { JSX } from "solid-js";
import { render } from "solid-js/web";
import type { UiBuildMetadata } from "../types/index";

export const UI_BUILD_METADATA: UiBuildMetadata = {
  appName: "scope-lab",
  uiVersion: "0.1.0",
  contractVersion: "0.1.0",
} as const;

export function AppShell(): JSX.Element {
  return (
    <main class="min-h-screen bg-bg-canvas text-text-primary flex flex-col">
      <header class="border-b border-border-subtle bg-bg-surface px-4 py-3 flex items-center justify-between">
        <div class="flex items-center gap-3">
          <h1 class="text-base font-semibold tracking-tight">{UI_BUILD_METADATA.appName}</h1>
          <span class="rounded border border-border-subtle bg-bg-elevated px-2 py-0.5 font-mono text-xs text-text-secondary">
            v{UI_BUILD_METADATA.uiVersion}
          </span>
        </div>
        <span class="font-mono text-xs text-text-muted">
          contract v{UI_BUILD_METADATA.contractVersion}
        </span>
      </header>
      <section class="flex-1 p-6 flex items-center justify-center">
        <div class="max-w-lg rounded border border-border-subtle bg-bg-surface p-6 text-center">
          <p class="text-sm font-medium text-text-primary">Oscilloscope workspace scaffold ready</p>
          <p class="mt-2 text-xs text-text-secondary">
            Waiting for transport projection and live waveform views.
          </p>
        </div>
      </section>
    </main>
  );
}

export function mountApp(container: HTMLElement): () => void {
  return render(() => <AppShell />, container);
}

if (typeof document !== "undefined") {
  const root = document.getElementById("root");
  if (root !== null) {
    mountApp(root);
  }
}
