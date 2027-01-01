import { createSignal, onCleanup } from "solid-js";
import type { AppState } from "../state/index";
import type { ClientError } from "../types/index";

/** Saving the two files of a capture. It outlives the tab, and the capture on screen. */

export type Part = "bin" | "json";

export interface Transfer {
  readonly captureId: string;
  readonly part: Part;
  /** Null while it runs. */
  readonly error: ClientError | null;
}

export const fileName = ({ captureId, part }: Pick<Transfer, "captureId" | "part">): string =>
  `${captureId}.${part}`;

/** The browser reads the data after the click, not during it. */
const KEEP_URL_MS = 1000;

function save(blob: Blob, name: string): void {
  const url = URL.createObjectURL(blob);
  const link = document.createElement("a");
  link.href = url;
  link.download = name;
  // Firefox follows only a link that is in the page.
  document.body.append(link);
  link.click();
  link.remove();
  setTimeout(() => URL.revokeObjectURL(url), KEEP_URL_MS);
}

export function createDownloads(app: AppState) {
  const [list, setList] = createSignal<readonly Transfer[]>([]);
  const running = new Map<string, AbortController>();
  onCleanup(() => {
    for (const controller of running.values()) controller.abort();
  });

  const without = (name: string): Transfer[] => list().filter((other) => fileName(other) !== name);

  async function start(captureId: string, part: Part): Promise<void> {
    const name = fileName({ captureId, part });
    if (running.has(name)) return;
    const controller = new AbortController();
    running.set(name, controller);
    setList([...without(name), { captureId, part, error: null }]);
    const fetch = part === "bin" ? app.captures.fetchRaw : app.captures.fetchSidecar;
    const result = await fetch(captureId, controller.signal);
    // Cancelled: nothing is saved, even if the file arrived in the meantime.
    if (controller.signal.aborted) return;
    running.delete(name);
    if (result.ok) {
      save(result.value, name);
      setList(without(name));
    } else {
      setList([...without(name), { captureId, part, error: result.error }]);
    }
  }

  return {
    /** Running and failed ones. */
    list,
    busy: (captureId: string, part: Part): boolean =>
      list().some((t) => t.captureId === captureId && t.part === part && t.error === null),
    start,
    /** Ends a running one, or removes the note about a failed one. */
    remove(transfer: Transfer): void {
      const name = fileName(transfer);
      running.get(name)?.abort();
      running.delete(name);
      setList(without(name));
    },
  };
}
