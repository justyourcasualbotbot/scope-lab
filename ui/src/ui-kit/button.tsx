import { type JSX, splitProps } from "solid-js";

export type ButtonVariant = "default" | "primary" | "ghost";

const BASE =
  "inline-flex h-control flex-none items-center justify-center gap-1.5 whitespace-nowrap " +
  "rounded-control border cursor-pointer select-none " +
  "disabled:cursor-not-allowed disabled:opacity-50 aria-busy:cursor-progress " +
  "data-unavailable:cursor-not-allowed data-unavailable:opacity-50";

const VARIANTS: Record<ButtonVariant, string> = {
  default:
    "border-border-control text-text-primary not-disabled:hover:bg-text-muted/15 active:bg-text-muted/25",
  primary:
    "border-accent bg-accent text-accent-text font-semibold not-disabled:hover:brightness-110 active:brightness-95",
  ghost:
    "border-transparent text-text-primary not-disabled:hover:bg-text-muted/15 active:bg-text-muted/25",
};

type NativeProps = Omit<JSX.ButtonHTMLAttributes<HTMLButtonElement>, "onClick">;

export interface ButtonProps extends NativeProps {
  readonly variant?: ButtonVariant;
  /** Work in progress: clicks are ignored, but the button keeps the focus. */
  readonly busy?: boolean;
  /**
   * Set while the button cannot act, to say why. It looks disabled, but stays in reach of fingers
   * and keyboards, and a press calls this instead of `onClick`.
   */
  readonly unavailable?: (() => void) | undefined;
  readonly onClick?: (event: MouseEvent) => void;
}

function ButtonBase(props: ButtonProps & { readonly shape: string }): JSX.Element {
  const [own, rest] = splitProps(props, [
    "variant",
    "busy",
    "unavailable",
    "onClick",
    "class",
    "shape",
  ]);
  return (
    <button
      type="button"
      {...rest}
      class={`${BASE} ${own.shape} ${VARIANTS[own.variant ?? "default"]} ${own.class ?? ""}`}
      aria-disabled={own.busy || own.unavailable ? "true" : undefined}
      aria-busy={own.busy ? "true" : undefined}
      data-unavailable={own.unavailable ? "" : undefined}
      onClick={(event) => {
        if (own.unavailable) {
          own.unavailable();
        } else if (!own.busy) {
          own.onClick?.(event);
        }
      }}
    />
  );
}

export function Button(props: ButtonProps): JSX.Element {
  return <ButtonBase {...props} shape="px-3" />;
}

export interface IconButtonProps extends ButtonProps {
  /** Name for screen readers, and the tooltip. */
  readonly label: string;
}

export function IconButton(props: IconButtonProps): JSX.Element {
  const [own, rest] = splitProps(props, ["label"]);
  return <ButtonBase title={own.label} {...rest} aria-label={own.label} shape="w-control" />;
}
