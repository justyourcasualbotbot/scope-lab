import { createSignal, type JSX, Show } from "solid-js";
import { Button, IconButton } from "./button";
import { copyText } from "./copy_text";
import { CloseIcon } from "./icons";

export type BannerTone = "info" | "warning" | "problem";

export interface BannerProps {
  readonly tone: BannerTone;
  readonly title: string;
  readonly children?: JSX.Element;
  /** Buttons that solve the problem. */
  readonly actions?: JSX.Element;
  /** Technical text for a bug report: code, correlation ID, message. */
  readonly details?: string | null | undefined;
  readonly onDismiss?: (() => void) | undefined;
}

const EDGE: Record<BannerTone, string> = {
  info: "border-l-accent",
  warning: "border-l-warning",
  problem: "border-l-problem",
};

export function Banner(props: BannerProps): JSX.Element {
  return (
    // Dismiss stays at the top right, in sight when a long banner has to scroll.
    <div
      class={`flex items-start gap-x-3 border-b border-l-4 border-b-border-subtle bg-bg-surface py-1.5 pr-2 pl-3 ${EDGE[props.tone]}`}
    >
      <div class="flex min-w-0 flex-1 flex-wrap items-start gap-x-3 gap-y-1.5">
        <div class="min-h-(--scope-control-size) min-w-0 flex-[1_1_220px] content-center text-text-secondary">
          <p>
            <strong class="font-semibold text-text-primary">{props.title}</strong> {props.children}
          </p>
          <Show when={props.details}>{(details) => <DetailsDisclosure text={details()} />}</Show>
        </div>
        <div class="flex flex-none items-center gap-control-gap empty:hidden">{props.actions}</div>
      </div>
      <Show when={props.onDismiss}>
        {(dismiss) => (
          <IconButton variant="ghost" label="Dismiss" onClick={() => dismiss()()}>
            <CloseIcon />
          </IconButton>
        )}
      </Show>
    </div>
  );
}

/** Closed at first; scrolls inside itself so that it never pushes the page away. */
export function DetailsDisclosure(props: { readonly text: string }): JSX.Element {
  const [copied, setCopied] = createSignal<boolean | null>(null);
  return (
    // Also inside a centred message: lines of an error are hard to read centred.
    <details class="mt-0.5 text-left text-text-muted">
      <summary class="w-fit cursor-pointer py-1">Details</summary>
      <div class="flex flex-wrap items-start gap-2 pb-1">
        <pre class="max-h-28 min-w-0 flex-[1_1_200px] select-text overflow-auto overscroll-contain font-mono text-xs whitespace-pre-wrap text-text-secondary [overflow-wrap:anywhere]">
          {props.text}
        </pre>
        <Button onClick={() => void copyText(props.text).then(setCopied)}>
          {copied() === null ? "Copy" : copied() ? "Copied" : "Copy failed"}
        </Button>
      </div>
    </details>
  );
}
