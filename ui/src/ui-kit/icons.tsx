import type { JSX } from "solid-js";

/** Icons are decoration: the control around them carries the name. */
function Icon(props: { readonly children: JSX.Element; readonly class?: string }): JSX.Element {
  return (
    <svg
      viewBox="0 0 16 16"
      class={props.class ?? "size-3.5 flex-none fill-current"}
      aria-hidden="true"
    >
      {props.children}
    </svg>
  );
}

export const PlayIcon = (): JSX.Element => (
  <Icon>
    <path d="M4 2l10 6-10 6z" />
  </Icon>
);

export const StopIcon = (): JSX.Element => (
  <Icon>
    <path d="M3 3h10v10H3z" />
  </Icon>
);

export const MoreIcon = (): JSX.Element => (
  <Icon class="size-4 flex-none fill-current">
    <circle cx="3" cy="8" r="1.5" />
    <circle cx="8" cy="8" r="1.5" />
    <circle cx="13" cy="8" r="1.5" />
  </Icon>
);

export const ThemeIcon = (): JSX.Element => (
  <Icon class="size-4 flex-none fill-current">
    <path d="M8 1a7 7 0 1 0 0 14V1z" />
    <circle cx="8" cy="8" r="6.4" fill="none" stroke="currentColor" stroke-width="1.2" />
  </Icon>
);

export const CloseIcon = (): JSX.Element => (
  <Icon>
    <path d="M3.5 2.5L8 7l4.5-4.5 1 1L9 8l4.5 4.5-1 1L8 9l-4.5 4.5-1-1L7 8 2.5 3.5z" />
  </Icon>
);

export const ExpandIcon = (): JSX.Element => (
  <Icon>
    <path d="M2 2h5v2H4v3H2zM9 12h3V9h2v5H9z" />
  </Icon>
);

export const SignalIcon = (): JSX.Element => (
  <Icon class="size-5 flex-none fill-none stroke-current">
    <path d="M1 8h2.5c1.3-6 3.2-6 4.5 0s3.2 6 4.5 0H15" stroke-width="1.1" />
  </Icon>
);

export const CommandsIcon = (): JSX.Element => (
  <Icon class="size-4 flex-none fill-none stroke-current">
    <circle cx="7" cy="7" r="4.6" stroke-width="1.5" />
    <path d="M10.5 10.5L14 14" stroke-width="1.8" />
  </Icon>
);

const TURN = { down: "", up: "rotate-180", left: "rotate-90", right: "-rotate-90" } as const;
export type ChevronDirection = keyof typeof TURN;

export const ChevronIcon = (props: { readonly direction: ChevronDirection }): JSX.Element => (
  <Icon class={`size-3 flex-none fill-none stroke-current ${TURN[props.direction]}`}>
    <path d="M3 5.5l5 5 5-5" stroke-width="2.2" />
  </Icon>
);
