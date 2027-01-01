// GENERATED — do not edit; source: schemas/common.schema.json

/**
 * This interface was referenced by `CommonWireCatalog`'s JSON-Schema
 * via the `definition` "ErrorDomain".
 */
export type ErrorDomain =
  | "app"
  | "system"
  | "config"
  | "hardware"
  | "acquisition"
  | "analysis"
  | "transport";
/**
 * This interface was referenced by `CommonWireCatalog`'s JSON-Schema
 * via the `definition` "AppErrorCode".
 */
export type AppErrorCode =
  | "InvalidArgument"
  | "ConfigNotFound"
  | "ConfigInvalid"
  | "SystemInitFailed"
  | "SystemStartFailed"
  | "SystemStopFailed"
  | "AlreadyRunning"
  | "NotRunning";
/**
 * This interface was referenced by `CommonWireCatalog`'s JSON-Schema
 * via the `definition` "SystemErrorCode".
 */
export type SystemErrorCode = "InitFailed" | "StartFailed" | "StopFailed" | "InvalidState";
/**
 * This interface was referenced by `CommonWireCatalog`'s JSON-Schema
 * via the `definition` "ConfigErrorCode".
 */
export type ConfigErrorCode =
  | "FileNotFound"
  | "ParseError"
  | "InvalidSchema"
  | "UnknownKey"
  | "NotWhitelisted"
  | "TypeMismatch"
  | "ValidationFailed"
  | "IoError"
  | "MissingRequired"
  | "EnumViolation";
/**
 * This interface was referenced by `CommonWireCatalog`'s JSON-Schema
 * via the `definition` "SettingsProfileErrorCode".
 */
export type SettingsProfileErrorCode =
  | "SettingsProfileNotFound"
  | "SettingsProfileExists"
  | "SettingsProfileBuiltIn"
  | "SettingsProfileNameInvalid"
  | "SettingsProfileLimitReached"
  | "SettingsProfileNotSaved";
/**
 * This interface was referenced by `CommonWireCatalog`'s JSON-Schema
 * via the `definition` "HardwareErrorCode".
 */
export type HardwareErrorCode =
  | "DeviceNotFound"
  | "DeviceBusy"
  | "HardwareReleased"
  | "DriverError"
  | "ManualLockActive"
  | "LeaseNotOwned"
  | "ConfigInvalid"
  | "ConfigRevisionMismatch"
  | "CaptureTimeout"
  | "CaptureAborted"
  | "ProfileLoadFailed"
  | "QueueFull";
/**
 * This interface was referenced by `CommonWireCatalog`'s JSON-Schema
 * via the `definition` "AcquisitionErrorCode".
 */
export type AcquisitionErrorCode =
  | "SampleLimitExceeded"
  | "TimeoutOutOfRange"
  | "NoFreeSlab"
  | "CaptureNotFound"
  | "InvalidCaptureId"
  | "InvalidViewport"
  | "InvalidChannel"
  | "PersistenceFailed"
  | "QueueFull";
/**
 * This interface was referenced by `CommonWireCatalog`'s JSON-Schema
 * via the `definition` "AnalysisErrorCode".
 */
export type AnalysisErrorCode =
  | "PluginNotFound"
  | "PluginDisabled"
  | "InvalidPluginParams"
  | "MissingInputChannel"
  | "PluginExecutionFailed"
  | "QueueFull";
/**
 * This interface was referenced by `CommonWireCatalog`'s JSON-Schema
 * via the `definition` "TransportErrorCode".
 */
export type TransportErrorCode =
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
/**
 * Unified deduplicated set of all backend wire error codes across systems.
 *
 * This interface was referenced by `CommonWireCatalog`'s JSON-Schema
 * via the `definition` "ApiErrorCode".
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
/**
 * This interface was referenced by `CommonWireCatalog`'s JSON-Schema
 * via the `definition` "HealthState".
 */
export type HealthState = "healthy" | "degraded" | "stopped" | "failed";
/**
 * This interface was referenced by `CommonWireCatalog`'s JSON-Schema
 * via the `definition` "HardwareState".
 */
