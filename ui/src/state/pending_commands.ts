import { createSignal } from "solid-js";
import { err, type Result } from "ws-error-typescript";
import { abortedError, clientError, type Timers, timeoutError } from "../client/index";
import type { ClientError } from "../types/index";

export type CommandKind =
  | "capture"
  | "capture_cancel"
  | "config_apply"
  | "config_dry_run"
  | "control_acquire"
  | "control_release"
  | "control_renew"
  | "usb_release"
  | "usb_acquire"
  | "analyze"
  | "profile";

export interface PendingCommand {
  /** Correlation ID, or the capture `request_id`. */
  readonly id: string;
  readonly kind: CommandKind;
  readonly startedAtMs: number;
}

export type CommandResult<T> = Promise<Result<T, ClientError>>;

export type PendingCommands = ReturnType<typeof createPendingCommands>;

/** Every command in flight. A timeout ends it for good; a later answer is dropped. */
export function createPendingCommands(options: {
  readonly timers: Timers;
  readonly log: (message: string) => void;
}) {
  const { timers, log } = options;
  const [list, setList] = createSignal<readonly PendingCommand[]>([]);
  const open = new Map<string, (error: ClientError) => void>();

  function run<T>(
    kind: CommandKind,
    id: string,
    timeoutMs: number,
    execute: (signal: AbortSignal) => CommandResult<T>,
  ): CommandResult<T> {
    if (open.has(id)) {
      return Promise.resolve(
        err(clientError("api", "CommandBusy", "This request is already running.")),
      );
    }
    const controller = new AbortController();
    return new Promise((resolve) => {
      let done = false;
      const finish = (result: Result<T, ClientError>): void => {
        done = true;
        timers.clearTimeout(timer);
        open.delete(id);
        setList((current) => current.filter((command) => command.id !== id));
        resolve(result);
      };
      const interrupt = (error: ClientError): void => {
        finish(err(error));
        controller.abort();
      };
      const timer = timers.setTimeout(() => interrupt(timeoutError(timeoutMs, id)), timeoutMs);
      open.set(id, interrupt);
      setList((current) => [...current, { id, kind, startedAtMs: timers.now() }]);
      void execute(controller.signal).then((result) => {
        if (!done) {
          finish(result);
        } else if (result.ok || result.error.kind !== "aborted") {
          log(`dropped late response for ${kind} ${id}`);
        }
      });
    });
  }

  return {
    run,
    list,
    isPending: (kind: CommandKind): boolean => list().some((command) => command.kind === kind),
    abortAll(): void {
      for (const interrupt of [...open.values()]) {
        interrupt(abortedError());
      }
    },
  };
}
