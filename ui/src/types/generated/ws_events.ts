// GENERATED — do not edit; source: schemas/ws_events.schema.json

/**
 * This interface was referenced by `WsWireCatalog`'s JSON-Schema
 * via the `definition` "WsEventType".
 */
export type WsEventType =
  | "hello"
  | "hardware.status_changed"
  | "hardware.config_applied"
  | "hardware.released"
  | "hardware.acquired"
  | "lease.changed"
  | "capture.ready"
  | "capture.persisted"
  | "capture.failed"
  | "agent.inspection_recorded"
  | "analysis.completed"
  | "config.changed"
  | "config.requires_restart"
  | "config.rejected"
  | "settings_profiles.changed"
  | "pong"
  | "error";
/**
 * Discriminated union of all JSON text events sent from scoped over /ws/stream.
 *
 * This interface was referenced by `WsWireCatalog`'s JSON-Schema
 * via the `definition` "WsServerEvent".
 */
export type WsServerEvent =
  | WsHelloEvent
  | WsHardwareStatusChangedEvent
  | WsHardwareConfigAppliedEvent
  | WsHardwareReleasedEvent
  | WsHardwareAcquiredEvent
  | WsLeaseChangedEvent
  | WsCaptureReadyEvent
  | WsCapturePersistedEvent
  | WsCaptureFailedEvent
  | WsAgentInspectionRecordedEvent
  | WsAnalysisCompletedEvent
  | WsConfigChangedEvent
  | WsConfigRequiresRestartEvent
  | WsConfigRejectedEvent
  | WsSettingsProfilesChangedEvent
  | WsPongEvent
  | WsErrorEvent;
export type TransportMode = "local" | "lan" | "relay_client";
export type HardwareState =
  | "disconnected"
  | "released"
  | "idle"
  | "previewing"
  | "capturing"
  | "error";
export type DriverKind = "mock" | "pico";
export type FlexResBits = 8 | 12 | 14 | 15 | 16;
export type AnalogChannelId = "A" | "B" | "C" | "D";
export type Coupling = "DC" | "AC";
export type ProbeAttenuation = 1 | 10 | 100;
export type DigitalPortId = "PORT0" | "PORT1";
export type TriggerMode = "auto" | "normal" | "single" | "none";
export type TriggerSource = "A" | "B" | "C" | "D" | "EXT" | "PORT0" | "PORT1";
export type TriggerDirection = "rising" | "falling" | "either";
export type ControlMode = "observe" | "manual";
/**
 * Who made the request, as declared by the client: ui (browser) or agent (scope-cli and scripts). A label only, never used for access control. Absent when unknown.
 */
export type RequestSource = "ui" | "agent";
/**
 * Unified deduplicated set of all backend wire error codes across systems.
 */
export type ApiErrorCode =
  | "ConfigNotFound"
  | "ConfigInvalid"
  | "InvalidArgument"
  | "SystemInitFailed"
  | "SystemStartFailed"
  | "SystemStopFailed"
  | "AlreadyRunning"
  | "NotRunning"
  | "InitFailed"
  | "StartFailed"
  | "StopFailed"
  | "InvalidState"
  | "FileNotFound"
  | "ParseError"
  | "InvalidSchema"
  | "UnknownKey"
  | "NotWhitelisted"
  | "TypeMismatch"
  | "ValidationFailed"
  | "IoError"
  | "MissingRequired"
  | "EnumViolation"
  | "SettingsProfileNotFound"
  | "SettingsProfileExists"
  | "SettingsProfileBuiltIn"
  | "SettingsProfileNameInvalid"
  | "SettingsProfileLimitReached"
  | "SettingsProfileNotSaved"
  | "DeviceNotFound"
  | "DeviceBusy"
  | "HardwareReleased"
  | "DriverError"
  | "ManualLockActive"
  | "LeaseNotOwned"
  | "ConfigRevisionMismatch"
  | "CaptureTimeout"
  | "CaptureAborted"
  | "ProfileLoadFailed"
  | "QueueFull"
  | "SampleLimitExceeded"
  | "TimeoutOutOfRange"
  | "NoFreeSlab"
  | "CaptureNotFound"
  | "InvalidCaptureId"
  | "InvalidViewport"
  | "InvalidChannel"
  | "PersistenceFailed"
  | "PluginNotFound"
  | "PluginDisabled"
  | "InvalidPluginParams"
  | "MissingInputChannel"
  | "PluginExecutionFailed"
  | "PortmapCollision"
  | "InvalidTransportConfig"
  | "UnsupportedTransportMode"
  | "BindFailed"
  | "Unauthorized"
  | "InvalidWsTicket"
  | "ForbiddenCidr"
  | "ForbiddenOrigin"
  | "BadRequest"
  | "RequestTimeout"
  | "NotFound";
