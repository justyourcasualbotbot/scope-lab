// GENERATED — do not edit; source: schemas/api.schema.json

export type HealthState = "healthy" | "degraded" | "stopped" | "failed";
export type HardwareState =
  | "disconnected"
  | "released"
  | "idle"
  | "previewing"
  | "capturing"
  | "error";
export type DriverKind = "mock" | "pico";
export type ControlMode = "observe" | "manual";
export type TransportMode = "local" | "lan" | "relay_client";
export type AnalogChannelId = "A" | "B" | "C" | "D";
export type Coupling = "DC" | "AC";
export type ProbeAttenuation = 1 | 10 | 100;
export type FlexResBits = 8 | 12 | 14 | 15 | 16;
export type DigitalPortId = "PORT0" | "PORT1";
export type TriggerSource = "A" | "B" | "C" | "D" | "EXT" | "PORT0" | "PORT1";
export type TriggerMode = "auto" | "normal" | "single" | "none";
export type TriggerDirection = "rising" | "falling" | "either";
export type PluginKind = "measurement" | "math" | "decoder";
/**
 * Who made the request, as declared by the client: ui (browser) or agent (scope-cli and scripts). A label only, never used for access control. Absent when unknown.
 */
export type RequestSource = "ui" | "agent";
/**
 * This interface was referenced by `ApiWireCatalog`'s JSON-Schema
 * via the `definition` "LockAction".
 */
export type LockAction = "acquire" | "release" | "renew";
/**
 * This interface was referenced by `ApiWireCatalog`'s JSON-Schema
 * via the `definition` "UiTheme".
 */
export type UiTheme = "dark" | "light";
/**
 * This interface was referenced by `ApiWireCatalog`'s JSON-Schema
 * via the `definition` "UiViewMode".
 */
export type UiViewMode = "full" | "agent";
/**
 * This interface was referenced by `ApiWireCatalog`'s JSON-Schema
 * via the `definition` "UiRulerUnits".
 */
export type UiRulerUnits = "auto" | "ns" | "us" | "ms" | "s";
/**
 * This interface was referenced by `ApiWireCatalog`'s JSON-Schema
 * via the `definition` "UiUserPreferenceKey".
 */
export type UiUserPreferenceKey =
  | "theme"
  | "default_view_mode"
  | "ruler_units"
  | "activity_log_collapsed";

/**
 * REST API v1 request and response DTO schemas for scoped.
 */
export interface ApiWireCatalog {
  status_response?: StatusResponse;
  capabilities_response?: CapabilitiesResponse;
  hardware_config_response?: HardwareConfigResponse;
  update_hardware_config_request?: UpdateHardwareConfigRequest;
  update_hardware_config_response?: UpdateHardwareConfigResponse;
  capture_request?: CaptureRequest;
  cancel_capture_request?: CancelCaptureRequest;
  cancel_capture_response?: CancelCaptureResponse;
  capture_response?: CaptureResponse;
  capture_list_response?: CaptureListResponse;
  capture_metadata_response?: CaptureMetadataResponse;
  envelope_response?: EnvelopeResponse;
  raw_download_query?: RawDownloadQuery;
  capture_raw_sidecar?: CaptureRawSidecar;
  analyze_request?: AnalyzeRequest;
  analyze_response?: AnalyzeResponse;
  lock_request?: LockRequest;
  force_release_lock_request?: ForceReleaseLockRequest;
  lock_response?: LockResponse;
  hardware_lifecycle_request?: HardwareLifecycleRequest;
  hardware_lifecycle_response?: HardwareLifecycleResponse;
  settings_profile_list_response?: SettingsProfileListResponse;
  use_settings_profile_request?: UseSettingsProfileRequest;
  save_settings_profile_request?: SaveSettingsProfileRequest;
  delete_settings_profile_request?: DeleteSettingsProfileRequest;
  settings_profile_change_response?: SettingsProfileChangeResponse;
  ws_ticket_response?: WsTicketResponse;
  ui_config_response?: UiConfigResponse;
}
/**
 * Response payload for GET /api/v1/status.
 *
 * This interface was referenced by `ApiWireCatalog`'s JSON-Schema
 * via the `definition` "StatusResponse".
 */
