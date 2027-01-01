#ifndef SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_WS_EVENT_BRIDGE_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_WS_EVENT_BRIDGE_H_

#include <systems/acquisition/acquisition_types.h>
#include <systems/analysis/analysis_types.h>
#include <systems/config/config_types.h>
#include <systems/hardware/hardware_types.h>
#include <systems/transport/transport_types.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "details/systems/transport/api_error_mapper.h"

namespace ws::details::transport {

inline constexpr std::string_view kWsContractVersion = "0.1.0";

// Parsed client-to-server control message matching
// schemas/ws_events.schema.json#/definitions/WsClientMessage.
enum class WsClientMessageKind : std::uint8_t {
  Subscribe,
  Ping,
};

struct ParsedWsClientMessage {
  WsClientMessageKind kind = WsClientMessageKind::Ping;
  std::optional<bool> preview_enabled = std::nullopt;
  std::uint64_t client_ts_ms = 0;
};

[[nodiscard]] std::int64_t current_wall_timestamp_ns() noexcept;

[[nodiscard]] std::string format_bus_correlation_id(
    std::uint64_t bus_corr_id, std::string_view prefix = "evt");

[[nodiscard]] ws::systems::transport::TransportResult<ParsedWsClientMessage>
parse_ws_client_message(std::string_view text);

// Encodes PreviewEnvelopeReady ONCE into a shared immutable binary SCPF v1
// frame buffer for zero-copy fan-out to all connected WebSocket sessions.
[[nodiscard]] ws::systems::transport::TransportResult<
    std::shared_ptr<const std::vector<std::byte>>>
encode_preview_frame_shared(
    const ws::systems::acquisition::PreviewEnvelopeReady& preview);

// ---------------------------------------------------------------------------
// JSON text event builders matching schemas/ws_events.schema.json
// ---------------------------------------------------------------------------

[[nodiscard]] nlohmann::json build_ws_hello_event(
    std::string_view ws_client_id, std::string_view node_id,
    ws::systems::transport::TransportMode mode,
    std::uint32_t heartbeat_interval_s, std::uint32_t heartbeat_timeout_s,
    std::string_view correlation_id, std::int64_t timestamp_ns);

// Answers a client ping; send it to that client only.
[[nodiscard]] nlohmann::json build_ws_pong_event(
    std::uint64_t client_ts_ms, std::string_view correlation_id,
    std::int64_t timestamp_ns);

[[nodiscard]] nlohmann::json build_ws_error_event(
    const MappedApiError& err, std::string_view correlation_id,
    std::int64_t timestamp_ns);

[[nodiscard]] nlohmann::json build_ws_hardware_status_changed_event(
    const ws::systems::hardware::HardwareStatusChanged& ev,
    std::string_view correlation_id, std::int64_t timestamp_ns);

[[nodiscard]] nlohmann::json build_ws_hardware_config_applied_event(
    const ws::systems::hardware::HardwareConfigApplied& ev,
    std::string_view correlation_id, std::int64_t timestamp_ns);

[[nodiscard]] nlohmann::json build_ws_hardware_released_event(
    const ws::systems::hardware::HardwareReleasedEvent& ev,
    std::string_view correlation_id, std::int64_t timestamp_ns);

[[nodiscard]] nlohmann::json build_ws_hardware_acquired_event(
    const ws::systems::hardware::HardwareAcquiredEvent& ev,
    std::string_view correlation_id, std::int64_t timestamp_ns);

[[nodiscard]] nlohmann::json build_ws_lease_changed_event(
    const ws::systems::hardware::LeaseChanged& ev,
    std::string_view correlation_id, std::int64_t timestamp_ns);

[[nodiscard]] nlohmann::json build_ws_capture_ready_event(
    const ws::systems::acquisition::CaptureReady& ev,
    std::string_view correlation_id, std::int64_t timestamp_ns);

[[nodiscard]] nlohmann::json build_ws_capture_persisted_event(
    const ws::systems::acquisition::CapturePersisted& ev,
    std::string_view correlation_id, std::int64_t timestamp_ns);

[[nodiscard]] nlohmann::json build_ws_capture_failed_event(
    const ws::systems::acquisition::CaptureFailed& ev,
    std::string_view correlation_id, std::int64_t timestamp_ns);

[[nodiscard]] nlohmann::json build_ws_agent_inspection_recorded_event(
    const ws::systems::acquisition::AgentInspectionRecorded& ev,
    std::string_view correlation_id, std::int64_t timestamp_ns);

[[nodiscard]] nlohmann::json build_ws_analysis_completed_event(
    const ws::systems::analysis::AnalysisCompleted& ev,
    std::string_view correlation_id, std::int64_t timestamp_ns);

[[nodiscard]] nlohmann::json build_ws_config_changed_event(
    const ws::systems::config::ConfigChanged& ev,
    std::string_view correlation_id, std::int64_t timestamp_ns);

[[nodiscard]] nlohmann::json build_ws_ui_config_updated_event(
    const ws::systems::config::UiConfigUpdated& ev,
    std::string_view correlation_id, std::int64_t timestamp_ns);

[[nodiscard]] nlohmann::json build_ws_config_requires_restart_event(
    const ws::systems::config::ConfigRequiresRestart& ev,
    std::string_view correlation_id, std::int64_t timestamp_ns);

[[nodiscard]] nlohmann::json build_ws_config_rejected_event(
    const ws::systems::config::ConfigRejected& ev,
    std::string_view correlation_id, std::int64_t timestamp_ns);

[[nodiscard]] nlohmann::json build_ws_settings_profiles_changed_event(
    const ws::systems::config::SettingsProfilesChanged& ev,
    std::string_view correlation_id, std::int64_t timestamp_ns);

}  // namespace ws::details::transport

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_WS_EVENT_BRIDGE_H_