export type PluginKind = "measurement" | "math" | "decoder";
/**
 * This interface was referenced by `WsWireCatalog`'s JSON-Schema
 * via the `definition` "ConfigTarget".
 */
export type ConfigTarget = "system" | "ui";
/**
 * Discriminated union of client-to-server JSON text messages over /ws/stream.
 *
 * This interface was referenced by `WsWireCatalog`'s JSON-Schema
 * via the `definition` "WsClientMessage".
 */
export type WsClientMessage = WsClientSubscribeMessage | WsClientPingMessage;

/**
 * WebSocket /ws/stream JSON text event envelopes and client control messages for scoped.
 */
export interface WsWireCatalog {
  event_type?: WsEventType;
  server_event?: WsServerEvent;
  client_message?: WsClientMessage;
}
/**
 * This interface was referenced by `WsWireCatalog`'s JSON-Schema
 * via the `definition` "WsHelloEvent".
 */
export interface WsHelloEvent {
  type: "hello";
  source: string;
  timestamp_ns: number;
  correlation_id: string;
  payload: WsHelloPayload;
}
/**
 * This interface was referenced by `WsWireCatalog`'s JSON-Schema
 * via the `definition` "WsHelloPayload".
 */
export interface WsHelloPayload {
  ws_client_id: string;
  node_id: string;
  transport_mode: TransportMode;
  heartbeat_interval_s: number;
  heartbeat_timeout_s: number;
  contract_version: string;
}
/**
 * This interface was referenced by `WsWireCatalog`'s JSON-Schema
 * via the `definition` "WsHardwareStatusChangedEvent".
 */
export interface WsHardwareStatusChangedEvent {
  type: "hardware.status_changed";
  source: string;
  timestamp_ns: number;
  correlation_id: string;
  payload: WsHardwareStatusChangedPayload;
}
/**
 * This interface was referenced by `WsWireCatalog`'s JSON-Schema
 * via the `definition` "WsHardwareStatusChangedPayload".
 */
export interface WsHardwareStatusChangedPayload {
  hardware_state: HardwareState;
  driver: DriverKind;
  profile_id: string;
  variant: string;
  profile_matched: boolean;
  config_revision: number;
  detail?: string;
}
/**
 * This interface was referenced by `WsWireCatalog`'s JSON-Schema
 * via the `definition` "WsHardwareConfigAppliedEvent".
 */
export interface WsHardwareConfigAppliedEvent {
  type: "hardware.config_applied";
  source: string;
  timestamp_ns: number;
  correlation_id: string;
  payload: WsHardwareConfigAppliedPayload;
}
/**
 * This interface was referenced by `WsWireCatalog`'s JSON-Schema
 * via the `definition` "WsHardwareConfigAppliedPayload".
 */
export interface WsHardwareConfigAppliedPayload {
  config_revision: number;
  config: AcquisitionConfig;
}
export interface AcquisitionConfig {
  resolution_bits: FlexResBits;
  sample_rate_hz: number;
  num_samples: number;
  pre_trigger_ratio: number;
  channels: ChannelConfig[];
  digital_ports: DigitalPortConfig[];
  trigger: TriggerConfig;
}
export interface ChannelConfig {
  channel: AnalogChannelId;
  enabled: boolean;
  coupling: Coupling;
  /**
   * Range at the oscilloscope input. The probe tip can measure probe_attenuation times as much.
   */
  range_mv: number;
  offset_v: number;
  probe_attenuation: ProbeAttenuation;
  bandwidth_limit_mhz?: number;
}
export interface DigitalPortConfig {
  port: DigitalPortId;
  enabled: boolean;
  threshold_v: number;
}
export interface TriggerConfig {
  mode: TriggerMode;
  source: TriggerSource;
  direction: TriggerDirection;
  /**
   * Trigger level in volts at the probe tip, like all measured voltages. The driver divides it by probe_attenuation.
   */
  threshold_v: number;
  auto_trigger_ms: number;
  digital_pin?: number;
}
/**
 * This interface was referenced by `WsWireCatalog`'s JSON-Schema
 * via the `definition` "WsHardwareReleasedEvent".
 */