export interface StatusResponse {
  node_id: string;
  version: string;
  daemon_health: HealthState;
  systems: SystemsHealthMap;
  hardware_state: HardwareState;
  driver: DriverKind;
  profile_id: string;
  variant: string;
  profile_matched: boolean;
  config_revision: number;
  control_mode: ControlMode;
  lease: LeaseStatus;
  transport_mode: TransportMode;
  auth_required: boolean;
  active_ws_clients: number;
  uptime_s: number;
  /**
   * Settings ("system.field") that need a restart, as the files differ from what runs; empty when none does. Left out when the config system did not answer.
   */
  restart_required?: string[];
  settings_profiles_unread?: SettingsProfilesUnread;
}
/**
 * This interface was referenced by `ApiWireCatalog`'s JSON-Schema
 * via the `definition` "SystemsHealthMap".
 */
export interface SystemsHealthMap {
  config: SystemHealthEntry;
  hardware: SystemHealthEntry;
  acquisition: SystemHealthEntry;
  analysis: SystemHealthEntry;
  transport: SystemHealthEntry;
}
export interface SystemHealthEntry {
  state: HealthState;
  detail?: string;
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
 * The settings profile file could not be read at the start, so scoped has only Default. Left out otherwise, and after the next change of the profiles.
 *
 * This interface was referenced by `ApiWireCatalog`'s JSON-Schema
 * via the `definition` "SettingsProfilesUnread".
 */
export interface SettingsProfilesUnread {
  message: string;
  /**
   * When the file was read; tells one start of scoped from another.
   */
  read_at_ns: number;
}
/**
 * Response payload for GET /api/v1/capabilities.
 *
 * This interface was referenced by `ApiWireCatalog`'s JSON-Schema
 * via the `definition` "CapabilitiesResponse".
 */
export interface CapabilitiesResponse {
  node_id: string;
  variant: string;
  profile_id: string;
  profile_matched: boolean;
  bandwidth_mhz: number;
  analog_channels: AnalogChannelId[];
  couplings: Coupling[];
  voltage_ranges_mv: number[];
  probe_attenuations: ProbeAttenuation[];
  flexres_resolutions_bits: FlexResBits[];
  max_sample_rate_hz: number;
  max_samples_per_capture: number;
  digital_mso_supported: boolean;
  digital_ports: DigitalPortDescriptor[];
  digital_logic_threshold_min_v: number;
  digital_logic_threshold_max_v: number;
  trigger_sources: TriggerSource[];
  trigger_modes: TriggerMode[];
  trigger_directions: TriggerDirection[];
  /**
   * Longest trigger.auto_trigger_ms that this device accepts.
   */
  auto_trigger_ms_max: number;
  awg_present: boolean;
  plugins: PluginDescriptor[];
}
/**
 * This interface was referenced by `ApiWireCatalog`'s JSON-Schema
 * via the `definition` "DigitalPortDescriptor".
 */
export interface DigitalPortDescriptor {
  id: DigitalPortId;
  bit_offset: number;
  pins: string[];
}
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
 * Response payload for GET /api/v1/config.
 *
 * This interface was referenced by `ApiWireCatalog`'s JSON-Schema
 * via the `definition` "HardwareConfigResponse".
 */
export interface HardwareConfigResponse {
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
 * Request payload for PUT /api/v1/config (optional ?dry_run=true).
 *
 * This interface was referenced by `ApiWireCatalog`'s JSON-Schema
 * via the `definition` "UpdateHardwareConfigRequest".
 */
export interface UpdateHardwareConfigRequest {
  config: AcquisitionConfig;
  expected_config_revision?: number;
  holder_id?: string;
}
/**
 * Response payload for PUT /api/v1/config.
 *
 * This interface was referenced by `ApiWireCatalog`'s JSON-Schema
 * via the `definition` "UpdateHardwareConfigResponse".
 */
export interface UpdateHardwareConfigResponse {
  config_revision: number;
  applied: boolean;
  dry_run: boolean;
  config: AcquisitionConfig;
  warnings: string[];
}
/**
 * Request payload for POST /api/v1/capture. num_samples and config apply to this capture only.
 *
 * This interface was referenced by `ApiWireCatalog`'s JSON-Schema
 * via the `definition` "CaptureRequest".
 */
export interface CaptureRequest {
  timeout_ms?: number;
  num_samples?: number;
  config?: AcquisitionConfig;
  expected_config_revision?: number;
  holder_id?: string;
  request_id?: string;
  persist?: boolean;
  source?: RequestSource;
}
/**
 * Request payload for POST /api/v1/capture/cancel. holder_id must match the capture's holder_id when it has one.
 *
 * This interface was referenced by `ApiWireCatalog`'s JSON-Schema
 * via the `definition` "CancelCaptureRequest".
 */
export interface CancelCaptureRequest {
  request_id: string;
  holder_id?: string;
}
/**
 * Response payload for POST /api/v1/capture/cancel. The outcome is reported on the capture request itself.
 *
 * This interface was referenced by `ApiWireCatalog`'s JSON-Schema
 * via the `definition` "CancelCaptureResponse".
 */
export interface CancelCaptureResponse {
  request_id: string;
  accepted: true;
}
/**
 * Response payload for POST /api/v1/capture.
 *
 * This interface was referenced by `ApiWireCatalog`'s JSON-Schema
 * via the `definition` "CaptureResponse".
 */
export interface CaptureResponse {
  capture_id: string;
  request_id?: string;
  deduplicated: boolean;
  config_revision: number;
  metadata: SampleMetadata;
  analog_stats: AnalogChannelStats[];
  digital_summary: DigitalPortSummary[];
  persisted: boolean;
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
 * Response payload for GET /api/v1/captures.
 *
 * This interface was referenced by `ApiWireCatalog`'s JSON-Schema
 * via the `definition` "CaptureListResponse".
 */
export interface CaptureListResponse {
  captures: CaptureListItem[];
}
/**
 * This interface was referenced by `ApiWireCatalog`'s JSON-Schema
 * via the `definition` "CaptureListItem".
 */
export interface CaptureListItem {
  capture_id: string;
  captured_at_ns: number;
  config_revision: number;
  sample_rate_hz: number;
  num_samples: number;
  analog_channels: AnalogChannelId[];
  digital_ports: DigitalPortId[];
  persisted: boolean;
  in_ram: boolean;
  /**
   * true when the capture exists only in memory and will not be saved to disk.
   */
  temporary: boolean;
  /**
   * The capture should have been saved but writing it failed or its files are gone. Only sent when true.
   */
  save_failed?: boolean;
  source?: RequestSource;
}
/**
 * Response payload for GET /api/v1/captures/{id}.
 *
 * This interface was referenced by `ApiWireCatalog`'s JSON-Schema
 * via the `definition` "CaptureMetadataResponse".
 */
export interface CaptureMetadataResponse {
  capture_id: string;
  config_revision: number;
  metadata: SampleMetadata;
  analog_stats: AnalogChannelStats[];
  digital_summary: DigitalPortSummary[];
  persisted: boolean;
  in_ram: boolean;
  /**
   * true when the capture exists only in memory and will not be saved to disk.
   */
  temporary: boolean;
  /**
   * The capture should have been saved but writing it failed or its files are gone. Only sent when true.
   */
  save_failed?: boolean;
  source?: RequestSource;
}
/**
 * Response payload for GET /api/v1/captures/{id}/envelope.
 *
 * This interface was referenced by `ApiWireCatalog`'s JSON-Schema
 * via the `definition` "EnvelopeResponse".
 */
export interface EnvelopeResponse {
  capture_id: string;
  t_start_ns: number;
  t_end_ns: number;
  bin_count: number;
  sample_rate_hz: number;
  analog: AnalogEnvelopeSeries[];
  digital_envelope?: DigitalEnvelopeSeries;
  /**
   * Present only with ?transitions=true and a selected digital port.
   */
  digital_rle?: DigitalRleTransition[];
  /**
   * Present with digital_rle. True when digital_rle covers only the start of the window; request a shorter window for the rest.
   */
  digital_rle_truncated?: boolean;
}
/**
 * This interface was referenced by `ApiWireCatalog`'s JSON-Schema
 * via the `definition` "AnalogEnvelopeSeries".
 */
export interface AnalogEnvelopeSeries {
  channel: AnalogChannelId;
  scale: ChannelScale;
  min_v: number[];
  max_v: number[];
}
/**
 * This interface was referenced by `ApiWireCatalog`'s JSON-Schema
 * via the `definition` "DigitalEnvelopeSeries".
 */
export interface DigitalEnvelopeSeries {
  low_mask: number[];
  high_mask: number[];
  toggle_mask: number[];
}
/**
 * This interface was referenced by `ApiWireCatalog`'s JSON-Schema
 * via the `definition` "DigitalRleTransition".
 */
export interface DigitalRleTransition {
  timestamp_ns: number;
  bitmask: number;
}
/**
 * Query parameters for GET /api/v1/captures/{id}/raw.
 *
 * This interface was referenced by `ApiWireCatalog`'s JSON-Schema
 * via the `definition` "RawDownloadQuery".
 */
export interface RawDownloadQuery {
  part?: "bin" | "json";
}
/**
 * JSON sidecar returned for GET /api/v1/captures/{id}/raw?part=json and persisted alongside <capture_id>.bin.
 *
 * This interface was referenced by `ApiWireCatalog`'s JSON-Schema
 * via the `definition` "CaptureRawSidecar".
 */
export interface CaptureRawSidecar {
  schema_version: string;
  capture_id: string;
  config_revision: number;
  source?: RequestSource;
  bin_format: "soa_int16_le_v1";
  metadata: SampleMetadata;
  analog_stats: AnalogChannelStats[];
  digital_summary: DigitalPortSummary[];
}
/**
 * Request payload for POST /api/v1/analyze.
 *
 * This interface was referenced by `ApiWireCatalog`'s JSON-Schema
 * via the `definition` "AnalyzeRequest".
 */
export interface AnalyzeRequest {
  capture_id: string;
  plugin: string;
  params?: {
    [k: string]: unknown | undefined;
  };
  t_start_ns?: number;
  t_end_ns?: number;
  source?: RequestSource;
}
/**
 * Response payload for POST /api/v1/analyze.
 *
 * This interface was referenced by `ApiWireCatalog`'s JSON-Schema
 * via the `definition` "AnalyzeResponse".
 */
export interface AnalyzeResponse {
  capture_id: string;
  plugin: string;
  kind: PluginKind;
  duration_us: number;
  measurements?: {
    [k: string]: unknown | undefined;
  };
  packets?: DecodedPacket[];
  warnings: string[];
}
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
 * Request payload for POST /api/v1/lock.
 *
 * This interface was referenced by `ApiWireCatalog`'s JSON-Schema
 * via the `definition` "LockRequest".
 */
export interface LockRequest {
  action: LockAction;
  holder_id: string;
  ws_client_id?: string;
}
/**
 * Request payload for POST /api/v1/lock/force-release.
 *
 * This interface was referenced by `ApiWireCatalog`'s JSON-Schema
 * via the `definition` "ForceReleaseLockRequest".
 */
export interface ForceReleaseLockRequest {
  reason?: string;
}
/**
 * Response payload for POST /api/v1/lock and POST /api/v1/lock/force-release.
 *
 * This interface was referenced by `ApiWireCatalog`'s JSON-Schema
 * via the `definition` "LockResponse".
 */
export interface LockResponse {
  lease: LeaseStatus;
  config_revision: number;
}
/**
 * Request payload for POST /api/v1/hardware/release and POST /api/v1/hardware/acquire. holder_id is needed while someone holds the manual lock.
 *
 * This interface was referenced by `ApiWireCatalog`'s JSON-Schema
 * via the `definition` "HardwareLifecycleRequest".
 */
export interface HardwareLifecycleRequest {
  reason?: string;
  holder_id?: string;
}
/**
 * Response payload for POST /api/v1/hardware/release and POST /api/v1/hardware/acquire.
 *
 * This interface was referenced by `ApiWireCatalog`'s JSON-Schema
 * via the `definition` "HardwareLifecycleResponse".
 */
export interface HardwareLifecycleResponse {
  hardware_state: HardwareState;
  released: boolean;
  message: string;
}
/**
 * Response payload for GET /api/v1/settings-profiles. Default comes first, the others follow by name. The active settings can differ from the active profile after PUT /api/v1/config.
 *
 * This interface was referenced by `ApiWireCatalog`'s JSON-Schema
 * via the `definition` "SettingsProfileListResponse".
 */
export interface SettingsProfileListResponse {
  active: string;
  profiles: SettingsProfile[];
}
/**
 * Named oscilloscope settings that scoped keeps on disk. Not a device profile (profile_id).
 *
 * This interface was referenced by `ApiWireCatalog`'s JSON-Schema
 * via the `definition` "SettingsProfile".
 */
export interface SettingsProfile {
  name: string;
  /**
   * true only for Default, which cannot be changed or deleted.
   */
  built_in: boolean;
  config: AcquisitionConfig;
}
/**
 * Request payload for POST /api/v1/settings-profiles/use. holder_id is needed while someone holds the manual lock.
 *
 * This interface was referenced by `ApiWireCatalog`'s JSON-Schema
 * via the `definition` "UseSettingsProfileRequest".
 */
export interface UseSettingsProfileRequest {
  name: string;
  holder_id?: string;
}
/**
 * Request payload for POST /api/v1/settings-profiles/save. Applies config, stores it under name and makes that profile active. create: true refuses an existing name, create: false a missing one.
 *
 * This interface was referenced by `ApiWireCatalog`'s JSON-Schema
 * via the `definition` "SaveSettingsProfileRequest".
 */
export interface SaveSettingsProfileRequest {
  /**
   * 1 to 64 characters without blanks around them and without control characters. Names that differ only in the case of ASCII letters are the same.
   */
  name: string;
  config: AcquisitionConfig;
  create: boolean;
  expected_config_revision?: number;
  holder_id?: string;
}
/**
 * Request payload for POST /api/v1/settings-profiles/delete. Deleting the active profile applies Default first.
 *
 * This interface was referenced by `ApiWireCatalog`'s JSON-Schema
 * via the `definition` "DeleteSettingsProfileRequest".
 */
export interface DeleteSettingsProfileRequest {
  name: string;
  holder_id?: string;
}
/**
 * Response payload for the three POST routes of settings-profiles: the list after the change, and the active settings.
 *
 * This interface was referenced by `ApiWireCatalog`'s JSON-Schema
 * via the `definition` "SettingsProfileChangeResponse".
 */
export interface SettingsProfileChangeResponse {
  active: string;
  profiles: SettingsProfile[];
  config: AcquisitionConfig;
  config_revision: number;
}
/**
 * Response payload for POST /api/v1/auth/ws-ticket (single-use 30 s WebSocket upgrade ticket).
 *
 * This interface was referenced by `ApiWireCatalog`'s JSON-Schema
 * via the `definition` "WsTicketResponse".
 */
export interface WsTicketResponse {
  ticket: string;
  expires_in_s: number;
  expires_at_ns: number;
  single_use: true;
}
/**
 * Response payload for GET /api/v1/ui-config (Tier-1 config/ui.json).
 *
 * This interface was referenced by `ApiWireCatalog`'s JSON-Schema
 * via the `definition` "UiConfigResponse".
 */
export interface UiConfigResponse {
  schema_version: string;
  theme: UiTheme;
  default_view_mode: UiViewMode;
  activity_log_limit: number;
  stream_max_fps: number;
  ruler_units: UiRulerUnits;
  activity_log_collapsed: boolean;
  /**
   * Keys in config/ui.json that scoped does not know and ignores. Empty when the file is fine.
   */
  unknown_keys: string[];
  user_preference_whitelist: UiUserPreferenceKey[];
}
