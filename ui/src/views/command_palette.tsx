import {
  batch,
  createEffect,
  createMemo,
  createSignal,
  createUniqueId,
  For,
  type JSX,
  on,
  onCleanup,
  onMount,
  Show,
} from "solid-js";
import { Button, Dialog } from "../ui-kit/index";
import { type Command, commands, matching } from "./commands";
import { useWorkspace } from "./workspace_model";

/** Ctrl+K or Cmd+K, and the dialog that it opens. */
export function CommandPalette(): JSX.Element {
  const ws = useWorkspace();

  function onKeyDown(event: KeyboardEvent): void {
    const key = event.key.toLowerCase() === "k" && (event.ctrlKey || event.metaKey);
    if (!key || event.altKey || event.shiftKey || event.isComposing || event.defaultPrevented) {
      return;
    }
    // On a Mac, Ctrl+K in a text field deletes to the end of the line.
    const field = event.target instanceof HTMLInputElement && event.target.type === "text";
    if (!event.metaKey && field && /Mac/.test(navigator.platform)) return;
    if (ws.paletteOpen()) {
      event.preventDefault();
      if (!event.repeat) ws.closePalette();
    } else if (document.querySelector("dialog[open]") === null) {
      // Otherwise the browser goes to its own search field.
      event.preventDefault();
      ws.openPalette();
    }
  }
  window.addEventListener("keydown", onKeyDown);

  // The key that ran a command or closed the list may still be held, and the focus is back on a
  // button by now: its repeats must not press that one, or confirm a dialog that just opened.
  let closed = false;
  createEffect(
    on(
      ws.paletteOpen,
      (open) => {
        closed = !open;
      },
      { defer: true },
    ),
  );
  const holding = (event: KeyboardEvent): void => {
    if (!closed || (event.key !== "Enter" && event.key !== " ")) return;
    if (event.type === "keydown" && event.repeat) {
      event.preventDefault();
      event.stopPropagation();
    } else {
      closed = false;
    }
  };
  window.addEventListener("keydown", holding, true);
  window.addEventListener("keyup", holding, true);

  onCleanup(() => {
    window.removeEventListener("keydown", holding, true);
    window.removeEventListener("keyup", holding, true);
    window.removeEventListener("keydown", onKeyDown);
    // Gone with the workspace or behind the token dialog: not open again later.
    ws.closePalette();
  });

  return (
    <Show when={ws.paletteOpen()}>
      <Palette />
    </Show>
  );
}

function Palette(): JSX.Element {
  const ws = useWorkspace();
  const base = createUniqueId();
  const listId = `${base}-list`;
  const optionId = (id: string): string => `${base}-${id}`;
  const [query, setQuery] = createSignal("");
  const [chosen, choose] = createSignal<string | null>(null);
  let list: HTMLDivElement | undefined;
  let field: HTMLInputElement | undefined;
  // `autofocus` covers browsers; this one also where it is ignored, after the dialog is open.
  onMount(() => queueMicrotask(() => field?.focus()));

  // Always read fresh: another client can change what may run while the list is open.
  const all = createMemo(() => commands(ws));
  const found = createMemo(() => matching(all(), query()));
  /** By ID, so that the choice stays while the list changes around it. */
  const active = createMemo((): Command | undefined => {
    const shown = found();
    return (
      shown.find((command) => command.id === chosen()) ??
      shown.find((command) => command.blocked === undefined) ??
      shown[0]
    );
  });
  // The first choice stays until the text changes, also if another becomes possible before it.
  createEffect(() => {
    const id = active()?.id;
    if (chosen() === null && id !== undefined) choose(id);
  });
  createEffect(() => {
    const id = active()?.id;
    if (id !== undefined) {
      list?.querySelector(`[data-command="${id}"]`)?.scrollIntoView?.({ block: "nearest" });
    }
  });

  function run(command: Command | undefined): void {
    if (command === undefined || command.blocked !== undefined) return;
    // First close, so that the focus is back where it was when the command acts.
    ws.closePalette();
    command.run();
    // The command can have removed what had the focus, such as the content of another tab.
    queueMicrotask(() => {
      if (document.activeElement === document.body) {
        document.querySelector<HTMLElement>('[role="tab"][aria-selected="true"]')?.focus();
      }
    });
  }

  function onKeyDown(event: KeyboardEvent): void {
    if (event.isComposing) return;
    const shown = found();
    const index = shown.findIndex((command) => command.id === active()?.id);
    const step = event.key === "ArrowDown" ? 1 : event.key === "ArrowUp" ? -1 : 0;
    if (step !== 0) {
      event.preventDefault();
      choose(shown[(index + step + shown.length) % shown.length]?.id ?? null);
    } else if (event.key === "Enter") {
      event.preventDefault();
      if (!event.repeat) run(active());
    }
  }

  return (
    <Dialog title="Commands" onClose={ws.closePalette}>
      <input
        ref={field}
        type="text"
        role="combobox"
        autofocus
        autocomplete="off"
        spellcheck={false}
        aria-label="Search commands"
        aria-expanded="true"
        aria-autocomplete="list"
        aria-controls={listId}
        aria-activedescendant={active() ? optionId(active()?.id ?? "") : undefined}
        placeholder="Type to search"
        class="block h-control w-full flex-none rounded-control border border-border-control bg-bg-canvas px-2 text-input"
        value={query()}
        onInput={(event) => {
          const text = event.currentTarget.value;
          batch(() => {
            setQuery(text);
            choose(null);
          });
        }}
        onKeyDown={onKeyDown}
      />
      <div
        ref={list}
        id={listId}
        role="listbox"
        aria-label="Commands"
        data-testid="commands"
        // The arrow keys of the field move through it.
        tabindex="-1"
        class="my-2 max-h-[max(96px,min(360px,calc(100dvh-200px)))] overflow-y-auto overscroll-contain"
      >
        <For each={found().map((command) => command.id)}>
          {(id) => {
            const command = createMemo(() => found().find((candidate) => candidate.id === id));
            return (
              // biome-ignore lint/a11y/useKeyWithClickEvents: the field above has the keys.
              // biome-ignore lint/a11y/useFocusableInteractive: and the focus stays there.
              <div
                id={optionId(id)}
                role="option"
                tabindex="-1"
                data-command={id}
                aria-selected={active()?.id === id}
                aria-disabled={command()?.blocked === undefined ? undefined : "true"}
                class={`flex min-h-control cursor-pointer flex-wrap items-center gap-x-2 rounded-control border-l-3 px-2 py-1 aria-disabled:cursor-not-allowed ${
                  active()?.id === id ? "border-l-accent bg-accent/12" : "border-l-transparent"
                }`}
                onPointerMove={() => choose(id)}
                // The focus stays in the search field.
                onMouseDown={(event) => event.preventDefault()}
                onClick={() => run(command())}
              >
                <span
                  class={`min-w-0 flex-1 truncate ${command()?.blocked === undefined ? "" : "text-text-muted"}`}
                  title={command()?.label}
                >
                  {command()?.label}
                </span>
                <span class="ml-auto text-xs text-text-muted">
                  {command()?.on ? "On" : command()?.shortcut}
                </span>
                <Show when={command()?.blocked}>
                  {(reason) => <span class="basis-full text-xs text-text-muted">{reason()}</span>}
                </Show>
              </div>
            );
          }}
        </For>
      </div>
      <p role="status" class="text-text-muted">
        {found().length === 0 ? "No command matches." : ""}
      </p>
      <div class="flex justify-end">
        <Button variant="ghost" onClick={ws.closePalette}>
          Close
        </Button>
      </div>
    </Dialog>
  );
}