export interface WsHardwareReleasedEvent {
  type: "hardware.released";
  source: string;
  timestamp_ns: number;
  correlation_id: string;
  payload: WsHardwareReleasedPayload;
}
/**
 * This interface was referenced by `WsWireCatalog`'s JSON-Schema
 * via the `definition` "WsHardwareReleasedPayload".
 */
export interface WsHardwareReleasedPayload {
  reason?: string;
}
/**
 * This interface was referenced by `WsWireCatalog`'s JSON-Schema
 * via the `definition` "WsHardwareAcquiredEvent".
 */
export interface WsHardwareAcquiredEvent {
  type: "hardware.acquired";
  source: string;
  timestamp_ns: number;
  correlation_id: string;
  payload: WsHardwareAcquiredPayload;
}
/**
 * This interface was referenced by `WsWireCatalog`'s JSON-Schema
 * via the `definition` "WsHardwareAcquiredPayload".
 */
export interface WsHardwareAcquiredPayload {
  variant: string;
  profile_id: string;
  profile_matched: boolean;
}
/**
 * This interface was referenced by `WsWireCatalog`'s JSON-Schema
 * via the `definition` "WsLeaseChangedEvent".
 */
export interface WsLeaseChangedEvent {
  type: "lease.changed";
  source: string;
  timestamp_ns: number;
  correlation_id: string;
  payload: WsLeaseChangedPayload;
}
/**
 * This interface was referenced by `WsWireCatalog`'s JSON-Schema
 * via the `definition` "WsLeaseChangedPayload".
 */
export interface WsLeaseChangedPayload {
  lease: LeaseStatus;
  reason?: string;
}
export interface LeaseStatus {
  mode: ControlMode;
  holder_id?: string;
  ws_client_id?: string;
  /**
   * Unix time in nanoseconds when the lease was acquired.
   */
  acquired_at_ns?: number;
  /**
   * Unix time in nanoseconds when the lease expires unless renewed.
   */
  expires_at_ns?: number;
  remaining_s?: number;
}
/**
 * This interface was referenced by `WsWireCatalog`'s JSON-Schema
 * via the `definition` "WsCaptureReadyEvent".
 */
export interface WsCaptureReadyEvent {
  type: "capture.ready";
  source: string;
  timestamp_ns: number;
  correlation_id: string;
  payload: WsCaptureReadyPayload;
}
/**
 * This interface was referenced by `WsWireCatalog`'s JSON-Schema
 * via the `definition` "WsCaptureReadyPayload".
 */
export interface WsCaptureReadyPayload {
  capture_id: string;
  config_revision: number;
  metadata: SampleMetadata;
  analog_stats: AnalogChannelStats[];
  digital_summary: DigitalPortSummary[];
  persisted: boolean;
  /**
   * true when the capture exists only in memory and will not be saved to disk.
   */
  temporary: boolean;
  source?: RequestSource;
}
export interface SampleMetadata {
  capture_id: string;
  captured_at_ns: number;
  sample_rate_hz: number;
  sample_interval_ns: number;
  num_samples: number;
  trigger_index: number;
  t_start_ns: number;
  t_end_ns: number;
  resolution_bits: FlexResBits;
  trigger_fired: boolean;
  analog_scales: ChannelScale[];
  enabled_digital_ports: DigitalPortId[];
}
export interface ChannelScale {
  channel: AnalogChannelId;
  volts_per_count: number;
  offset_volts: number;
  range_mv: number;
  probe_attenuation: ProbeAttenuation;
  coupling: Coupling;
  clip_low: number;
  clip_high: number;
}
export interface AnalogChannelStats {
  channel: AnalogChannelId;
  min_v: number;
  max_v: number;
  mean_v: number;
  clipped: boolean;
}
export interface DigitalPortSummary {
  port: DigitalPortId;
  transition_count: number;
  active_pin_mask: number;
}
/**
 * This interface was referenced by `WsWireCatalog`'s JSON-Schema
 * via the `definition` "WsCapturePersistedEvent".
 */
