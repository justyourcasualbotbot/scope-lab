import { ok } from "ws-error-typescript";
import { type HttpClient, TIMEOUT_MS } from "../client/index";
import type { ApiWire, ClientError } from "../types/index";
import type { CommandKind, CommandResult, PendingCommands } from "./pending_commands";
import type { ProjectionStore } from "./projection_store";

const STALE: ReadonlySet<string> = new Set([
  "ConfigRevisionMismatch",
  "RequestTimeout",
  "ManualLockActive",
  "LeaseNotOwned",
  "HardwareReleased",
  // The settings may be active all the same.
  "SettingsProfileNotSaved",
]);

/** Stale form or lock, or the outcome is unknown: the truth has to be read again. */
const isStale = (error: ClientError): boolean =>
  STALE.has(error.code) || (error.kind !== "api" && error.kind !== "aborted");

/** Configuration and USB commands. Views update only from what the daemon confirms. */
export function createDeviceCommands(options: {
  readonly http: HttpClient;
  readonly pending: PendingCommands;
  readonly projections: ProjectionStore;
  readonly holderId: string;
  readonly resync: () => void;
  readonly onWrite: () => void;
  /** Reads the settings profiles again. */
  readonly refreshProfiles: () => void;
  /** See `changing` of the profile list. */
  readonly changingProfiles: () => (list: ApiWire.SettingsProfileListResponse) => Promise<void>;
}) {
  const { http, pending, projections, holderId } = options;

  function run<T>(
    kind: CommandKind,
    timeoutMs: number,
    send: (signal: AbortSignal, correlationId: string) => CommandResult<T>,
  ): CommandResult<T> {
    const id = http.nextCorrelationId();
    return pending.run(kind, id, timeoutMs, (signal) => send(signal, id));
  }

  /** A change of the settings profiles; all answer with the list and the active settings. */
  async function profile(
    send: (
      signal: AbortSignal,
      correlationId: string,
    ) => CommandResult<ApiWire.SettingsProfileChangeResponse>,
  ): CommandResult<ApiWire.SettingsProfileChangeResponse> {
    const takeList = options.changingProfiles();
    const result = await run("profile", TIMEOUT_MS.profile, send);
    if (result.ok) {
      const { active, profiles, config, config_revision } = result.value;
      await takeList({ active, profiles });
      projections.applyConfig({ config, config_revision });
      options.onWrite();
    } else {
      options.refreshProfiles();
      if (isStale(result.error)) options.resync();
    }
    return result;
  }

  async function usb(action: "release" | "acquire", reason?: string): CommandResult<void> {
    const body = {
      holder_id: holderId,
      ...(reason === undefined ? {} : { reason }),
    };
    const result = await run(
      action === "release" ? "usb_release" : "usb_acquire",
      TIMEOUT_MS.hardware,
      (signal, correlationId) =>
        action === "release"
          ? http.releaseHardware(body, { signal, correlationId })
          : http.acquireHardware(body, { signal, correlationId }),
    );
    if (!result.ok) {
      if (isStale(result.error)) options.resync();
      return result;
    }
    projections.patchStatus({ hardware_state: result.value.hardware_state });
    options.onWrite();
    return ok();
  }

  return {
    /** `expectedRevision` is the revision that the edited form started from. */
    async applyConfig(
      config: ApiWire.AcquisitionConfig,
      expectedRevision: number,
    ): CommandResult<ApiWire.UpdateHardwareConfigResponse> {
      const result = await run("config_apply", TIMEOUT_MS.fast, (signal, correlationId) =>
        http.putConfig(
          { config, expected_config_revision: expectedRevision, holder_id: holderId },
          { signal, correlationId },
        ),
      );
      if (result.ok) {
        projections.applyConfig(result.value);
        options.onWrite();
      } else if (isStale(result.error)) {
        options.resync();
      }
      return result;
    },
    dryRunConfig(
      config: ApiWire.AcquisitionConfig,
    ): CommandResult<ApiWire.UpdateHardwareConfigResponse> {
      return run("config_dry_run", TIMEOUT_MS.fast, (signal, correlationId) =>
        http.putConfig({ config, holder_id: holderId }, { signal, correlationId, dryRun: true }),
      );
    },
    useProfile: (name: string) =>
      profile((signal, correlationId) =>
        http.useSettingsProfile({ name, holder_id: holderId }, { signal, correlationId }),
      ),
    /** Applies `config` and stores it; `create` refuses a name that is taken. */
    saveProfile: (
      name: string,
      config: ApiWire.AcquisitionConfig,
      create: boolean,
      expectedRevision: number,
    ) =>
      profile((signal, correlationId) =>
        http.saveSettingsProfile(
          {
            name,
            config,
            create,
            expected_config_revision: expectedRevision,
            holder_id: holderId,
          },
          { signal, correlationId },
        ),
      ),
    deleteProfile: (name: string) =>
      profile((signal, correlationId) =>
        http.deleteSettingsProfile({ name, holder_id: holderId }, { signal, correlationId }),
      ),
    releaseUsb: (reason?: string) => usb("release", reason),
    acquireUsb: () => usb("acquire"),
  };
}
