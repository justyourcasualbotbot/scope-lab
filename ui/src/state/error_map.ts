import { createErrorDisplayMap, type WsError } from "ws-error-typescript";
import type { ClientError, ClientErrorCode, CommonWire, Severity } from "../types/index";

export interface ErrorPresentation {
  readonly code: string;
  readonly title: string;
  readonly explanation: string;
  readonly action: string;
  readonly severity: Severity;
  readonly correlationId: string | null;
  /** The daemon's own wording, for a details disclosure. */
  readonly detail: string | null;
}

interface Text {
  readonly title: string;
  readonly explanation: string;
  readonly action: string;
}

const text = (title: string, explanation: string, action: string): Text => ({
  title,
  explanation,
  action,
});

const RESTART = "Fix the daemon configuration and restart scoped. The scoped log names the field.";
const RETRY = "Try again.";
const RETRY_SOON = "Wait a moment and try again.";

type Code = CommonWire.ApiErrorCode | ClientErrorCode;

const map = createErrorDisplayMap<Code, Text>({
  entries: {
    InvalidArgument: text("Wrong start option", "scoped got an option it does not know.", RESTART),
    ConfigNotFound: text("Configuration missing", "A configuration file was not found.", RESTART),
    ConfigInvalid: text(
      "Settings not accepted",
      "These settings are outside what the oscilloscope or daemon allows.",
      "Check the values and apply again.",
    ),
    SystemInitFailed: text("Daemon did not start", "A part of scoped failed to set up.", RESTART),
    SystemStartFailed: text("Daemon did not start", "A part of scoped failed to start.", RESTART),
    SystemStopFailed: text("Daemon did not stop", "A part of scoped failed to stop.", RESTART),
    AlreadyRunning: text("Already running", "scoped is already running.", RETRY),
    NotRunning: text("Not running", "scoped is not running.", "Start scoped."),
    InitFailed: text("Daemon part failed", "A part of scoped failed to set up.", RESTART),
    StartFailed: text("Daemon part failed", "A part of scoped failed to start.", RESTART),
    StopFailed: text("Daemon part failed", "A part of scoped failed to stop.", RESTART),
    InvalidState: text("Not possible now", "The daemon is not in a state for this.", RETRY_SOON),
    FileNotFound: text("Configuration missing", "A configuration file was not found.", RESTART),
    ParseError: text("Configuration unreadable", "A configuration file is not valid.", RESTART),
    InvalidSchema: text("Configuration wrong", "A configuration file has a bad layout.", RESTART),
    UnknownKey: text("Unknown setting", "A configuration file has an unknown key.", RESTART),
    NotWhitelisted: text("Setting locked", "This setting cannot be changed by a user.", RESTART),
    TypeMismatch: text("Wrong value type", "A setting has the wrong type.", RESTART),
    ValidationFailed: text(
      "Setting rejected",
      "A setting has a value that is not allowed.",
      RESTART,
    ),
    IoError: text("File problem", "scoped could not read or write a file.", "Check the disk."),
    MissingRequired: text("Setting missing", "A required setting is missing.", RESTART),
    EnumViolation: text("Unknown choice", "A setting is not one of the choices.", RESTART),
    SettingsProfileNotFound: text(
      "Profile not found",
      "There is no profile with this name. Someone may have deleted it.",
      "Choose another profile.",
    ),
    SettingsProfileExists: text(
      "Name already taken",
      "There is already a profile with this name.",
      "Choose another name.",
    ),
    SettingsProfileBuiltIn: text(
      "Default cannot be changed",
      "The profile Default is built in.",
      "Save your settings under a new name.",
    ),
    SettingsProfileNameInvalid: text(
      "Name not allowed",
      "A profile name has 1 to 64 characters and no control characters.",
      "Choose another name.",
    ),
    SettingsProfileLimitReached: text(
      "Too many profiles",
      "There are already 100 profiles.",
      "Delete one you no longer need.",
    ),
    SettingsProfileNotSaved: text(
      "Profile not saved",
      "scoped could not write the profiles to disk. New settings may be active all the same.",
      "Check the disk space and the folder permissions.",
    ),
    DeviceNotFound: text(
      "No oscilloscope",
      "No oscilloscope was found on USB.",
      "Connect it, then press Acquire USB.",
    ),
    DeviceBusy: text(
      "Oscilloscope in use",
      "Another program holds the oscilloscope.",
      "Close that program, then press Acquire USB.",
    ),
    HardwareReleased: text(
      "USB released",
      "The oscilloscope was handed to another program.",
      "Press Acquire USB when you want it back.",
    ),
    DriverError: text(
      "Oscilloscope error",
      "The oscilloscope driver reported an error.",
      "Release and acquire USB, or reconnect the cable.",
    ),
    ManualLockActive: text(
      "Someone else is in control",
      "Another user holds Manual control, so settings, captures and USB are locked.",
      "Wait until they switch to Observe.",
    ),
    LeaseNotOwned: text(
      "Not in control",
      "This tab does not hold Manual control.",
      "Switch to Manual first.",
    ),
    ConfigRevisionMismatch: text(
      "Settings changed meanwhile",
      "Someone else changed the settings after you started editing.",
      "Check the current values and apply again.",
    ),
    CaptureTimeout: text(
      "No trigger",
      "The trigger did not happen within the wait time.",
      "Check the trigger level and source, or wait longer.",
    ),
    CaptureAborted: text("Capture cancelled", "The capture was stopped before it finished.", RETRY),
    ProfileLoadFailed: text("Device profile broken", "The device profile is unreadable.", RESTART),
    QueueFull: text("Daemon busy", "Too many requests are waiting.", RETRY_SOON),
    SampleLimitExceeded: text(
      "Capture too long",
      "More samples than the daemon allows.",
      "Lower the sample count.",
    ),
    TimeoutOutOfRange: text(
      "Wait time not allowed",
      "The trigger wait time is outside the allowed range.",
      "Choose a shorter wait time.",
    ),
    NoFreeSlab: text("Capture memory full", "All capture buffers are in use.", RETRY_SOON),
    CaptureNotFound: text(
      "Capture not found",
      "There is no capture with this address. It may have been deleted, because the oldest captures are removed at the storage limit.",
      "Open another capture or take a new one.",
    ),
    InvalidCaptureId: text(
      "Bad capture address",
      "This is not a valid capture ID.",
      "Open the capture from the list.",
    ),
    InvalidViewport: text("Bad time range", "This time range cannot be shown.", "Press Fit."),
    InvalidChannel: text(
      "Channel not available",
      "The capture does not have this channel.",
      "Choose a channel that was on.",
    ),
    PersistenceFailed: text(
      "Could not save",
      "The capture is in memory but was not written to disk.",
      "Check the disk space and the folder permissions.",
    ),
    PluginNotFound: text(
      "Measurement missing",
      "This measurement is not part of this scoped build.",
      "Choose another measurement.",
    ),
    PluginDisabled: text(
      "Measurement off",
      "This measurement is switched off in the daemon.",
      "Enable it in the daemon configuration.",
    ),
    InvalidPluginParams: text(
      "Wrong measurement input",
      "The measurement did not accept these values.",
      "Check the values.",
    ),
    MissingInputChannel: text(
      "Channel missing",
      "The capture lacks a channel this measurement needs.",
      "Capture again with that channel on.",
    ),
    PluginExecutionFailed: text(
      "Measurement failed",
      "The measurement stopped with an error.",
      RETRY,
    ),
    PortmapCollision: text("Port taken", "The daemon port is used by another service.", RESTART),
    InvalidTransportConfig: text(
      "Network setup wrong",
      "The network settings are unsafe.",
      RESTART,
    ),
    UnsupportedTransportMode: text(
      "Mode not available",
      "This network mode is not built.",
      RESTART,
    ),
    BindFailed: text("Cannot listen", "The daemon could not open its port.", RESTART),
    Unauthorized: text("Token needed", "The daemon needs the access token.", "Enter the token."),
    InvalidWsTicket: text("Sign-in expired", "The live connection ticket expired.", RETRY),
    ForbiddenCidr: text(
      "Address not allowed",
      "This computer's address is not on the daemon's list.",
      "Connect from an allowed network.",
    ),
    ForbiddenOrigin: text(
      "Page address not allowed",
      "scoped does not accept the web address this page was opened with.",
      "Open its configured address, or add this one to allowed_origins in the transport settings.",
    ),
    BadRequest: text(
      "Request not understood",
      "The daemon rejected the request.",
      "Reload the page. The page and daemon versions may differ.",
    ),
    RequestTimeout: text("Daemon too slow", "The daemon did not finish in time.", RETRY),
    NotFound: text(
      "Not supported",
      "The daemon does not know this request.",
      "Check that the page and daemon versions match.",
    ),
    NetworkError: text(
      "Connection lost",
      "The daemon cannot be reached. Shown data may be old.",
      "Check that scoped is running. The page reconnects by itself.",
    ),
    ClientTimeout: text("No answer", "The daemon did not answer in time.", RETRY),
    RequestAborted: text("Cancelled", "The request was cancelled.", RETRY),
    InvalidResponse: text(
      "Unreadable answer",
      "The answer was not what this page expects.",
      "Reload the page. The page and daemon versions may differ.",
    ),
    InvalidFrame: text(
      "Unreadable signal data",
      "The signal data was damaged or has an unknown format.",
      "Reload the page. The page and daemon versions may differ.",
    ),
    CommandBusy: text("Still working", "The same kind of request is still running.", RETRY_SOON),
    PreferenceRejected: text(
      "Preference not saved",
      "This setting cannot be changed in the browser.",
      "Change it in the daemon's ui.json.",
    ),
  },
  fallback: (_error: WsError) =>
    text("Something went wrong", "The daemon reported an error this page does not know.", RETRY),
});

/** Plain words for any error, from a command or a stream event. */
export function describeError(error: ClientError | CommonWire.ApiError): ErrorPresentation {
  const correlationId = "correlationId" in error ? error.correlationId : undefined;
  return {
    ...map.resolve(error),
    code: error.code,
    severity: error.severity,
    correlationId: correlationId ?? ("correlation_id" in error ? error.correlation_id : null),
    detail: error.message || null,
  };
}
