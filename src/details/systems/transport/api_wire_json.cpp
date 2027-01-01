#include "details/systems/transport/api_wire_json.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "details/common/string_helpers.h"

namespace ws::details::transport {

namespace {

using ws::details::common::trim_ascii;
namespace acq = ws::systems::acquisition;
namespace an = ws::systems::analysis;
namespace cfg = ws::systems::config;
namespace hw = ws::systems::hardware;
namespace tx = ws::systems::transport;

[[nodiscard]] std::optional<double> read_finite_double(
    const nlohmann::json& val) {
  if (val.is_boolean() || !val.is_number()) {
    return std::nullopt;
  }
  const double d = val.get<double>();
  if (!std::isfinite(d)) {
    return std::nullopt;
  }
  return d;
}

[[nodiscard]] nlohmann::json parse_object_or_empty(std::string_view raw) {
  if (trim_ascii(raw).empty()) {
    return nlohmann::json::object();
  }
  nlohmann::json parsed =
      nlohmann::json::parse(raw.begin(), raw.end(), nullptr, false);
  if (parsed.is_discarded() || !parsed.is_object()) {
    return nlohmann::json::object();
  }
  return parsed;
}

[[nodiscard]] bool is_valid_health_state(std::string_view state) noexcept {
  return state == "healthy" || state == "degraded" || state == "stopped" ||
         state == "failed";
}

[[nodiscard]] nlohmann::json sanitize_system_health_entry(
    const nlohmann::json& entry, std::string_view fallback_state) {
  nlohmann::json out = nlohmann::json::object();
  if (entry.is_object() && entry.contains("state") &&
      entry["state"].is_string() &&
      is_valid_health_state(entry["state"].get_ref<const std::string&>())) {
    out["state"] = entry["state"];
    if (entry.contains("detail") && entry["detail"].is_string()) {
      out["detail"] = entry["detail"];
    }
    return out;
  }
  out["state"] = std::string(fallback_state);
  return out;
}

void merge_app_status_overlay(std::string_view app_status_json,
                              std::string_view default_hw_health,
                              std::string& version, double& uptime_s,
                              std::string& daemon_health,
                              nlohmann::json& systems) {
  if (trim_ascii(app_status_json).empty()) {
    return;
  }
  const nlohmann::json extra = nlohmann::json::parse(
      app_status_json.begin(), app_status_json.end(), nullptr, false);
  if (extra.is_discarded() || !extra.is_object()) {
    return;
  }
  if (extra.contains("version") && extra["version"].is_string() &&
      !extra["version"].get_ref<const std::string&>().empty()) {
    version = extra["version"].get<std::string>();
  }
  if (extra.contains("uptime_s")) {
    if (const auto u = read_finite_double(extra["uptime_s"]);
        u.has_value() && *u >= 0.0) {
      uptime_s = *u;
    }
  }
  if (extra.contains("daemon_health") && extra["daemon_health"].is_string() &&
      is_valid_health_state(
          extra["daemon_health"].get_ref<const std::string&>())) {
    daemon_health = extra["daemon_health"].get<std::string>();
  }
  if (!extra.contains("systems") || !extra["systems"].is_object()) {
    return;
  }
  const auto& s = extra["systems"];
  for (const char* name :
       {"config", "hardware", "acquisition", "analysis", "transport"}) {
    if (s.contains(name)) {
      const std::string_view fb = (std::string_view(name) == "hardware")
                                      ? default_hw_health
                                      : "healthy";
      systems[name] = sanitize_system_health_entry(s[name], fb);
    }
  }
}

}  // namespace

// ---------------------------------------------------------------------------
// Serializers
// ---------------------------------------------------------------------------

nlohmann::json serialize_acquisition_config(
    const hw::AcquisitionConfig& config) {
  nlohmann::json channels = nlohmann::json::array();
  for (const auto& ch : config.channels) {
    channels.push_back(nlohmann::json{
        {"channel", std::string(hw::to_string(ch.channel))},
        {"enabled", ch.enabled},
        {"coupling", std::string(hw::to_string(ch.coupling))},
        {"range_mv", ch.range_mv},
        {"offset_v", ch.offset_v},
        {"probe_attenuation", hw::to_factor(ch.probe_attenuation)},
        {"bandwidth_limit_mhz", ch.bandwidth_limit_mhz},
    });
  }

  nlohmann::json digital_ports = nlohmann::json::array();
  for (const auto& dp : config.digital_ports) {
    digital_ports.push_back(nlohmann::json{
        {"port", std::string(hw::to_string(dp.port))},
        {"enabled", dp.enabled},
        {"threshold_v", dp.threshold_v},
    });
  }

  nlohmann::json trigger = nlohmann::json{
      {"mode", std::string(hw::to_string(config.trigger.mode))},
      {"source", std::string(hw::to_string(config.trigger.source))},
      {"direction", std::string(hw::to_string(config.trigger.direction))},
      {"threshold_v", config.trigger.threshold_v},
      {"auto_trigger_ms", config.trigger.auto_trigger_ms},
  };
  if (config.trigger.digital_pin.has_value()) {
    trigger["digital_pin"] = *config.trigger.digital_pin;
  }

  return nlohmann::json{
      {"resolution_bits", hw::to_bits(config.resolution_bits)},
      {"sample_rate_hz", config.sample_rate_hz},
      {"num_samples", config.num_samples},
      {"pre_trigger_ratio", config.pre_trigger_ratio},
      {"channels", std::move(channels)},
      {"digital_ports", std::move(digital_ports)},
      {"trigger", std::move(trigger)},
  };
}

nlohmann::json serialize_lease_status(const hw::LeaseStatus& lease) {
  nlohmann::json out = nlohmann::json{
      {"mode", std::string(hw::to_string(lease.mode))},
  };
  if (lease.holder_id.has_value()) {
    out["holder_id"] = *lease.holder_id;
  }
  if (lease.ws_client_id.has_value()) {
    out["ws_client_id"] = *lease.ws_client_id;
  }
  if (lease.mode == hw::ControlMode::Manual || lease.acquired_at_ns > 0U ||
      lease.expires_at_ns > 0U || lease.remaining_s > 0.0) {
    out["acquired_at_ns"] = lease.acquired_at_ns;
    out["expires_at_ns"] = lease.expires_at_ns;
    out["remaining_s"] = std::max(0.0, lease.remaining_s);
  }
  return out;
}

nlohmann::json serialize_channel_scale(const acq::ChannelScale& scale) {
  return nlohmann::json{
      {"channel", std::string(acq::analog_channel_name(scale.channel))},
      {"volts_per_count", scale.volts_per_count},
      {"offset_volts", scale.offset_volts},
      {"range_mv", scale.range_mv},
      {"probe_attenuation", scale.probe_attenuation},
      {"coupling", std::string(acq::to_string(scale.coupling))},
      {"clip_low", scale.clip_low},
      {"clip_high", scale.clip_high},
  };
}

nlohmann::json serialize_sample_metadata(const acq::SampleMetadata& metadata) {
  nlohmann::json scales = nlohmann::json::array();
  for (const auto& s : metadata.analog_scales) {
    scales.push_back(serialize_channel_scale(s));
  }
  nlohmann::json ports = nlohmann::json::array();
  for (const std::uint8_t port : metadata.enabled_digital_ports) {
    ports.push_back(std::string(acq::digital_port_name(port)));
  }
  return nlohmann::json{
      {"capture_id", metadata.capture_id},
      {"captured_at_ns", metadata.captured_at_ns},
      {"sample_rate_hz", metadata.sample_rate_hz},
      {"sample_interval_ns", metadata.sample_interval_ns},
      {"num_samples", metadata.num_samples},
      {"trigger_index", metadata.trigger_index},
      {"t_start_ns", metadata.t_start_ns},
      {"t_end_ns", metadata.t_end_ns},
      {"resolution_bits", metadata.resolution_bits},
      {"trigger_fired", metadata.trigger_fired},
      {"analog_scales", std::move(scales)},
      {"enabled_digital_ports", std::move(ports)},
  };
}

nlohmann::json serialize_analog_stats_array(
    const std::vector<acq::AnalogStats>& stats) {
  nlohmann::json arr = nlohmann::json::array();
  for (const auto& st : stats) {
    arr.push_back(nlohmann::json{
        {"channel", std::string(acq::analog_channel_name(st.channel))},
        {"min_v", st.min_v},
        {"max_v", st.max_v},
        {"mean_v", st.mean_v},
        {"clipped", st.clipped},
    });
  }
  return arr;
}

nlohmann::json serialize_digital_summary_array(
    const std::vector<acq::DigitalPortSummary>& summary) {
  nlohmann::json arr = nlohmann::json::array();
  for (const auto& ds : summary) {
    arr.push_back(nlohmann::json{
        {"port", std::string(acq::digital_port_name(ds.port))},
        {"transition_count", ds.transition_count},
        {"active_pin_mask", ds.active_pin_mask},
    });
  }
  return arr;
}

nlohmann::json serialize_plugin_descriptor(const an::PluginDescriptor& plugin) {
  return nlohmann::json{
      {"id", plugin.id},
      {"kind", std::string(an::to_string(plugin.kind))},
      {"version", plugin.version},
      {"compiled", plugin.compiled},
      {"enabled", plugin.enabled},
      {"description", plugin.description},
      {"params_schema", parse_object_or_empty(plugin.params_schema_json)},
  };
}

nlohmann::json build_status_response_json(const StatusResponseInput& input) {
  std::string version =
      trim_ascii(input.version).empty() ? std::string("0.1.0") : input.version;
  double uptime_s = std::max(0.0, input.uptime_s);
  const std::string_view default_hw_health =
      (input.hardware.state == hw::HardwareState::Error ||
       input.hardware.state == hw::HardwareState::Disconnected ||
       input.hardware.state == hw::HardwareState::Released)
          ? "degraded"
          : "healthy";
  std::string daemon_health(default_hw_health);
  nlohmann::json systems = nlohmann::json{
      {"config", nlohmann::json{{"state", "healthy"}}},
      {"hardware", nlohmann::json{{"state", std::string(default_hw_health)}}},
      {"acquisition", nlohmann::json{{"state", "healthy"}}},
      {"analysis", nlohmann::json{{"state", "healthy"}}},
      {"transport", nlohmann::json{{"state", "healthy"}}},
  };

  merge_app_status_overlay(input.app_status_json, default_hw_health, version,
                           uptime_s, daemon_health, systems);

  return nlohmann::json{
      {"node_id",
       input.node_id.empty() ? std::string("scoped-node") : input.node_id},
      {"version", std::move(version)},
      {"daemon_health", std::move(daemon_health)},
      {"systems", std::move(systems)},
      {"hardware_state", std::string(hw::to_string(input.hardware.state))},
      {"driver", std::string(hw::to_string(input.hardware.driver_kind))},
      {"profile_id", input.hardware.profile_id},
      {"variant", input.hardware.variant},
      {"profile_matched", input.hardware.profile_matched},
      {"config_revision", input.hardware.config_revision},
      {"control_mode", std::string(hw::to_string(input.hardware.lease.mode))},
      {"lease", serialize_lease_status(input.hardware.lease)},
      {"transport_mode", std::string(tx::to_string(input.transport_mode))},
      {"auth_required", input.auth_required},
      {"active_ws_clients", input.active_ws_clients},
      {"uptime_s", uptime_s},
  };
}

nlohmann::json build_capabilities_response_json(
    std::string_view node_id, const hw::DeviceCapabilities& caps,
    const acq::AcquisitionLimits& limits,
    const std::vector<an::PluginDescriptor>& plugins) {
  nlohmann::json analog_channels = nlohmann::json::array();
  const std::size_t ch_count =
      std::min<std::size_t>(caps.analog_channel_count, hw::kAnalogChannelCount);
  for (std::size_t i = 0; i < ch_count; ++i) {
    if (const auto ch = hw::analog_channel_from_index(i); ch.has_value()) {
      analog_channels.push_back(std::string(hw::to_string(*ch)));
    }
  }

  nlohmann::json couplings = nlohmann::json::array();
  for (const auto c : caps.couplings) {
    couplings.push_back(std::string(hw::to_string(c)));
  }

  nlohmann::json probe_attenuations = nlohmann::json::array();
  for (const auto pa : caps.probe_attenuations) {
    probe_attenuations.push_back(hw::to_factor(pa));
  }

  nlohmann::json flexres_bits = nlohmann::json::array();
  std::set<std::uint8_t> seen_bits;
  double max_sample_rate_hz = 0.0;
  for (const auto& rm : caps.resolution_modes) {
    const std::uint8_t bits = hw::to_bits(rm.resolution_bits);
    if (seen_bits.insert(bits).second) {
      flexres_bits.push_back(bits);
    }
    for (const double rate : rm.max_sample_rate_hz_by_channels) {
      max_sample_rate_hz = std::max(max_sample_rate_hz, rate);
    }
  }
  if (max_sample_rate_hz <= 0.0) {
    max_sample_rate_hz = std::max(caps.digital_max_sample_rate_hz, 1.0);
  }

  nlohmann::json digital_ports = nlohmann::json::array();
  for (const auto& dp : caps.digital_ports) {
    digital_ports.push_back(nlohmann::json{
        {"id", std::string(hw::to_string(dp.id))},
        {"bit_offset", dp.bit_offset},
        {"pins", dp.pins},
    });
  }

  nlohmann::json trigger_sources = nlohmann::json::array();
  for (const auto ts : caps.trigger_sources) {
    trigger_sources.push_back(std::string(hw::to_string(ts)));
  }
  nlohmann::json trigger_modes = nlohmann::json::array();
  for (const auto tm : caps.trigger_modes) {
    trigger_modes.push_back(std::string(hw::to_string(tm)));
  }
  nlohmann::json trigger_directions = nlohmann::json::array();
  for (const auto td : caps.trigger_directions) {
    trigger_directions.push_back(std::string(hw::to_string(td)));
  }

  nlohmann::json plugin_arr = nlohmann::json::array();
  for (const auto& p : plugins) {
    plugin_arr.push_back(serialize_plugin_descriptor(p));
  }

  return nlohmann::json{
      {"node_id",
       node_id.empty() ? std::string("scoped-node") : std::string(node_id)},
      {"variant", caps.variant},
      {"profile_id", caps.profile_id},
      {"profile_matched", caps.profile_matched},
      {"bandwidth_mhz", caps.bandwidth_mhz > 0.0 ? caps.bandwidth_mhz : 1.0},
      {"analog_channels", std::move(analog_channels)},
      {"couplings", std::move(couplings)},
      {"voltage_ranges_mv", caps.voltage_ranges_mv},
      {"probe_attenuations", std::move(probe_attenuations)},
      {"flexres_resolutions_bits", std::move(flexres_bits)},
      {"max_sample_rate_hz", max_sample_rate_hz},
      {"max_samples_per_capture",
       std::max<std::uint64_t>(1U, limits.max_samples_per_capture)},
      {"digital_mso_supported", caps.digital_mso_supported},
      {"digital_ports", std::move(digital_ports)},
      {"digital_logic_threshold_min_v", caps.logic_threshold_min_v},
      {"digital_logic_threshold_max_v", caps.logic_threshold_max_v},
      {"trigger_sources", std::move(trigger_sources)},
      {"trigger_modes", std::move(trigger_modes)},
      {"trigger_directions", std::move(trigger_directions)},
      {"auto_trigger_ms_max", caps.auto_trigger_ms_max},
      {"awg_present", caps.awg_present},
      {"plugins", std::move(plugin_arr)},
  };
}

nlohmann::json build_hardware_config_response_json(
    std::uint64_t config_revision, const hw::AcquisitionConfig& config) {
  return nlohmann::json{
      {"config_revision", config_revision},
      {"config", serialize_acquisition_config(config)},
  };
}

nlohmann::json build_update_hardware_config_response_json(
    const hw::HardwareConfigOperationResult& result) {
  return nlohmann::json{
      {"config_revision", result.config_revision},
      {"applied", result.applied},
      {"dry_run", result.dry_run},
      {"config", serialize_acquisition_config(result.config)},
      {"warnings", result.warnings},
  };
}

nlohmann::json build_capture_response_json(const acq::CaptureSummary& summary) {
  nlohmann::json out = nlohmann::json{
      {"capture_id", summary.capture_id},
      {"deduplicated", summary.deduplicated},
      {"config_revision", summary.config_revision},
      {"metadata", serialize_sample_metadata(summary.metadata)},
      {"analog_stats", serialize_analog_stats_array(summary.analog_stats)},
      {"digital_summary",
       serialize_digital_summary_array(summary.digital_summary)},
      {"persisted", summary.persisted},
  };
  if (summary.request_id.has_value()) {
    out["request_id"] = *summary.request_id;
  }
  return out;
}

nlohmann::json build_capture_list_response_json(
    const acq::CaptureListResult& list) {
  nlohmann::json arr = nlohmann::json::array();
  for (const auto& item : list.captures) {
    nlohmann::json chs = nlohmann::json::array();
    for (const std::uint8_t ch : item.analog_channels) {
      chs.push_back(std::string(acq::analog_channel_name(ch)));
    }
    nlohmann::json dps = nlohmann::json::array();
    for (const std::uint8_t dp : item.digital_ports) {
      dps.push_back(std::string(acq::digital_port_name(dp)));
    }
    nlohmann::json entry{
        {"capture_id", item.capture_id},
        {"captured_at_ns", item.captured_at_ns},
        {"config_revision", item.config_revision},
        {"sample_rate_hz", item.sample_rate_hz},
        {"num_samples", item.num_samples},
        {"analog_channels", std::move(chs)},
        {"digital_ports", std::move(dps)},
        {"persisted", item.persisted},
        {"in_ram", item.in_ram},
        {"temporary", item.temporary},
    };
    if (item.save_failed) {
      entry["save_failed"] = true;
    }
    if (const auto source = item.source; source.has_value()) {
      entry["source"] = std::string(ws::to_string(*source));
    }
    arr.push_back(std::move(entry));
  }
  return nlohmann::json{{"captures", std::move(arr)}};
}

nlohmann::json build_capture_metadata_response_json(
    const acq::CaptureSummary& summary) {
  nlohmann::json out{
      {"capture_id", summary.capture_id},
      {"config_revision", summary.config_revision},
      {"metadata", serialize_sample_metadata(summary.metadata)},
      {"analog_stats", serialize_analog_stats_array(summary.analog_stats)},
      {"digital_summary",
       serialize_digital_summary_array(summary.digital_summary)},
      {"persisted", summary.persisted},
      {"in_ram", summary.in_ram},
      {"temporary", summary.temporary},
  };
  if (summary.save_failed) {
    out["save_failed"] = true;
  }
  if (const auto source = summary.source; source.has_value()) {
    out["source"] = std::string(ws::to_string(*source));
  }
  return out;
}

nlohmann::json build_envelope_response_json(
    const acq::EnvelopePayload& envelope) {
  nlohmann::json analog = nlohmann::json::array();
  for (const auto& series : envelope.analog) {
    analog.push_back(nlohmann::json{
        {"channel", std::string(acq::analog_channel_name(series.channel))},
        {"scale", serialize_channel_scale(series.scale)},
        {"min_v", series.min_v},
        {"max_v", series.max_v},
    });
  }

  nlohmann::json out = nlohmann::json{
      {"capture_id", envelope.capture_id},
      {"t_start_ns", envelope.t_start_ns},
      {"t_end_ns", envelope.t_end_ns},
      {"bin_count", envelope.bin_count},
      {"sample_rate_hz", envelope.sample_rate_hz},
      {"analog", std::move(analog)},
  };
  // Never empty when requested and a digital port is selected: the first entry
  // is the level at the start of the window.
  if (!envelope.digital_rle.empty()) {
    auto& rle = out["digital_rle"] = nlohmann::json::array();
    for (const auto& tr : envelope.digital_rle) {
      rle.push_back(nlohmann::json{
          {"timestamp_ns", tr.timestamp_ns},
          {"bitmask", tr.bitmask},
      });
    }
    out["digital_rle_truncated"] = envelope.digital_rle_truncated;
  }
  if (envelope.digital_envelope.has_value()) {
    out["digital_envelope"] = nlohmann::json{
        {"low_mask", envelope.digital_envelope->low_mask},
        {"high_mask", envelope.digital_envelope->high_mask},
        {"toggle_mask", envelope.digital_envelope->toggle_mask},
    };
  }
  return out;
}

nlohmann::json build_analyze_response_json(const an::AnalyzeResult& result) {
  nlohmann::json out = nlohmann::json{
      {"capture_id", result.capture_id},
      {"plugin", result.plugin},
      {"kind", std::string(an::to_string(result.kind))},
      {"duration_us", std::max(0.0, result.duration_us)},
      {"warnings", result.warnings},
  };
  if (!trim_ascii(result.measurements_json).empty()) {
    out["measurements"] = parse_object_or_empty(result.measurements_json);
  }
  if (result.kind == an::PluginKind::Decoder || !result.packets.empty()) {
    nlohmann::json packets = nlohmann::json::array();
    for (const auto& pkt : result.packets) {
      nlohmann::json pkt_json = nlohmann::json{
          {"protocol", pkt.protocol},
          {"t_start_ns", pkt.t_start_ns},
          {"t_end_ns", pkt.t_end_ns},
          {"summary", pkt.summary},
          {"fields", parse_object_or_empty(pkt.fields_json)},
      };
      if (pkt.error.has_value()) {
        pkt_json["error"] = *pkt.error;
      }
      packets.push_back(std::move(pkt_json));
    }
    out["packets"] = std::move(packets);
  }
  return out;
}

nlohmann::json build_lock_response_json(
    const hw::LeaseOperationResult& result) {
  return nlohmann::json{
      {"lease", serialize_lease_status(result.lease)},
      {"config_revision", result.config_revision},
  };
}

nlohmann::json build_hardware_lifecycle_response_json(
    const hw::HardwareLifecycleResult& result) {
  return nlohmann::json{
      {"hardware_state", std::string(hw::to_string(result.hardware_state))},
      {"released", result.released},
      {"message", result.message},
  };
}

nlohmann::json build_ui_config_response_json(
    const cfg::UiConfigSnapshot& snapshot) {
  return nlohmann::json{
      {"schema_version", snapshot.schema_version},
      {"theme", snapshot.theme},
      {"default_view_mode", snapshot.default_view_mode},
      {"activity_log_limit", snapshot.activity_log_limit},
      {"stream_max_fps", snapshot.stream_max_fps},
      {"ruler_units", snapshot.ruler_units},
      {"activity_log_collapsed", snapshot.activity_log_collapsed},
      {"user_preference_whitelist", snapshot.user_preference_whitelist},
      {"unknown_keys", snapshot.unknown_keys},
  };
}

nlohmann::json build_ws_ticket_response_json(const WsTicket& ticket) {
  return nlohmann::json{
      {"ticket", ticket.ticket},
      {"expires_in_s", ticket.expires_in_s},
      {"expires_at_ns", ticket.expires_at_ns},
      {"single_use", ticket.single_use},
  };
}

}  // namespace ws::details::transport
