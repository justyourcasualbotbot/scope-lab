import { type JSX, Match, Show, Switch } from "solid-js";

export type ViewPhase = "loading" | "empty" | "error" | "data";

export interface StateMessageProps {
  readonly title: string;
  readonly children?: JSX.Element;
  readonly actions?: JSX.Element;
}

export interface FourStateProps {
  readonly phase: ViewPhase;
  /** What is being loaded, for example `Loading captures`. */
  readonly loading: string;
  readonly empty: JSX.Element;
  readonly error: JSX.Element;
  readonly children: JSX.Element;
}

/** Every container shows exactly one of the four states, so nothing is ever just blank. */
export function FourState(props: FourStateProps): JSX.Element {
  return (
    <Switch>
      <Match when={props.phase === "loading"}>
        <StateMessage title={props.loading} />
      </Match>
      <Match when={props.phase === "empty"}>{props.empty}</Match>
      <Match when={props.phase === "error"}>{props.error}</Match>
      <Match when={props.phase === "data"}>{props.children}</Match>
    </Switch>
  );
}

/** Centred text with what to do next. */
export function StateMessage(props: StateMessageProps): JSX.Element {
  return (
    <div class="m-auto flex max-w-[46ch] flex-col items-center gap-3 p-5 text-center">
      <p class="text-[14px] font-semibold text-text-primary">{props.title}</p>
      <Show when={props.children}>
        <div class="text-text-secondary">{props.children}</div>
      </Show>
      <Show when={props.actions}>
        <div class="flex flex-wrap justify-center gap-control-gap">{props.actions}</div>
      </Show>
    </div>
  );
}
