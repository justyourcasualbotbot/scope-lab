#include "details/systems/transport/ws_event_bridge.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "details/systems/transport/api_wire_json.h"
#include "details/systems/transport/binary_ws_codec.h"

namespace ws::details::transport {

namespace {

using ws::systems::acquisition::CaptureError;
using ws::systems::config::ConfigFieldDiff;
using ws::systems::config::ConfigTarget;
using ws::systems::transport::TransportError;
using ws::systems::transport::TransportErrorCode;
using ws::systems::transport::TransportMode;
using ws::systems::transport::TransportResult;

constexpr std::uint32_t kMinSubscribeBins = 64U;
constexpr std::uint32_t kMaxSubscribeBins = 16384U;

[[nodiscard]] TransportError make_ws_parse_error(std::string message) {
  return ws::make_error(TransportErrorCode::BadRequest, std::move(message),
                        std::string("transport"));
}

[[nodiscard]] std::string non_empty_corr_id(std::string_view correlation_id) {
  if (!correlation_id.empty()) {
    return std::string(correlation_id);
  }
  return format_bus_correlation_id(0U, "evt");
}

[[nodiscard]] nlohmann::json make_envelope(std::string_view type,
                                           std::string_view source,
                                           std::string_view correlation_id,
                                           std::int64_t timestamp_ns,
                                           nlohmann::json payload) {
  return nlohmann::json{
      {"type", std::string(type)},
      {"source", std::string(source.empty() ? "transport" : source)},
      {"timestamp_ns", std::max<std::int64_t>(0, timestamp_ns)},
      {"correlation_id", non_empty_corr_id(correlation_id)},
      {"payload", std::move(payload)},
  };
}

[[nodiscard]] nlohmann::json parse_diff_value_json(std::string_view raw) {
  if (raw.empty()) {
    return nullptr;
  }
  nlohmann::json parsed =
      nlohmann::json::parse(raw.begin(), raw.end(), nullptr, false);
  if (parsed.is_discarded()) {
    return std::string(raw);
  }
  return parsed;
}

[[nodiscard]] nlohmann::json serialize_config_diffs(
    const std::vector<ConfigFieldDiff>& diffs,
    std::string_view fallback_system) {
  nlohmann::json arr = nlohmann::json::array();
  for (const auto& diff : diffs) {
    const std::string sys_name =
        diff.system.empty()
            ? std::string(fallback_system.empty() ? "config" : fallback_system)
            : diff.system;
    const std::string field_path =
        diff.field_path.empty() ? std::string("unknown") : diff.field_path;
    arr.push_back(nlohmann::json{
        {"system", sys_name},
        {"field_path", field_path},
        {"old_value", parse_diff_value_json(diff.old_value_json)},
        {"new_value", parse_diff_value_json(diff.new_value_json)},
        {"requires_restart", diff.requires_restart},
    });
  }
  return arr;
}

[[nodiscard]] TransportResult<std::vector<std::string>>
parse_subscribe_channels(const nlohmann::json& val) {
  if (!val.is_array()) {
    return std::unexpected(make_ws_parse_error(
        "Field 'channels' must be an array of non-empty strings"));
  }
  std::vector<std::string> channels;
  channels.reserve(val.size());
  for (const auto& item : val) {
    if (!item.is_string() || item.get_ref<const std::string&>().empty()) {
      return std::unexpected(make_ws_parse_error(
          "Each entry in 'channels' must be a non-empty string"));
    }
    channels.push_back(item.get<std::string>());
  }
  return channels;
}

[[nodiscard]] TransportResult<ParsedWsClientMessage> parse_subscribe_message(
    const nlohmann::json& obj) {
  ParsedWsClientMessage msg;
  msg.kind = WsClientMessageKind::Subscribe;
  for (const auto& [key, val] : obj.items()) {
    if (key == "type") {
      continue;
    }
    if (key == "preview_enabled") {
      if (!val.is_boolean()) {
        return std::unexpected(
            make_ws_parse_error("Field 'preview_enabled' must be a boolean"));
      }
      msg.preview_enabled = val.get<bool>();
      continue;
    }
    if (key == "preview_bins") {
      if (!val.is_number_integer() || val.is_boolean()) {
        return std::unexpected(
            make_ws_parse_error("Field 'preview_bins' must be an integer"));
      }
      const auto bins = val.get<std::int64_t>();
      if (std::cmp_less(bins, kMinSubscribeBins) ||
          std::cmp_greater(bins, kMaxSubscribeBins)) {
        return std::unexpected(make_ws_parse_error(
            "Field 'preview_bins' must be in range [64, 16384]"));
      }
      msg.preview_bins = static_cast<std::uint32_t>(bins);
      continue;
    }
    if (key == "channels") {
      auto parsed = parse_subscribe_channels(val);
      if (!parsed.has_value()) {
        return std::unexpected(std::move(parsed.error()));
      }
      msg.channels = std::move(*parsed);
      continue;
    }
    return std::unexpected(make_ws_parse_error(
        "Unknown field '" + key + "' in WebSocket subscribe message"));
  }
  return msg;
}

[[nodiscard]] TransportResult<ParsedWsClientMessage> parse_ping_message(
    const nlohmann::json& obj) {
  ParsedWsClientMessage msg;
  msg.kind = WsClientMessageKind::Ping;
  bool has_client_ts = false;
  for (const auto& [key, val] : obj.items()) {
    if (key == "type") {
      continue;
    }
    if (key == "client_ts_ms") {
      if ((!val.is_number_integer() && !val.is_number_unsigned()) ||
          val.is_boolean()) {
        return std::unexpected(make_ws_parse_error(
            "Field 'client_ts_ms' must be a non-negative integer"));
      }
      if (val.is_number_integer() && val.get<std::int64_t>() < 0) {
        return std::unexpected(
            make_ws_parse_error("Field 'client_ts_ms' must be >= 0"));
      }
      msg.client_ts_ms = val.get<std::uint64_t>();
      has_client_ts = true;
      continue;
    }
    return std::unexpected(make_ws_parse_error("Unknown field '" + key +
                                               "' in WebSocket ping message"));
  }
  if (!has_client_ts) {
    return std::unexpected(make_ws_parse_error(
        "WebSocket ping message requires integer field 'client_ts_ms'"));
  }
  return msg;
}

}  // namespace

std::int64_t current_wall_timestamp_ns() noexcept {
  const auto dur = std::chrono::system_clock::now().time_since_epoch();
  return std::max<std::int64_t>(
      0, std::chrono::duration_cast<std::chrono::nanoseconds>(dur).count());
}

std::string format_bus_correlation_id(std::uint64_t bus_corr_id,
                                      std::string_view prefix) {
  if (bus_corr_id != 0U) {
    return std::string(prefix) + "-" + std::to_string(bus_corr_id);
  }
  static std::atomic<std::uint64_t> seq{1U};
  const std::uint64_t id = seq.fetch_add(1U, std::memory_order_relaxed);
  return std::string(prefix) + "-" + std::to_string(id);
}

TransportResult<ParsedWsClientMessage> parse_ws_client_message(
    std::string_view text) {
  nlohmann::json parsed =
      nlohmann::json::parse(text.begin(), text.end(), nullptr, false);
  if (parsed.is_discarded()) {
    return std::unexpected(
        make_ws_parse_error("Malformed JSON in WebSocket client message"));
  }
  if (!parsed.is_object()) {
    return std::unexpected(
        make_ws_parse_error("WebSocket client message must be a JSON object"));
  }
  const auto type_it = parsed.find("type");
  if (type_it == parsed.end() || !type_it->is_string()) {
    return std::unexpected(make_ws_parse_error(
        "WebSocket client message requires string field 'type'"));
  }
  const auto& type_str = type_it->get_ref<const std::string&>();
  if (type_str == "subscribe") {
    return parse_subscribe_message(parsed);
  }
  if (type_str == "ping") {
    return parse_ping_message(parsed);
  }
  return std::unexpected(make_ws_parse_error(
      "Unsupported WebSocket client message type '" + type_str + "'"));
}

TransportResult<std::shared_ptr<const std::vector<std::byte>>>
encode_preview_frame_shared(
    const ws::systems::acquisition::PreviewEnvelopeReady& preview) {
  auto buffer = std::make_shared<std::vector<std::byte>>();
  auto encoded = encode_binary_envelope_frame(preview, *buffer);
  if (!encoded.has_value()) {
    return std::unexpected(std::move(encoded.error()));
  }
  return std::shared_ptr<const std::vector<std::byte>>(std::move(buffer));
}

nlohmann::json build_ws_hello_event(
    std::string_view ws_client_id, std::string_view node_id, TransportMode mode,
    std::uint32_t heartbeat_interval_s, std::uint32_t heartbeat_timeout_s,
    std::string_view correlation_id, std::int64_t timestamp_ns) {
  nlohmann::json payload{
      {"ws_client_id", std::string(ws_client_id)},
      {"node_id",
       node_id.empty() ? std::string("scoped-node") : std::string(node_id)},
      {"transport_mode", std::string(ws::systems::transport::to_string(mode))},
      {"heartbeat_interval_s",
       std::max<std::uint32_t>(1U, heartbeat_interval_s)},
      {"heartbeat_timeout_s", std::max<std::uint32_t>(2U, heartbeat_timeout_s)},
      {"contract_version", std::string(kWsContractVersion)},
  };
  return make_envelope("hello", "transport", correlation_id, timestamp_ns,
                       std::move(payload));
}

nlohmann::json build_ws_error_event(const MappedApiError& err,
                                    std::string_view correlation_id,
                                    std::int64_t timestamp_ns) {
  const std::string corr = non_empty_corr_id(correlation_id);
  nlohmann::json payload{
      {"error", serialize_api_error(err, corr)},
  };
  return make_envelope("error", err.source.empty() ? "transport" : err.source,
                       corr, timestamp_ns, std::move(payload));
}

nlohmann::json build_ws_hardware_status_changed_event(
    const ws::systems::hardware::HardwareStatusChanged& ev,
    std::string_view correlation_id, std::int64_t timestamp_ns) {
  nlohmann::json payload{
      {"hardware_state",
       std::string(ws::systems::hardware::to_string(ev.state))},
      {"driver", std::string(ws::systems::hardware::to_string(ev.driver_kind))},
      {"profile_id", ev.profile_id},
      {"variant", ev.variant},
      {"profile_matched", ev.profile_matched},
      {"config_revision", ev.config_revision},
  };
  if (ev.detail.has_value()) {
    payload["detail"] = *ev.detail;
  }
  return make_envelope("hardware.status_changed", "hardware", correlation_id,
                       timestamp_ns, std::move(payload));
}

nlohmann::json build_ws_hardware_config_applied_event(
    const ws::systems::hardware::HardwareConfigApplied& ev,
    std::string_view correlation_id, std::int64_t timestamp_ns) {
  nlohmann::json payload{
      {"config_revision", ev.config_revision},
      {"config", serialize_acquisition_config(ev.config)},
  };
  return make_envelope("hardware.config_applied", "hardware", correlation_id,
                       timestamp_ns, std::move(payload));
}

nlohmann::json build_ws_hardware_released_event(
    const ws::systems::hardware::HardwareReleasedEvent& ev,
    std::string_view correlation_id, std::int64_t timestamp_ns) {
  nlohmann::json payload = nlohmann::json::object();
  if (!ev.reason.empty()) {
    payload["reason"] = ev.reason;
  }
  return make_envelope("hardware.released", "hardware", correlation_id,
                       timestamp_ns, std::move(payload));
}

nlohmann::json build_ws_hardware_acquired_event(
    const ws::systems::hardware::HardwareAcquiredEvent& ev,
    std::string_view correlation_id, std::int64_t timestamp_ns) {
  nlohmann::json payload{
      {"variant", ev.variant},
      {"profile_id", ev.profile_id},
      {"profile_matched", ev.profile_matched},
  };
  return make_envelope("hardware.acquired", "hardware", correlation_id,
                       timestamp_ns, std::move(payload));
}

nlohmann::json build_ws_lease_changed_event(
    const ws::systems::hardware::LeaseChanged& ev,
    std::string_view correlation_id, std::int64_t timestamp_ns) {
  nlohmann::json payload{
      {"lease", serialize_lease_status(ev.lease)},
  };
  if (!ev.reason.empty()) {
    payload["reason"] = ev.reason;
  }
  return make_envelope("lease.changed", "hardware", correlation_id,
                       timestamp_ns, std::move(payload));
}

nlohmann::json build_ws_capture_ready_event(
    const ws::systems::acquisition::CaptureReady& ev,
    std::string_view correlation_id, std::int64_t timestamp_ns) {
  const auto& s = ev.summary;
  nlohmann::json payload{
      {"capture_id", s.capture_id},
      {"config_revision", s.config_revision},
      {"metadata", serialize_sample_metadata(s.metadata)},
      {"analog_stats", serialize_analog_stats_array(s.analog_stats)},
      {"digital_summary", serialize_digital_summary_array(s.digital_summary)},
      {"persisted", s.persisted},
  };
  return make_envelope("capture.ready", "acquisition", correlation_id,
                       timestamp_ns, std::move(payload));
}

nlohmann::json build_ws_capture_persisted_event(
    const ws::systems::acquisition::CapturePersisted& ev,
    std::string_view correlation_id, std::int64_t timestamp_ns) {
  nlohmann::json payload{
      {"capture_id", ev.capture_id},
      {"bytes_written", ev.bytes_written},
  };
  return make_envelope("capture.persisted", "acquisition", correlation_id,
                       timestamp_ns, std::move(payload));
}

nlohmann::json build_ws_capture_failed_event(
    const ws::systems::acquisition::CaptureFailed& ev,
    std::string_view correlation_id, std::int64_t timestamp_ns) {
  const std::string corr = non_empty_corr_id(correlation_id);
  const CaptureError cap_err{
      .error = ev.error,
      .upstream_domain = ev.upstream_domain,
      .upstream_code = ev.upstream_code,
  };
  const MappedApiError mapped = map_capture_error(cap_err);
  nlohmann::json payload{
      {"error", serialize_api_error(mapped, corr)},
  };
  if (ev.request_id.has_value() && !ev.request_id->empty()) {
    payload["request_id"] = *ev.request_id;
  }
  return make_envelope("capture.failed", "acquisition", corr, timestamp_ns,
                       std::move(payload));
}

nlohmann::json build_ws_agent_inspection_recorded_event(
    const ws::systems::acquisition::AgentInspectionRecorded& ev,
    std::string_view correlation_id, std::int64_t timestamp_ns) {
  const auto& insp = ev.inspection;
  nlohmann::json payload{
      {"capture_id", insp.capture_id},
      {"t_start_ns", insp.t_start_ns},
      {"t_end_ns", insp.t_end_ns},
      {"channels", insp.channels},
      {"bins", std::max<std::uint32_t>(1U, insp.bins)},
      {"source_tool",
       insp.source_tool.empty() ? std::string("agent") : insp.source_tool},
  };
  if (insp.summary.has_value()) {
    payload["summary"] = *insp.summary;
  }
  return make_envelope("agent.inspection_recorded", "acquisition",
                       correlation_id, timestamp_ns, std::move(payload));
}

nlohmann::json build_ws_analysis_completed_event(
    const ws::systems::analysis::AnalysisCompleted& ev,
    std::string_view correlation_id, std::int64_t timestamp_ns) {
  nlohmann::json payload{
      {"capture_id", ev.capture_id},
      {"plugin", ev.plugin},
      {"kind", std::string(ws::systems::analysis::to_string(ev.kind))},
      {"duration_us", std::max(0.0, ev.duration_us)},
      {"packet_count", ev.packet_count},
  };
  return make_envelope("analysis.completed", "analysis", correlation_id,
                       timestamp_ns, std::move(payload));
}

nlohmann::json build_ws_config_changed_event(
    const ws::systems::config::ConfigChanged& ev,
    std::string_view correlation_id, std::int64_t timestamp_ns) {
  nlohmann::json payload{
      {"target", std::string(ws::systems::config::to_string(ev.target))},
      {"diffs", serialize_config_diffs(ev.diffs, ev.system)},
  };
  return make_envelope("config.changed", "config", correlation_id, timestamp_ns,
                       std::move(payload));
}

nlohmann::json build_ws_ui_config_updated_event(
    const ws::systems::config::UiConfigUpdated& ev,
    std::string_view correlation_id, std::int64_t timestamp_ns) {
  nlohmann::json payload{
      {"target", std::string(ws::systems::config::to_string(ConfigTarget::Ui))},
      {"diffs", serialize_config_diffs(ev.diffs, "ui")},
  };
  return make_envelope("config.changed", "config", correlation_id, timestamp_ns,
                       std::move(payload));
}

nlohmann::json build_ws_config_requires_restart_event(
    const ws::systems::config::ConfigRequiresRestart& ev,
    std::string_view correlation_id, std::int64_t timestamp_ns) {
  nlohmann::json payload{
      {"target", std::string(ws::systems::config::to_string(ev.target))},
      {"fields", ev.fields},
  };
  return make_envelope("config.requires_restart", "config", correlation_id,
                       timestamp_ns, std::move(payload));
}

nlohmann::json build_ws_config_rejected_event(
    const ws::systems::config::ConfigRejected& ev,
    std::string_view correlation_id, std::int64_t timestamp_ns) {
  nlohmann::json payload{
      {"target", std::string(ws::systems::config::to_string(ev.target))},
      {"field_path",
       ev.field_path.empty() ? std::string("config") : ev.field_path},
      {"reason",
       ev.reason.empty() ? std::string("Configuration rejected") : ev.reason},
  };
  return make_envelope("config.rejected", "config", correlation_id,
                       timestamp_ns, std::move(payload));
}

}  // namespace ws::details::transport