export interface WsCapturePersistedEvent {
  type: "capture.persisted";
  source: string;
  timestamp_ns: number;
  correlation_id: string;
  payload: WsCapturePersistedPayload;
}
/**
 * This interface was referenced by `WsWireCatalog`'s JSON-Schema
 * via the `definition` "WsCapturePersistedPayload".
 */
export interface WsCapturePersistedPayload {
  capture_id: string;
  bytes_written: number;
}
/**
 * This interface was referenced by `WsWireCatalog`'s JSON-Schema
 * via the `definition` "WsCaptureFailedEvent".
 */
export interface WsCaptureFailedEvent {
  type: "capture.failed";
  source: string;
  timestamp_ns: number;
  correlation_id: string;
  payload: WsCaptureFailedPayload;
}
/**
 * This interface was referenced by `WsWireCatalog`'s JSON-Schema
 * via the `definition` "WsCaptureFailedPayload".
 */
export interface WsCaptureFailedPayload {
  request_id?: string;
  /**
   * Present when the capture itself succeeded but could not be saved (PersistenceFailed). It stays in memory only.
   */
  capture_id?: string;
  error: ApiError;
}
/**
 * Canonical structured wire error payload compatible with ws-error-typescript.
 */
export interface ApiError {
  code: ApiErrorCode;
  message: string;
  source: string;
  correlation_id: string;
  severity: "recoverable" | "degraded" | "fatal";
  /**
   * The refused field of an AcquisitionConfig, for example channels[1].range_mv. Left out when no single field is to blame.
   */
  field_path?: string;
}
/**
 * This interface was referenced by `WsWireCatalog`'s JSON-Schema
 * via the `definition` "WsAgentInspectionRecordedEvent".
 */
export interface WsAgentInspectionRecordedEvent {
  type: "agent.inspection_recorded";
  source: string;
  timestamp_ns: number;
  correlation_id: string;
  payload: WsAgentInspectionRecordedPayload;
}
/**
 * This interface was referenced by `WsWireCatalog`'s JSON-Schema
 * via the `definition` "WsAgentInspectionRecordedPayload".
 */
export interface WsAgentInspectionRecordedPayload {
  capture_id: string;
  t_start_ns: number;
  t_end_ns: number;
  channels: string[];
  bins: number;
  source_tool: string;
  summary?: string;
}
/**
 * This interface was referenced by `WsWireCatalog`'s JSON-Schema
 * via the `definition` "WsAnalysisCompletedEvent".
 */
export interface WsAnalysisCompletedEvent {
  type: "analysis.completed";
  source: string;
  timestamp_ns: number;
  correlation_id: string;
  payload: WsAnalysisCompletedPayload;
}
/**
 * This interface was referenced by `WsWireCatalog`'s JSON-Schema
 * via the `definition` "WsAnalysisCompletedPayload".
 */
export interface WsAnalysisCompletedPayload {
  capture_id: string;
  plugin: string;
  kind: PluginKind;
  duration_us: number;
  packet_count?: number;
  /**
   * Start of the analysed window in nanoseconds relative to the trigger.
   */
  t_start_ns?: number;
  /**
   * End of the analysed window in nanoseconds relative to the trigger.
   */
  t_end_ns?: number;
  /**
   * Analog channels and digital pins or ports the plugin was asked to use.
   */
  channels?: string[];
  source?: RequestSource;
}
/**
 * This interface was referenced by `WsWireCatalog`'s JSON-Schema
 * via the `definition` "WsConfigChangedEvent".
 */
