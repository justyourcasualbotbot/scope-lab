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
  /** For a phone: the buttons share the first line with the title, and the text follows. */
  readonly buttonsFirst?: boolean | undefined;
}

const EDGE: Record<BannerTone, string> = {
  info: "border-l-accent",
  warning: "border-l-warning",
  problem: "border-l-problem",
};

/**
 * One set of elements for both layouts, in reading order: a change of the layout keeps the focus
 * and open details, and is not read out as a new message.
 */
export function Banner(props: BannerProps): JSX.Element {
  const pick = (beside: string, first: string): string => (props.buttonsFirst ? first : beside);
  return (
    // Dismiss stays at the top right, in sight when a long banner has to scroll.
    <div
      class={`border-b border-l-4 border-b-border-subtle bg-bg-surface pr-2 pl-3 ${EDGE[props.tone]} ${pick(
        "flex items-start gap-x-3 py-1.5",
        "grid grid-cols-[minmax(0,1fr)_auto_auto] items-start py-1",
      )}`}
    >
      <div class={pick("flex min-w-0 flex-1 flex-wrap items-start gap-x-3 gap-y-1.5", "contents")}>
        <div
          class={pick(
            "min-h-(--scope-control-size) min-w-0 flex-[1_1_220px] content-center text-text-secondary",
            "contents",
          )}
        >
          <p class={pick("", "contents")}>
            <strong
              class={`font-semibold text-text-primary ${pick(
                "",
                "row-start-1 min-h-(--scope-control-size) content-center [overflow-wrap:anywhere]",
              )}`}
            >
              {props.title}
            </strong>{" "}
            <span class={pick("", "col-span-full row-start-2 text-text-secondary empty:hidden")}>
              {props.children}
            </span>
          </p>
          <Show when={props.details}>
            {(text) => (
              <div class={pick("", "col-span-full row-start-3 min-w-0")}>
                <DetailsDisclosure text={text()} />
              </div>
            )}
          </Show>
        </div>
        <div
          class={`flex flex-none items-center gap-control-gap empty:hidden ${pick("", "col-start-2 row-start-1 ml-2")}`}
        >
          {props.actions}
        </div>
      </div>
      <Show when={props.onDismiss}>
        {(act) => (
          <div class={pick("flex-none", "col-start-3 row-start-1 ml-2")}>
            <IconButton variant="ghost" label="Dismiss" onClick={() => act()()}>
              <CloseIcon />
            </IconButton>
          </div>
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
