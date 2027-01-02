import { createSignal } from "solid-js";
import type { HttpClient, Timers } from "../client/index";
import type { ApiWire, ClientError } from "../types/index";

export interface ProfileList {
  /** Null until the daemon sent it once. */
  readonly value: ApiWire.SettingsProfileListResponse | null;
  /** Why the last try failed. */
  readonly error: ClientError | null;
}

const RETRY_MS = [1000, 3000, 9000] as const;

/** The list of settings profiles, which is not part of the connection snapshot. */
export function createSettingsProfiles(options: {
  readonly http: HttpClient;
  readonly timers: Timers;
}) {
  const { http, timers } = options;
  const [list, setList] = createSignal<ProfileList>({ value: null, error: null });
  /** Every request and every change counts; only the newest answer is taken. */
  let sequence = 0;
  let retryTimer: unknown;
  let disposed = false;

  function apply(value: ApiWire.SettingsProfileListResponse): void {
    sequence += 1;
    timers.clearTimeout(retryTimer);
    setList({ value, error: null });
  }

  async function refresh(tries = 0): Promise<void> {
    sequence += 1;
    const own = sequence;
    timers.clearTimeout(retryTimer);
    const result = await http.listSettingsProfiles();
    if (disposed || own !== sequence) return;
    if (result.ok) {
      apply(result.value);
      return;
    }
    setList((before) => ({ value: before.value, error: result.error }));
    const delay = RETRY_MS[tries];
    if (delay !== undefined) {
      retryTimer = timers.setTimeout(() => void refresh(tries + 1), delay);
    }
  }

  /**
   * For a change whose answer brings a list: call when the request starts. What it returns takes
   * that list, or reads it again if a newer one may have arrived meanwhile.
   */
  function changing(): (value: ApiWire.SettingsProfileListResponse) => Promise<void> {
    const began = sequence;
    return async (value) => {
      if (began === sequence) apply(value);
      else if (!disposed) await refresh();
    };
  }

  return {
    list,
    changing,
    refresh: (): Promise<void> => refresh(),
    dispose(): void {
      disposed = true;
      timers.clearTimeout(retryTimer);
    },
  };
}