export type HardwareState =
  | "disconnected"
  | "released"
  | "idle"
  | "previewing"
  | "capturing"
  | "error";
/**
 * This interface was referenced by `CommonWireCatalog`'s JSON-Schema
 * via the `definition` "ControlMode".
 */
export type ControlMode = "observe" | "manual";
/**
 * This interface was referenced by `CommonWireCatalog`'s JSON-Schema
 * via the `definition` "TransportMode".
 */
export type TransportMode = "local" | "lan" | "relay_client";
/**
 * This interface was referenced by `CommonWireCatalog`'s JSON-Schema
 * via the `definition` "DriverKind".
 */
export type DriverKind = "mock" | "pico";
/**
 * This interface was referenced by `CommonWireCatalog`'s JSON-Schema
 * via the `definition` "AnalogChannelId".
 */
export type AnalogChannelId = "A" | "B" | "C" | "D";
/**
 * This interface was referenced by `CommonWireCatalog`'s JSON-Schema
 * via the `definition` "DigitalPortId".
 */
export type DigitalPortId = "PORT0" | "PORT1";
/**
 * This interface was referenced by `CommonWireCatalog`'s JSON-Schema
 * via the `definition` "Coupling".
 */
export type Coupling = "DC" | "AC";
/**
 * This interface was referenced by `CommonWireCatalog`'s JSON-Schema
 * via the `definition` "ProbeAttenuation".
 */
export type ProbeAttenuation = 1 | 10 | 100;
/**
 * This interface was referenced by `CommonWireCatalog`'s JSON-Schema
 * via the `definition` "FlexResBits".
 */
export type FlexResBits = 8 | 12 | 14 | 15 | 16;
/**
 * This interface was referenced by `CommonWireCatalog`'s JSON-Schema
 * via the `definition` "TriggerSource".
 */
export type TriggerSource = "A" | "B" | "C" | "D" | "EXT" | "PORT0" | "PORT1";
/**
 * This interface was referenced by `CommonWireCatalog`'s JSON-Schema
 * via the `definition` "TriggerMode".
 */
export type TriggerMode = "auto" | "normal" | "single" | "none";
/**
 * This interface was referenced by `CommonWireCatalog`'s JSON-Schema
 * via the `definition` "TriggerDirection".
 */
export type TriggerDirection = "rising" | "falling" | "either";
/**
 * This interface was referenced by `CommonWireCatalog`'s JSON-Schema
 * via the `definition` "PluginKind".
 */
export type PluginKind = "measurement" | "math" | "decoder";
/**
 * Who made the request, as declared by the client: ui (browser) or agent (scope-cli and scripts). A label only, never used for access control. Absent when unknown.
 *
 * This interface was referenced by `CommonWireCatalog`'s JSON-Schema
 * via the `definition` "RequestSource".
 */
export type RequestSource = "ui" | "agent";

/**
 * Shared wire-level primitives, error payloads, hardware configuration types, and capture metadata types for scope-lab.
 */
export interface CommonWireCatalog {
  error_domain?: ErrorDomain;
  app_error_code?: AppErrorCode;
  system_error_code?: SystemErrorCode;
  config_error_code?: ConfigErrorCode;
  settings_profile_error_code?: SettingsProfileErrorCode;
  hardware_error_code?: HardwareErrorCode;
  acquisition_error_code?: AcquisitionErrorCode;
  analysis_error_code?: AnalysisErrorCode;
  transport_error_code?: TransportErrorCode;
  api_error_code?: ApiErrorCode;
  api_error?: ApiError;
  health_state?: HealthState;
  system_health_entry?: SystemHealthEntry;
  hardware_state?: HardwareState;
  control_mode?: ControlMode;
  transport_mode?: TransportMode;
  driver_kind?: DriverKind;
  analog_channel_id?: AnalogChannelId;
  digital_port_id?: DigitalPortId;
  coupling?: Coupling;
  probe_attenuation?: ProbeAttenuation;
  flexres_bits?: FlexResBits;
  trigger_source?: TriggerSource;
  trigger_mode?: TriggerMode;
  trigger_direction?: TriggerDirection;
  channel_config?: ChannelConfig;
  digital_port_config?: DigitalPortConfig;
  trigger_config?: TriggerConfig;
  acquisition_config?: AcquisitionConfig;
  lease_status?: LeaseStatus;
  channel_scale?: ChannelScale;
  sample_metadata?: SampleMetadata;
  analog_channel_stats?: AnalogChannelStats;
  digital_port_summary?: DigitalPortSummary;
  plugin_kind?: PluginKind;
  plugin_descriptor?: PluginDescriptor;
  decoded_packet?: DecodedPacket;
  config_field_diff?: ConfigFieldDiff;
}
/**
 * Canonical structured wire error payload compatible with ws-error-typescript.
 *
 * This interface was referenced by `CommonWireCatalog`'s JSON-Schema
 * via the `definition` "ApiError".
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
 * This interface was referenced by `CommonWireCatalog`'s JSON-Schema
 * via the `definition` "SystemHealthEntry".
 */