export interface WsConfigChangedEvent {
  type: "config.changed";
  source: string;
  timestamp_ns: number;
  correlation_id: string;
  payload: WsConfigChangedPayload;
}
/**
 * This interface was referenced by `WsWireCatalog`'s JSON-Schema
 * via the `definition` "WsConfigChangedPayload".
 */
export interface WsConfigChangedPayload {
  target: ConfigTarget;
  diffs: ConfigFieldDiff[];
}
export interface ConfigFieldDiff {
  system: string;
  field_path: string;
  old_value: unknown;
  new_value: unknown;
  requires_restart: boolean;
}
/**
 * This interface was referenced by `WsWireCatalog`'s JSON-Schema
 * via the `definition` "WsConfigRequiresRestartEvent".
 */
export interface WsConfigRequiresRestartEvent {
  type: "config.requires_restart";
  source: string;
  timestamp_ns: number;
  correlation_id: string;
  payload: WsConfigRequiresRestartPayload;
}
/**
 * Sent when the list of settings that need a restart changes. fields is the whole list; empty means that none does any more.
 *
 * This interface was referenced by `WsWireCatalog`'s JSON-Schema
 * via the `definition` "WsConfigRequiresRestartPayload".
 */
export interface WsConfigRequiresRestartPayload {
  target: ConfigTarget;
  fields: string[];
}
/**
 * This interface was referenced by `WsWireCatalog`'s JSON-Schema
 * via the `definition` "WsConfigRejectedEvent".
 */
export interface WsConfigRejectedEvent {
  type: "config.rejected";
  source: string;
  timestamp_ns: number;
  correlation_id: string;
  payload: WsConfigRejectedPayload;
}
/**
 * This interface was referenced by `WsWireCatalog`'s JSON-Schema
 * via the `definition` "WsConfigRejectedPayload".
 */
export interface WsConfigRejectedPayload {
  target: ConfigTarget;
  field_path: string;
  reason: string;
}
/**
 * This interface was referenced by `WsWireCatalog`'s JSON-Schema
 * via the `definition` "WsSettingsProfilesChangedEvent".
 */
export interface WsSettingsProfilesChangedEvent {
  type: "settings_profiles.changed";
  source: string;
  timestamp_ns: number;
  correlation_id: string;
  payload: WsSettingsProfilesChangedPayload;
}
/**
 * Read GET /api/v1/settings-profiles again.
 *
 * This interface was referenced by `WsWireCatalog`'s JSON-Schema
 * via the `definition` "WsSettingsProfilesChangedPayload".
 */
export interface WsSettingsProfilesChangedPayload {
  active: string;
}
/**
 * Answer to a client ping, sent only to that client.
 *
 * This interface was referenced by `WsWireCatalog`'s JSON-Schema
 * via the `definition` "WsPongEvent".
 */
export interface WsPongEvent {
  type: "pong";
  source: string;
  timestamp_ns: number;
  correlation_id: string;
  payload: WsPongPayload;
}
/**
 * This interface was referenced by `WsWireCatalog`'s JSON-Schema
 * via the `definition` "WsPongPayload".
 */
export interface WsPongPayload {
  /**
   * Copied from the ping that this answers.
   */
  client_ts_ms: number;
}
/**
 * This interface was referenced by `WsWireCatalog`'s JSON-Schema
 * via the `definition` "WsErrorEvent".
 */
export interface WsErrorEvent {
  type: "error";
  source: string;
  timestamp_ns: number;
  correlation_id: string;
  payload: WsErrorPayload;
}
/**
 * This interface was referenced by `WsWireCatalog`'s JSON-Schema
 * via the `definition` "WsErrorPayload".
 */
export interface WsErrorPayload {
  error: ApiError;
}
/**
 * This interface was referenced by `WsWireCatalog`'s JSON-Schema
 * via the `definition` "WsClientSubscribeMessage".
 */
export interface WsClientSubscribeMessage {
  type: "subscribe";
  /**
   * true starts live preview frames for this client, false stops them. Off after connecting.
   */
  preview_enabled?: boolean;
}
/**
 * This interface was referenced by `WsWireCatalog`'s JSON-Schema
 * via the `definition` "WsClientPingMessage".
 */
export interface WsClientPingMessage {
  type: "ping";
  client_ts_ms: number;
}
