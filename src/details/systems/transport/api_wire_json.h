#ifndef SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_API_WIRE_JSON_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_API_WIRE_JSON_H_

#include <systems/acquisition/acquisition_types.h>
#include <systems/analysis/analysis_types.h>
#include <systems/config/config_types.h>
#include <systems/hardware/hardware_types.h>
#include <systems/transport/transport_types.h>

#include <cstdint>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "details/systems/transport/api_error_mapper.h"
#include "details/systems/transport/auth_middleware.h"

namespace ws::details::transport {

// Parsed request DTOs validated strictly against schemas/api.schema.json
// (additionalProperties: false).
struct ParsedUpdateHardwareConfigRequest {
  ws::systems::hardware::AcquisitionConfig config;
  std::optional<std::uint64_t> expected_config_revision = std::nullopt;
  std::optional<std::string> holder_id = std::nullopt;
};

struct ParsedCaptureRequest {
  std::optional<std::uint32_t> timeout_ms = std::nullopt;
  std::optional<std::uint64_t> num_samples = std::nullopt;
  std::optional<std::string> config_override_json = std::nullopt;
  std::optional<std::uint64_t> expected_config_revision = std::nullopt;
  std::optional<std::string> holder_id = std::nullopt;
  std::optional<std::string> request_id = std::nullopt;
  std::optional<bool> persist = std::nullopt;
  std::optional<ws::RequestSource> source = std::nullopt;
};

enum class LockAction : std::uint8_t {
  Acquire,
  Release,
  Renew,
};

struct ParsedLockRequest {
  LockAction action = LockAction::Acquire;
  std::string holder_id;
  std::optional<std::string> ws_client_id = std::nullopt;
};

// POST /api/v1/hardware/release and /hardware/acquire.
struct ParsedLifecycleRequest {
  std::string reason;
  std::optional<std::string> holder_id = std::nullopt;
};

// Aggregated inputs for GET /api/v1/status serialization.
struct StatusResponseInput {
  std::string node_id;
  std::string version{"0.1.0"};
  double uptime_s = 0.0;
  ws::systems::hardware::HardwareStatusSnapshot hardware;
  ws::systems::transport::TransportMode transport_mode =
      ws::systems::transport::TransportMode::Local;
  bool auth_required = false;
  std::size_t active_ws_clients = 0;
  // Optional JSON object string from AppStatusJsonProviderFn containing
  // daemon_health, systems, version, and/or uptime_s.
  std::string app_status_json;
  // Empty when ConfigSystem did not answer: its fields are then left out.
  std::optional<ws::systems::config::ConfigStateSnapshot> config_state;
};

// ---------------------------------------------------------------------------
// Strict request JSON parsers (additionalProperties: false)
// ---------------------------------------------------------------------------

[[nodiscard]] ws::systems::transport::TransportResult<
    ws::systems::hardware::AcquisitionConfig>
parse_acquisition_config_json(const nlohmann::json& obj);

[[nodiscard]] ws::systems::transport::TransportResult<
    ParsedUpdateHardwareConfigRequest>
parse_update_hardware_config_request(std::string_view body);

[[nodiscard]] ws::systems::transport::TransportResult<ParsedCaptureRequest>
parse_capture_request(std::string_view body);

[[nodiscard]] ws::systems::transport::TransportResult<
    ws::systems::analysis::AnalyzeRequest>
parse_analyze_request(std::string_view body);

[[nodiscard]] ws::systems::transport::TransportResult<ParsedLockRequest>
parse_lock_request(std::string_view body);

[[nodiscard]] ws::systems::transport::TransportResult<
    ws::systems::acquisition::CancelCapture>
parse_cancel_capture_request(std::string_view body);

[[nodiscard]] ws::systems::transport::TransportResult<std::string>
parse_optional_reason_request(std::string_view body);

[[nodiscard]] ws::systems::transport::TransportResult<ParsedLifecycleRequest>
parse_lifecycle_request(std::string_view body);

// These leave not_after to the caller.
[[nodiscard]] ws::systems::transport::TransportResult<
    ws::systems::config::UseSettingsProfile>
parse_use_settings_profile_request(std::string_view body);

[[nodiscard]] ws::systems::transport::TransportResult<
    ws::systems::config::SaveSettingsProfile>
parse_save_settings_profile_request(std::string_view body);

[[nodiscard]] ws::systems::transport::TransportResult<
    ws::systems::config::DeleteSettingsProfile>
parse_delete_settings_profile_request(std::string_view body);

[[nodiscard]] ws::systems::transport::TransportResult<void>
validate_empty_object_request(std::string_view body);

// ---------------------------------------------------------------------------
// Canonical response & shared DTO serializers
// (schemas/{common,api}.schema.json)
// ---------------------------------------------------------------------------

[[nodiscard]] nlohmann::json serialize_acquisition_config(
    const ws::systems::hardware::AcquisitionConfig& config);

[[nodiscard]] nlohmann::json serialize_lease_status(
    const ws::systems::hardware::LeaseStatus& lease);

[[nodiscard]] nlohmann::json serialize_channel_scale(
    const ws::systems::acquisition::ChannelScale& scale);

[[nodiscard]] nlohmann::json serialize_sample_metadata(
    const ws::systems::acquisition::SampleMetadata& metadata);

[[nodiscard]] nlohmann::json serialize_analog_stats_array(
    const std::vector<ws::systems::acquisition::AnalogStats>& stats);

[[nodiscard]] nlohmann::json serialize_digital_summary_array(
    const std::vector<ws::systems::acquisition::DigitalPortSummary>& summary);

[[nodiscard]] nlohmann::json serialize_plugin_descriptor(
    const ws::systems::analysis::PluginDescriptor& plugin);

[[nodiscard]] nlohmann::json build_status_response_json(
    const StatusResponseInput& input);

[[nodiscard]] nlohmann::json build_capabilities_response_json(
    std::string_view node_id,
    const ws::systems::hardware::DeviceCapabilities& caps,
    const ws::systems::acquisition::AcquisitionLimits& limits,
    const std::vector<ws::systems::analysis::PluginDescriptor>& plugins);

[[nodiscard]] nlohmann::json build_hardware_config_response_json(
    std::uint64_t config_revision,
    const ws::systems::hardware::AcquisitionConfig& config);

[[nodiscard]] nlohmann::json build_update_hardware_config_response_json(
    const ws::systems::hardware::HardwareConfigOperationResult& result);

[[nodiscard]] nlohmann::json build_capture_response_json(
    const ws::systems::acquisition::CaptureSummary& summary);

[[nodiscard]] nlohmann::json build_capture_list_response_json(
    const ws::systems::acquisition::CaptureListResult& list);

[[nodiscard]] nlohmann::json build_capture_metadata_response_json(
    const ws::systems::acquisition::CaptureSummary& summary);

[[nodiscard]] nlohmann::json build_envelope_response_json(
    const ws::systems::acquisition::EnvelopePayload& envelope);

[[nodiscard]] nlohmann::json build_analyze_response_json(
    const ws::systems::analysis::AnalyzeResult& result);

[[nodiscard]] nlohmann::json build_lock_response_json(
    const ws::systems::hardware::LeaseOperationResult& result);

[[nodiscard]] nlohmann::json build_hardware_lifecycle_response_json(
    const ws::systems::hardware::HardwareLifecycleResult& result);

[[nodiscard]] nlohmann::json build_ui_config_response_json(
    const ws::systems::config::UiConfigSnapshot& snapshot);

[[nodiscard]] nlohmann::json build_settings_profile_list_response_json(
    const ws::systems::config::SettingsProfileList& list);

[[nodiscard]] nlohmann::json build_settings_profile_change_response_json(
    const ws::systems::config::SettingsProfileChange& change);

[[nodiscard]] nlohmann::json build_ws_ticket_response_json(
    const WsTicket& ticket);

}  // namespace ws::details::transport

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_API_WIRE_JSON_H_