export interface SystemHealthEntry {
  state: HealthState;
  detail?: string;
}
/**
 * This interface was referenced by `CommonWireCatalog`'s JSON-Schema
 * via the `definition` "ChannelConfig".
 */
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
/**
 * This interface was referenced by `CommonWireCatalog`'s JSON-Schema
 * via the `definition` "DigitalPortConfig".
 */
export interface DigitalPortConfig {
  port: DigitalPortId;
  enabled: boolean;
  threshold_v: number;
}
/**
 * This interface was referenced by `CommonWireCatalog`'s JSON-Schema
 * via the `definition` "TriggerConfig".
 */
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
 * This interface was referenced by `CommonWireCatalog`'s JSON-Schema
 * via the `definition` "AcquisitionConfig".
 */
export interface AcquisitionConfig {
  resolution_bits: FlexResBits;
  sample_rate_hz: number;
  num_samples: number;
  pre_trigger_ratio: number;
  channels: ChannelConfig[];
  digital_ports: DigitalPortConfig[];
  trigger: TriggerConfig;
}
/**
 * This interface was referenced by `CommonWireCatalog`'s JSON-Schema
 * via the `definition` "LeaseStatus".
 */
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
 * This interface was referenced by `CommonWireCatalog`'s JSON-Schema
 * via the `definition` "ChannelScale".
 */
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
/**
 * This interface was referenced by `CommonWireCatalog`'s JSON-Schema
 * via the `definition` "SampleMetadata".
 */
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
/**
 * This interface was referenced by `CommonWireCatalog`'s JSON-Schema
 * via the `definition` "AnalogChannelStats".
 */
export interface AnalogChannelStats {
  channel: AnalogChannelId;
  min_v: number;
  max_v: number;
  mean_v: number;
  clipped: boolean;
}
/**
 * This interface was referenced by `CommonWireCatalog`'s JSON-Schema
 * via the `definition` "DigitalPortSummary".
 */
export interface DigitalPortSummary {
  port: DigitalPortId;
  transition_count: number;
  active_pin_mask: number;
}
/**
 * This interface was referenced by `CommonWireCatalog`'s JSON-Schema
 * via the `definition` "PluginDescriptor".
 */
export interface PluginDescriptor {
  id: string;
  kind: PluginKind;
  version: string;
  compiled: boolean;
  enabled: boolean;
  description: string;
  params_schema: {
    [k: string]: unknown | undefined;
  };
}
/**
 * This interface was referenced by `CommonWireCatalog`'s JSON-Schema
 * via the `definition` "DecodedPacket".
 */
export interface DecodedPacket {
  protocol: string;
  t_start_ns: number;
  t_end_ns: number;
  summary: string;
  error?: string;
  fields: {
    [k: string]: unknown | undefined;
  };
}
/**
 * This interface was referenced by `CommonWireCatalog`'s JSON-Schema
 * via the `definition` "ConfigFieldDiff".
 */
export interface ConfigFieldDiff {
  system: string;
  field_path: string;
  old_value: unknown;
  new_value: unknown;
  requires_restart: boolean;
}
