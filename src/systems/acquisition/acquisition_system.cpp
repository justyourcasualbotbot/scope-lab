#include <systems/acquisition/acquisition_system.h>
#include <systems/config/config_types.h>
#include <systems/hardware/hardware_types.h>
#include <ws/config/config_loader.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <future>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

#include "details/systems/acquisition/analog_decimator.h"
#include "details/systems/acquisition/capture_store.h"
#include "details/systems/acquisition/digital_compressor.h"
#include "details/systems/acquisition/preview_decimator_hook.h"
#include "details/systems/acquisition/request_id_cache.h"
#include "details/systems/acquisition/slab_pool.h"

namespace ws::systems::acquisition {
namespace {

constexpr std::string_view kSystemName = "acquisition";
constexpr std::string_view kSystemVersion = "0.1.0";
constexpr std::size_t kControlEndpointCapacity = 64;
constexpr std::size_t kPreviewEndpointCapacity = 8;

constexpr std::int64_t kMinMaxSamples = 1024;
constexpr std::int64_t kMaxMaxSamples = 536'870'912;
constexpr std::int64_t kMinPreviewSlabs = 2;
constexpr std::int64_t kMaxPreviewSlabs = 8;
constexpr std::int64_t kMinCaptureRingSlabs = 2;
constexpr std::int64_t kMaxCaptureRingSlabs = 64;
constexpr std::int64_t kMinDefaultEnvelopeBins = 64;
constexpr std::int64_t kMaxDefaultEnvelopeBins = 16384;
constexpr std::int64_t kMinRequestIdCacheSize = 1;
constexpr std::int64_t kMaxRequestIdCacheSize = 4096;
constexpr std::int64_t kMinRequestIdTtlS = 1;
constexpr std::int64_t kMaxRequestIdTtlS = 86400;

constexpr std::uint32_t kMaxEnvelopeBins = 16384;
constexpr std::size_t kMaxEnvelopeRleTransitions = 16384;
constexpr std::uint32_t kMaxCaptureTimeoutMs = 300'000;
constexpr std::uint32_t kDefaultHardwareWaitTimeoutMs = 60'000;
constexpr std::uint32_t kHardwareBusTimeoutHeadroomMs = 5'000;
constexpr std::uint32_t kMinPreviewFps = 1;
constexpr std::uint32_t kMaxPreviewFps = 60;
constexpr std::uint32_t kDefaultPreviewFps = 30;
constexpr std::uint32_t kDefaultPreviewTimeoutMs = 5'000;
constexpr std::chrono::milliseconds kHardwareStatusTimeout{2000};
constexpr std::chrono::milliseconds kStopAbortRetryInterval{50};

[[nodiscard]] AcquisitionError make_acq_error(AcquisitionErrorCode code,
                                              std::string message) {
  return ws::make_error(code, std::move(message), std::string(kSystemName));
}

[[nodiscard]] double effective_sample_interval_ns(
    double interval_ns, double sample_rate_hz,
    double fallback_ns = 0.0) noexcept {
  if (interval_ns > 0.0) {
    return interval_ns;
  }
  if (sample_rate_hz > 0.0) {
    return 1.0e9 / sample_rate_hz;
  }
  return fallback_ns;
}

[[nodiscard]] std::string_view trim_ascii(std::string_view sv) noexcept {
  while (!sv.empty() &&
         std::isspace(static_cast<unsigned char>(sv.front())) != 0) {
    sv.remove_prefix(1);
  }
  while (!sv.empty() &&
         std::isspace(static_cast<unsigned char>(sv.back())) != 0) {
    sv.remove_suffix(1);
  }
  return sv;
}

[[nodiscard]] ws::ConfigResult<nlohmann::json> parse_json_object_string(
    std::string_view text, std::string_view source) {
  const std::string_view trimmed = trim_ascii(text);
  if (trimmed.empty()) {
    return nlohmann::json::object();
  }
  try {
    nlohmann::json parsed = nlohmann::json::parse(trimmed);
    if (!parsed.is_object()) {
      return ws::unexpected_error(
          ws::ConfigErrorCode::TypeMismatch,
          "Acquisition override payload must be a JSON object",
          std::string(source));
    }
    return parsed;
  } catch (const nlohmann::json::exception& ex) {
    return ws::unexpected_error(
        ws::ConfigErrorCode::ParseError,
        std::string("Failed to parse acquisition overrides JSON: ") + ex.what(),
        std::string(source));
  }
}

[[nodiscard]] ws::ConfigResult<nlohmann::json> extract_tier1_values(
    const nlohmann::json& doc, std::string_view source) {
  if (!doc.is_object()) {
    return ws::unexpected_error(ws::ConfigErrorCode::TypeMismatch,
                                "Acquisition config root must be a JSON object",
                                std::string(source));
  }
  if (const auto it = doc.find("values"); it != doc.end()) {
    if (!it->is_object()) {
      return ws::unexpected_error(
          ws::ConfigErrorCode::TypeMismatch,
          "Acquisition config 'values' section must be a JSON object",
          std::string(source));
    }
    return *it;
  }
  return doc;
}

[[nodiscard]] ws::ConfigResult<ws::Config> load_merged_acquisition_config(
    const ws::ConfigSchema& schema, const std::filesystem::path& config_path,
    std::string_view tier1_overrides_json,
    std::string_view user_overrides_json) {
  auto doc_res = ws::load_json(config_path);
  if (!doc_res.has_value()) {
    return std::unexpected(std::move(doc_res.error()));
  }
  auto values_res = extract_tier1_values(*doc_res, config_path.string());
  if (!values_res.has_value()) {
    return std::unexpected(std::move(values_res.error()));
  }
  auto tier1_obj_res = parse_json_object_string(tier1_overrides_json,
                                                "tier1:overrides:acquisition");
  if (!tier1_obj_res.has_value()) {
    return std::unexpected(std::move(tier1_obj_res.error()));
  }
  const nlohmann::json merged_tier1 =
      tier1_obj_res->empty() ? *values_res
                             : ws::deep_merge(*values_res, *tier1_obj_res);

  auto user_obj_res =
      parse_json_object_string(user_overrides_json, "tier3:user:acquisition");
  if (!user_obj_res.has_value()) {
    return std::unexpected(std::move(user_obj_res.error()));
  }
  std::optional<nlohmann::json> user_opt = std::nullopt;
  if (!user_obj_res->empty()) {
    user_opt = std::optional<nlohmann::json>{std::in_place, *user_obj_res};
  }
  return ws::load_from_json(
      schema, std::optional<nlohmann::json>{std::in_place, merged_tier1},
      user_opt);
}

[[nodiscard]] std::optional<std::string> validate_non_empty_string(
    const nlohmann::json& val) {
  if (!val.get_ref<const std::string&>().empty()) {
    return std::nullopt;
  }
  return std::string("value must not be empty");
}

[[nodiscard]] std::optional<std::string> validate_int_range(
    const nlohmann::json& val, std::int64_t min_val, std::int64_t max_val,
    std::string_view field_name) {
  const auto n = val.get<std::int64_t>();
  if (n >= min_val && n <= max_val) {
    return std::nullopt;
  }
  return std::string(field_name) + " must be between " +
         std::to_string(min_val) + " and " + std::to_string(max_val);
}

[[nodiscard]] ws::ConfigSchema make_acquisition_schema() {
  ws::ConfigSchema schema;
  schema.add_field(ws::FieldSpec{
      .key = "max_samples_per_capture",
      .type = ws::ValueType::Int,
      .default_value = 4'000'000,
      .user_whitelisted = true,
      .requires_restart = true,
      .validator =
          [](const nlohmann::json& val) {
            return validate_int_range(val, kMinMaxSamples, kMaxMaxSamples,
                                      "max_samples_per_capture");
          },
  });
  schema.add_field(ws::FieldSpec{
      .key = "preview_slab_count",
      .type = ws::ValueType::Int,
      .default_value = 2,
      .user_whitelisted = false,
      .requires_restart = true,
      .validator =
          [](const nlohmann::json& val) {
            return validate_int_range(val, kMinPreviewSlabs, kMaxPreviewSlabs,
                                      "preview_slab_count");
          },
  });
  schema.add_field(ws::FieldSpec{
      .key = "capture_ring_slabs",
      .type = ws::ValueType::Int,
      .default_value = 8,
      .user_whitelisted = false,
      .requires_restart = true,
      .validator =
          [](const nlohmann::json& val) {
            return validate_int_range(val, kMinCaptureRingSlabs,
                                      kMaxCaptureRingSlabs,
                                      "capture_ring_slabs");
          },
  });
  schema.add_field(ws::FieldSpec{
      .key = "data_dir",
      .type = ws::ValueType::String,
      .default_value = "var/captures",
      .user_whitelisted = true,
      .requires_restart = true,
      .validator = &validate_non_empty_string,
  });
  schema.add_field(ws::FieldSpec{
      .key = "persist_captures",
      .type = ws::ValueType::Bool,
      .default_value = true,
      .user_whitelisted = true,
      .requires_restart = false,
      .validator = {},
  });
  schema.add_field(ws::FieldSpec{
      .key = "default_envelope_bins",
      .type = ws::ValueType::Int,
      .default_value = 1200,
      .user_whitelisted = false,
      .requires_restart = false,
      .validator =
          [](const nlohmann::json& val) {
            return validate_int_range(val, kMinDefaultEnvelopeBins,
                                      kMaxDefaultEnvelopeBins,
                                      "default_envelope_bins");
          },
  });
  schema.add_field(ws::FieldSpec{
      .key = "request_id_cache_size",
      .type = ws::ValueType::Int,
      .default_value = 64,
      .user_whitelisted = false,
      .requires_restart = true,
      .validator =
          [](const nlohmann::json& val) {
            return validate_int_range(val, kMinRequestIdCacheSize,
                                      kMaxRequestIdCacheSize,
                                      "request_id_cache_size");
          },
  });
  schema.add_field(ws::FieldSpec{
      .key = "request_id_ttl_s",
      .type = ws::ValueType::Int,
      .default_value = 300,
      .user_whitelisted = false,
      .requires_restart = false,
      .validator =
          [](const nlohmann::json& val) {
            return validate_int_range(val, kMinRequestIdTtlS, kMaxRequestIdTtlS,
                                      "request_id_ttl_s");
          },
  });
  return schema;
}

[[nodiscard]] AcquisitionSystemSettings extract_settings(
    const ws::Config& cfg) {
  AcquisitionSystemSettings out;
  if (const auto v = cfg.get_int("max_samples_per_capture"); v.has_value()) {
    out.max_samples_per_capture = static_cast<std::uint64_t>(*v);
  }
  if (const auto v = cfg.get_int("preview_slab_count"); v.has_value()) {
    out.preview_slab_count = static_cast<std::uint32_t>(*v);
  }
  if (const auto v = cfg.get_int("capture_ring_slabs"); v.has_value()) {
    out.capture_ring_slabs = static_cast<std::uint32_t>(*v);
  }
  if (const auto v = cfg.get_string("data_dir"); v.has_value()) {
    out.data_dir = *v;
  }
  if (const auto v = cfg.get_bool("persist_captures"); v.has_value()) {
    out.persist_captures = *v;
  }
  if (const auto v = cfg.get_int("default_envelope_bins"); v.has_value()) {
    out.default_envelope_bins = static_cast<std::uint32_t>(*v);
  }
  if (const auto v = cfg.get_int("request_id_cache_size"); v.has_value()) {
    out.request_id_cache_size = static_cast<std::uint32_t>(*v);
  }
  if (const auto v = cfg.get_int("request_id_ttl_s"); v.has_value()) {
    out.request_id_ttl_s = static_cast<std::uint32_t>(*v);
  }
  return out;
}

[[nodiscard]] std::filesystem::path infer_project_root_from_system_config(
    const std::filesystem::path& config_path) {
  const auto systems_dir = config_path.parent_path();
  if (systems_dir.filename() == "systems") {
    const auto config_dir = systems_dir.parent_path();
    if (config_dir.filename() == "config") {
      return config_dir.parent_path();
    }
  }
  return {};
}

[[nodiscard]] std::filesystem::path resolve_data_dir(
    const std::filesystem::path& config_path, const std::string& raw_data_dir) {
  const std::filesystem::path target(raw_data_dir);
  if (target.empty() || target.is_absolute()) {
    return target.lexically_normal();
  }
  const auto project_root = infer_project_root_from_system_config(config_path);
  if (!project_root.empty()) {
    return (project_root / target).lexically_normal();
  }
  return target.lexically_normal();
}

[[nodiscard]] std::string extract_error_field_path(
    std::string_view system_name, const ws::ConfigError& error) {
  if (error.message.has_value()) {
    constexpr std::string_view kKeyPrefix = "key '";
    const auto pos = error.message->find(kKeyPrefix);
    if (pos != std::string::npos) {
      const auto start = pos + kKeyPrefix.size();
      const auto end = error.message->find('\'', start);
      if (end != std::string::npos && end > start) {
        std::string path(system_name);
        path.push_back('.');
        path.append(error.message->substr(start, end - start));
        return path;
      }
    }
  }
  return std::string(system_name);
}

void discard_stop_drain(const std::shared_ptr<ws::Endpoint>& endpoint) {
  if (!endpoint) {
    return;
  }
  const auto res = endpoint->stop_and_drain();
  if (!res.has_value()) {
    (void)res.error().code;
  }
}

[[nodiscard]] std::optional<std::int64_t> parse_json_int(
    std::string_view raw_json) {
  try {
    const nlohmann::json parsed = nlohmann::json::parse(raw_json);
    if (parsed.is_number_integer()) {
      return parsed.get<std::int64_t>();
    }
  } catch (const nlohmann::json::exception&) {
    return std::nullopt;
  }
  return std::nullopt;
}

[[nodiscard]] std::optional<bool> parse_json_bool(std::string_view raw_json) {
  try {
    const nlohmann::json parsed = nlohmann::json::parse(raw_json);
    if (parsed.is_boolean()) {
      return parsed.get<bool>();
    }
  } catch (const nlohmann::json::exception&) {
    return std::nullopt;
  }
  return std::nullopt;
}

struct HotConfigRejection {
  std::string field_path;
  std::string reason;
};

[[nodiscard]] std::optional<HotConfigRejection> apply_hot_config_diff_item(
    const ws::systems::config::ConfigFieldDiff& diff,
    AcquisitionSystemSettings& next, bool& changed) {
  if (diff.requires_restart) {
    return std::nullopt;
  }

  auto make_reject = [&](std::string reason) -> HotConfigRejection {
    return HotConfigRejection{
        .field_path = std::string(kSystemName) + "." + diff.field_path,
        .reason = std::move(reason),
    };
  };

  if (diff.field_path == "persist_captures") {
    const auto parsed = parse_json_bool(diff.new_value_json);
    if (!parsed.has_value()) {
      return make_reject("persist_captures must be a boolean");
    }
    next.persist_captures = *parsed;
    changed = true;
    return std::nullopt;
  }

  auto apply_bounded =
      [&](std::uint32_t& dst, std::int64_t min_val,
          std::int64_t max_val) -> std::optional<HotConfigRejection> {
    const auto parsed = parse_json_int(diff.new_value_json);
    if (!parsed.has_value()) {
      return make_reject(diff.field_path + " must be an integer");
    }
    if (*parsed < min_val || *parsed > max_val) {
      return make_reject(diff.field_path + " must be between " +
                         std::to_string(min_val) + " and " +
                         std::to_string(max_val));
    }
    dst = static_cast<std::uint32_t>(*parsed);
    changed = true;
    return std::nullopt;
  };

  if (diff.field_path == "default_envelope_bins") {
    return apply_bounded(next.default_envelope_bins, kMinDefaultEnvelopeBins,
                         kMaxDefaultEnvelopeBins);
  }
  if (diff.field_path == "request_id_ttl_s") {
    return apply_bounded(next.request_id_ttl_s, kMinRequestIdTtlS,
                         kMaxRequestIdTtlS);
  }
  return make_reject("Unsupported hot-reload field '" + diff.field_path + "'");
}

// ---------------------------------------------------------------------------
// AcquisitionConfig JSON override parsers (decomposed for low complexity)
// ---------------------------------------------------------------------------

[[nodiscard]] AcquisitionResult<ws::systems::hardware::FlexResBits>
parse_flexres_bits(const nlohmann::json& val) {
  using ws::systems::hardware::FlexResBits;
  if (!val.is_number_integer()) {
    return std::unexpected(
        make_acq_error(AcquisitionErrorCode::InvalidViewport,
                       "resolution_bits must be an integer"));
  }
  switch (val.get<std::int64_t>()) {
    case 8:
      return FlexResBits::Bits8;
    case 12:
      return FlexResBits::Bits12;
    case 14:
      return FlexResBits::Bits14;
    case 15:
      return FlexResBits::Bits15;
    case 16:
      return FlexResBits::Bits16;
    default:
      return std::unexpected(make_acq_error(
          AcquisitionErrorCode::InvalidViewport,
          "resolution_bits must be one of 8, 12, 14, 15, or 16"));
  }
}

[[nodiscard]] AcquisitionResult<ws::systems::hardware::ProbeAttenuation>
parse_probe_attenuation(const nlohmann::json& val) {
  using ws::systems::hardware::ProbeAttenuation;
  if (!val.is_number_integer()) {
    return std::unexpected(
        make_acq_error(AcquisitionErrorCode::InvalidViewport,
                       "probe_attenuation must be 1, 10, or 100"));
  }
  switch (val.get<std::int64_t>()) {
    case 1:
      return ProbeAttenuation::X1;
    case 10:
      return ProbeAttenuation::X10;
    case 100:
      return ProbeAttenuation::X100;
    default:
      return std::unexpected(
          make_acq_error(AcquisitionErrorCode::InvalidViewport,
                         "probe_attenuation must be 1, 10, or 100"));
  }
}

[[nodiscard]] AcquisitionResult<void> apply_channel_optional_fields(
    const nlohmann::json& item, ws::systems::hardware::ChannelConfig& ch_cfg) {
  using ws::systems::hardware::Coupling;
  if (item.contains("coupling")) {
    if (!item["coupling"].is_string()) {
      return std::unexpected(
          make_acq_error(AcquisitionErrorCode::InvalidViewport,
                         "channel coupling must be a string"));
    }
    const auto& cstr = item["coupling"].get_ref<const std::string&>();
    if (cstr == "DC") {
      ch_cfg.coupling = Coupling::Dc;
    } else if (cstr == "AC") {
      ch_cfg.coupling = Coupling::Ac;
    } else {
      return std::unexpected(
          make_acq_error(AcquisitionErrorCode::InvalidViewport,
                         "channel coupling must be 'DC' or 'AC'"));
    }
  }
  if (item.contains("range_mv")) {
    if (!item["range_mv"].is_number_integer() ||
        item["range_mv"].get<std::int64_t>() < 10) {
      return std::unexpected(
          make_acq_error(AcquisitionErrorCode::InvalidViewport,
                         "channel range_mv must be an integer >= 10"));
    }
    ch_cfg.range_mv = item["range_mv"].get<std::uint32_t>();
  }
  if (item.contains("offset_v")) {
    if (!item["offset_v"].is_number() ||
        !std::isfinite(item["offset_v"].get<double>())) {
      return std::unexpected(
          make_acq_error(AcquisitionErrorCode::InvalidViewport,
                         "channel offset_v must be a finite number"));
    }
    ch_cfg.offset_v = item["offset_v"].get<double>();
  }
  if (item.contains("probe_attenuation")) {
    auto atten = parse_probe_attenuation(item["probe_attenuation"]);
    if (!atten.has_value()) {
      return std::unexpected(std::move(atten.error()));
    }
    ch_cfg.probe_attenuation = *atten;
  }
  if (item.contains("bandwidth_limit_mhz")) {
    if (!item["bandwidth_limit_mhz"].is_number_integer() ||
        item["bandwidth_limit_mhz"].get<std::int64_t>() < 0) {
      return std::unexpected(
          make_acq_error(AcquisitionErrorCode::InvalidViewport,
                         "bandwidth_limit_mhz must be a non-negative integer"));
    }
    ch_cfg.bandwidth_limit_mhz =
        item["bandwidth_limit_mhz"].get<std::uint32_t>();
  }
  return {};
}

[[nodiscard]] AcquisitionResult<ws::systems::hardware::ChannelConfig>
parse_channel_config_item(const nlohmann::json& item) {
  if (!item.is_object()) {
    return std::unexpected(make_acq_error(AcquisitionErrorCode::InvalidViewport,
                                          "channels entry must be an object"));
  }
  if (!item.contains("channel") || !item["channel"].is_string()) {
    return std::unexpected(
        make_acq_error(AcquisitionErrorCode::InvalidChannel,
                       "channels entry missing string 'channel'"));
  }
  const auto& ch_str = item["channel"].get_ref<const std::string&>();
  const auto ch_opt = parse_analog_channel(ch_str);
  if (!ch_opt.has_value()) {
    return std::unexpected(
        make_acq_error(AcquisitionErrorCode::InvalidChannel,
                       "Unknown analog channel '" + ch_str + "'"));
  }
  const auto hw_ch_opt =
      ws::systems::hardware::analog_channel_from_index(*ch_opt);
  if (!hw_ch_opt.has_value()) {
    return std::unexpected(make_acq_error(AcquisitionErrorCode::InvalidChannel,
                                          "Invalid analog channel"));
  }
  if (!item.contains("enabled") || !item["enabled"].is_boolean()) {
    return std::unexpected(
        make_acq_error(AcquisitionErrorCode::InvalidViewport,
                       "channels entry missing boolean 'enabled'"));
  }

  ws::systems::hardware::ChannelConfig ch_cfg;
  ch_cfg.channel = *hw_ch_opt;
  ch_cfg.enabled = item["enabled"].get<bool>();
  if (auto opt_res = apply_channel_optional_fields(item, ch_cfg);
      !opt_res.has_value()) {
    return std::unexpected(std::move(opt_res.error()));
  }
  return ch_cfg;
}

[[nodiscard]] AcquisitionResult<
    std::vector<ws::systems::hardware::ChannelConfig>>
parse_channels_array(const nlohmann::json& val) {
  if (!val.is_array()) {
    return std::unexpected(make_acq_error(AcquisitionErrorCode::InvalidViewport,
                                          "channels must be an array"));
  }
  std::vector<ws::systems::hardware::ChannelConfig> out;
  out.reserve(val.size());
  for (const auto& item : val) {
    auto ch = parse_channel_config_item(item);
    if (!ch.has_value()) {
      return std::unexpected(std::move(ch.error()));
    }
    out.push_back(*ch);
  }
  return out;
}

[[nodiscard]] AcquisitionResult<ws::systems::hardware::DigitalPortConfig>
parse_digital_port_config_item(const nlohmann::json& item) {
  if (!item.is_object()) {
    return std::unexpected(
        make_acq_error(AcquisitionErrorCode::InvalidViewport,
                       "digital_ports entry must be an object"));
  }
  if (!item.contains("port") || !item["port"].is_string()) {
    return std::unexpected(
        make_acq_error(AcquisitionErrorCode::InvalidChannel,
                       "digital_ports entry missing string 'port'"));
  }
  const auto& port_str = item["port"].get_ref<const std::string&>();
  const auto port_opt = parse_digital_port(port_str);
  if (!port_opt.has_value()) {
    return std::unexpected(
        make_acq_error(AcquisitionErrorCode::InvalidChannel,
                       "Unknown digital port '" + port_str + "'"));
  }
  const auto hw_port_opt =
      ws::systems::hardware::digital_port_from_index(*port_opt);
  if (!hw_port_opt.has_value()) {
    return std::unexpected(make_acq_error(AcquisitionErrorCode::InvalidChannel,
                                          "Invalid digital port"));
  }
  if (!item.contains("enabled") || !item["enabled"].is_boolean()) {
    return std::unexpected(
        make_acq_error(AcquisitionErrorCode::InvalidViewport,
                       "digital_ports entry missing boolean 'enabled'"));
  }

  ws::systems::hardware::DigitalPortConfig dp_cfg;
  dp_cfg.port = *hw_port_opt;
  dp_cfg.enabled = item["enabled"].get<bool>();
  if (item.contains("threshold_v")) {
    if (!item["threshold_v"].is_number()) {
      return std::unexpected(
          make_acq_error(AcquisitionErrorCode::InvalidViewport,
                         "digital port threshold_v must be a number"));
    }
    const double th = item["threshold_v"].get<double>();
    if (!std::isfinite(th) || th < -5.0 || th > 5.0) {
      return std::unexpected(
          make_acq_error(AcquisitionErrorCode::InvalidViewport,
                         "digital port threshold_v must be in [-5, 5]"));
    }
    dp_cfg.threshold_v = th;
  }
  return dp_cfg;
}

[[nodiscard]] AcquisitionResult<
    std::vector<ws::systems::hardware::DigitalPortConfig>>
parse_digital_ports_array(const nlohmann::json& val) {
  if (!val.is_array()) {
    return std::unexpected(make_acq_error(AcquisitionErrorCode::InvalidViewport,
                                          "digital_ports must be an array"));
  }
  std::vector<ws::systems::hardware::DigitalPortConfig> out;
  out.reserve(val.size());
  for (const auto& item : val) {
    auto dp = parse_digital_port_config_item(item);
    if (!dp.has_value()) {
      return std::unexpected(std::move(dp.error()));
    }
    out.push_back(*dp);
  }
  return out;
}

[[nodiscard]] AcquisitionResult<ws::systems::hardware::TriggerMode>
parse_trigger_mode(const nlohmann::json& val) {
  using ws::systems::hardware::TriggerMode;
  if (!val.is_string()) {
    return std::unexpected(make_acq_error(AcquisitionErrorCode::InvalidViewport,
                                          "trigger.mode must be a string"));
  }
  const auto& m = val.get_ref<const std::string&>();
  if (m == "auto") {
    return TriggerMode::Auto;
  }
  if (m == "normal") {
    return TriggerMode::Normal;
  }
  if (m == "single") {
    return TriggerMode::Single;
  }
  if (m == "none") {
    return TriggerMode::None;
  }
  return std::unexpected(make_acq_error(AcquisitionErrorCode::InvalidViewport,
                                        "Unknown trigger.mode '" + m + "'"));
}

[[nodiscard]] AcquisitionResult<ws::systems::hardware::TriggerSource>
parse_trigger_source(const nlohmann::json& val) {
  using ws::systems::hardware::TriggerSource;
  if (!val.is_string()) {
    return std::unexpected(make_acq_error(AcquisitionErrorCode::InvalidViewport,
                                          "trigger.source must be a string"));
  }
  const auto& s = val.get_ref<const std::string&>();
  if (s == "A") {
    return TriggerSource::A;
  }
  if (s == "B") {
    return TriggerSource::B;
  }
  if (s == "C") {
    return TriggerSource::C;
  }
  if (s == "D") {
    return TriggerSource::D;
  }
  if (s == "EXT") {
    return TriggerSource::Ext;
  }
  if (s == "PORT0") {
    return TriggerSource::Port0;
  }
  if (s == "PORT1") {
    return TriggerSource::Port1;
  }
  return std::unexpected(make_acq_error(AcquisitionErrorCode::InvalidChannel,
                                        "Unknown trigger.source '" + s + "'"));
}

[[nodiscard]] AcquisitionResult<ws::systems::hardware::TriggerDirection>
parse_trigger_direction(const nlohmann::json& val) {
  using ws::systems::hardware::TriggerDirection;
  if (!val.is_string()) {
    return std::unexpected(
        make_acq_error(AcquisitionErrorCode::InvalidViewport,
                       "trigger.direction must be a string"));
  }
  const auto& d = val.get_ref<const std::string&>();
  if (d == "rising") {
    return TriggerDirection::Rising;
  }
  if (d == "falling") {
    return TriggerDirection::Falling;
  }
  if (d == "either") {
    return TriggerDirection::Either;
  }
  return std::unexpected(
      make_acq_error(AcquisitionErrorCode::InvalidViewport,
                     "Unknown trigger.direction '" + d + "'"));
}

[[nodiscard]] AcquisitionResult<void> apply_trigger_numeric_fields(
    const nlohmann::json& val, ws::systems::hardware::TriggerConfig& trig) {
  if (val.contains("threshold_v")) {
    if (!val["threshold_v"].is_number() ||
        !std::isfinite(val["threshold_v"].get<double>())) {
      return std::unexpected(
          make_acq_error(AcquisitionErrorCode::InvalidViewport,
                         "trigger.threshold_v must be a finite number"));
    }
    trig.threshold_v = val["threshold_v"].get<double>();
  }
  if (val.contains("auto_trigger_ms")) {
    if (!val["auto_trigger_ms"].is_number_integer()) {
      return std::unexpected(
          make_acq_error(AcquisitionErrorCode::InvalidViewport,
                         "trigger.auto_trigger_ms must be an integer"));
    }
    const auto auto_ms = val["auto_trigger_ms"].get<std::int64_t>();
    if (auto_ms < 0 || auto_ms > 60000) {
      return std::unexpected(
          make_acq_error(AcquisitionErrorCode::InvalidViewport,
                         "trigger.auto_trigger_ms must be in [0, 60000]"));
    }
    trig.auto_trigger_ms = static_cast<std::uint32_t>(auto_ms);
  }
  if (val.contains("digital_pin")) {
    if (val["digital_pin"].is_null()) {
      trig.digital_pin.reset();
    } else if (val["digital_pin"].is_number_integer()) {
      const auto pin = val["digital_pin"].get<std::int64_t>();
      if (pin < 0 || pin > 15) {
        return std::unexpected(
            make_acq_error(AcquisitionErrorCode::InvalidChannel,
                           "trigger.digital_pin must be in [0, 15]"));
      }
      trig.digital_pin = static_cast<std::uint8_t>(pin);
    } else {
      return std::unexpected(
          make_acq_error(AcquisitionErrorCode::InvalidViewport,
                         "trigger.digital_pin must be an integer or null"));
    }
  }
  return {};
}

[[nodiscard]] AcquisitionResult<void> apply_trigger_override(
    const nlohmann::json& val, ws::systems::hardware::TriggerConfig& trig) {
  if (!val.is_object()) {
    return std::unexpected(make_acq_error(AcquisitionErrorCode::InvalidViewport,
                                          "trigger must be an object"));
  }
  if (val.contains("mode")) {
    auto m = parse_trigger_mode(val["mode"]);
    if (!m.has_value()) {
      return std::unexpected(std::move(m.error()));
    }
    trig.mode = *m;
  }
  if (val.contains("source")) {
    auto s = parse_trigger_source(val["source"]);
    if (!s.has_value()) {
      return std::unexpected(std::move(s.error()));
    }
    trig.source = *s;
  }
  if (val.contains("direction")) {
    auto d = parse_trigger_direction(val["direction"]);
    if (!d.has_value()) {
      return std::unexpected(std::move(d.error()));
    }
    trig.direction = *d;
  }
  return apply_trigger_numeric_fields(val, trig);
}

[[nodiscard]] AcquisitionResult<void> apply_config_override_field(
    std::string_view key, const nlohmann::json& val,
    ws::systems::hardware::AcquisitionConfig& cfg) {
  if (key == "resolution_bits") {
    auto bits = parse_flexres_bits(val);
    if (!bits.has_value()) {
      return std::unexpected(std::move(bits.error()));
    }
    cfg.resolution_bits = *bits;
    return {};
  }
  if (key == "sample_rate_hz") {
    if (!val.is_number() || !std::isfinite(val.get<double>()) ||
        val.get<double>() <= 0.0) {
      return std::unexpected(
          make_acq_error(AcquisitionErrorCode::InvalidViewport,
                         "sample_rate_hz must be a finite number > 0"));
    }
    cfg.sample_rate_hz = val.get<double>();
    return {};
  }
  if (key == "num_samples") {
    if (!val.is_number_integer() || val.get<std::int64_t>() < 1) {
      return std::unexpected(
          make_acq_error(AcquisitionErrorCode::InvalidViewport,
                         "num_samples must be an integer >= 1"));
    }
    cfg.num_samples = static_cast<std::uint64_t>(val.get<std::int64_t>());
    return {};
  }
  if (key == "pre_trigger_ratio") {
    if (!val.is_number() || !std::isfinite(val.get<double>()) ||
        val.get<double>() < 0.0 || val.get<double>() > 1.0) {
      return std::unexpected(make_acq_error(
          AcquisitionErrorCode::InvalidViewport,
          "pre_trigger_ratio must be a finite number in [0.0, 1.0]"));
    }
    cfg.pre_trigger_ratio = val.get<double>();
    return {};
  }
  if (key == "channels") {
    auto chs = parse_channels_array(val);
    if (!chs.has_value()) {
      return std::unexpected(std::move(chs.error()));
    }
    cfg.channels = std::move(*chs);
    return {};
  }
  if (key == "digital_ports") {
    auto dps = parse_digital_ports_array(val);
    if (!dps.has_value()) {
      return std::unexpected(std::move(dps.error()));
    }
    cfg.digital_ports = std::move(*dps);
    return {};
  }
  if (key == "trigger") {
    return apply_trigger_override(val, cfg.trigger);
  }
  return std::unexpected(make_acq_error(
      AcquisitionErrorCode::InvalidViewport,
      "Unknown field '" + std::string(key) + "' in config_override_json"));
}

[[nodiscard]] AcquisitionResult<ws::systems::hardware::AcquisitionConfig>
parse_acquisition_config_override(
    std::string_view json_text,
    const ws::systems::hardware::AcquisitionConfig& base_config) {
  nlohmann::json obj;
  try {
    obj = nlohmann::json::parse(json_text);
  } catch (const nlohmann::json::exception& ex) {
    return std::unexpected(make_acq_error(
        AcquisitionErrorCode::InvalidViewport,
        std::string("Invalid config_override_json syntax: ") + ex.what()));
  }
  if (!obj.is_object()) {
    return std::unexpected(
        make_acq_error(AcquisitionErrorCode::InvalidViewport,
                       "config_override_json must be a JSON object"));
  }

  ws::systems::hardware::AcquisitionConfig cfg = base_config;
  for (const auto& [key, val] : obj.items()) {
    if (auto res = apply_config_override_field(key, val, cfg);
        !res.has_value()) {
      return std::unexpected(std::move(res.error()));
    }
  }
  return cfg;
}

// ---------------------------------------------------------------------------
// Hardware conversion & viewport re-decimation helpers
// ---------------------------------------------------------------------------

[[nodiscard]] ChannelScale convert_channel_scale(
    const ws::systems::hardware::HardwareChannelScale& hw_scale) noexcept {
  return ChannelScale{
      .channel = static_cast<std::uint8_t>(
          ws::systems::hardware::analog_channel_index(hw_scale.channel)),
      .volts_per_count = hw_scale.volts_per_count,
      .offset_volts = hw_scale.offset_volts,
      .range_mv = hw_scale.range_mv,
      .probe_attenuation =
          ws::systems::hardware::to_factor(hw_scale.probe_attenuation),
      .coupling = (hw_scale.coupling == ws::systems::hardware::Coupling::Ac)
                      ? SignalCoupling::Ac
                      : SignalCoupling::Dc,
      .clip_low = hw_scale.clip_low,
      .clip_high = hw_scale.clip_high,
  };
}

struct PreviewHookRegistry {
  std::mutex mutex;
  std::atomic<std::size_t> active_count{0};
  std::unordered_map<const AcquisitionSystem*, std::function<void()>> hooks;
};

[[nodiscard]] PreviewHookRegistry& preview_hook_registry() noexcept {
  static PreviewHookRegistry registry;
  return registry;
}

void invoke_preview_decimate_hook(const AcquisitionSystem* owner) {
  auto& reg = preview_hook_registry();
  if (reg.active_count.load(std::memory_order_acquire) == 0U ||
      owner == nullptr) {
    return;
  }
  std::function<void()> hook;
  {
    std::scoped_lock lk(reg.mutex);
    if (const auto it = reg.hooks.find(owner); it != reg.hooks.end()) {
      hook = it->second;
    }
  }
  if (hook) {
    hook();
  }
}

[[nodiscard]] CaptureError translate_hardware_error(
    const ws::systems::hardware::HardwareError& hw_err) {
  using ws::systems::hardware::HardwareErrorCode;
  const std::string hw_code(ws::systems::hardware::to_string(hw_err.code));

  AcquisitionErrorCode acq_code = AcquisitionErrorCode::CaptureNotFound;
  switch (hw_err.code) {
    case HardwareErrorCode::QueueFull:
      acq_code = AcquisitionErrorCode::QueueFull;
      break;
    case HardwareErrorCode::ConfigInvalid:
      if (hw_err.message.has_value() &&
          hw_err.message->find("timeout_ms") != std::string::npos) {
        acq_code = AcquisitionErrorCode::TimeoutOutOfRange;
      } else {
        acq_code = AcquisitionErrorCode::InvalidViewport;
      }
      break;
    case HardwareErrorCode::CaptureTimeout:
    case HardwareErrorCode::DeviceNotFound:
    case HardwareErrorCode::DeviceBusy:
    case HardwareErrorCode::HardwareReleased:
    case HardwareErrorCode::DriverError:
    case HardwareErrorCode::ManualLockActive:
    case HardwareErrorCode::LeaseNotOwned:
    case HardwareErrorCode::ConfigRevisionMismatch:
    case HardwareErrorCode::CaptureAborted:
    case HardwareErrorCode::ProfileLoadFailed:
      acq_code = AcquisitionErrorCode::CaptureNotFound;
      break;
  }

  return CaptureError{
      .error = ws::make_error(acq_code, hw_err.message, hw_err.source,
                              hw_err.context),
      .upstream_domain = std::string("hardware"),
      .upstream_code = hw_code,
  };
}

[[nodiscard]] CaptureError translate_bus_capture_error(
    const ws::BusError& bus_err) {
  auto build_msg = [&](std::string_view prefix) -> std::string {
    if (bus_err.message.has_value() && !bus_err.message->empty()) {
      return std::string(prefix) + ": " + *bus_err.message;
    }
    return std::string(prefix);
  };
  const auto source = (bus_err.source.has_value() && !bus_err.source->empty())
                          ? bus_err.source
                          : std::optional<std::string>(std::string("bus"));
  if (bus_err.code == ws::BusErrorCode::QueueFull) {
    return CaptureError{
        .error = ws::make_error(AcquisitionErrorCode::QueueFull,
                                build_msg("Hardware capture queue saturated"),
                                source, bus_err.context),
        .upstream_domain = std::string("bus"),
        .upstream_code = std::string("QueueFull"),
    };
  }
  if (bus_err.code == ws::BusErrorCode::Timeout) {
    return CaptureError{
        .error = ws::make_error(
            AcquisitionErrorCode::CaptureNotFound,
            build_msg("Timed out waiting for hardware capture response"),
            source, bus_err.context),
        .upstream_domain = std::string("hardware"),
        .upstream_code = std::string("CaptureTimeout"),
    };
  }
  return CaptureError{
      .error = ws::make_error(
          AcquisitionErrorCode::CaptureNotFound,
          build_msg("Failed to dispatch ExecuteBlockCapture to hardware"),
          source, bus_err.context),
      .upstream_domain = std::string("bus"),
      .upstream_code = std::string(ws::to_string(bus_err.code)),
  };
}

[[nodiscard]] std::shared_future<CaptureResult> make_ready_capture_future(
    CaptureResult result) {
  std::promise<CaptureResult> promise;
  auto fut = promise.get_future().share();
  promise.set_value(std::move(result));
  return fut;
}

struct SelectedChannels {
  std::vector<std::uint8_t> analog_channels;
  bool digital_port0 = false;
  bool digital_port1 = false;
  std::vector<std::string> channel_names;
};

[[nodiscard]] SelectedChannels resolve_default_channels(
    const CaptureViewRef& view) {
  SelectedChannels out;
  const SampleMetadata& meta = view.metadata();
  for (const auto& scale : meta.analog_scales) {
    if (scale.channel < kAnalogChannelCount &&
        !view.analog_span(scale.channel).empty()) {
      out.analog_channels.push_back(scale.channel);
      out.channel_names.emplace_back(analog_channel_name(scale.channel));
    }
  }
  if (meta.has_digital_port(kDigitalPort0) &&
      !view.digital_span(kDigitalPort0).empty()) {
    out.digital_port0 = true;
    out.channel_names.emplace_back("PORT0");
  }
  if (meta.has_digital_port(kDigitalPort1) &&
      !view.digital_span(kDigitalPort1).empty()) {
    out.digital_port1 = true;
    out.channel_names.emplace_back("PORT1");
  }
  return out;
}

[[nodiscard]] AcquisitionResult<void> add_requested_channel(
    const CaptureViewRef& view, const std::string& name,
    std::array<bool, kAnalogChannelCount>& seen_analog, SelectedChannels& out) {
  const SampleMetadata& meta = view.metadata();
  if (const auto ch = parse_analog_channel(name); ch.has_value()) {
    if (meta.find_analog_scale(*ch) == nullptr ||
        view.analog_span(*ch).empty()) {
      return std::unexpected(make_acq_error(
          AcquisitionErrorCode::InvalidChannel,
          "Analog channel '" + name + "' is not present in capture '" +
              meta.capture_id + "'"));
    }
    if (!seen_analog[*ch]) {
      seen_analog[*ch] = true;
      out.analog_channels.push_back(*ch);
      out.channel_names.emplace_back(analog_channel_name(*ch));
    }
    return {};
  }

  if (const auto port = parse_digital_port(name); port.has_value()) {
    if (!meta.has_digital_port(*port) || view.digital_span(*port).empty()) {
      return std::unexpected(make_acq_error(
          AcquisitionErrorCode::InvalidChannel,
          "Digital port '" + name + "' is not present in capture '" +
              meta.capture_id + "'"));
    }
    if (*port == kDigitalPort0 && !out.digital_port0) {
      out.digital_port0 = true;
      out.channel_names.emplace_back("PORT0");
    } else if (*port == kDigitalPort1 && !out.digital_port1) {
      out.digital_port1 = true;
      out.channel_names.emplace_back("PORT1");
    }
    return {};
  }

  return std::unexpected(
      make_acq_error(AcquisitionErrorCode::InvalidChannel,
                     "Unknown channel identifier '" + name +
                         "' (expected A, B, C, D, PORT0, or PORT1)"));
}

[[nodiscard]] AcquisitionResult<SelectedChannels> resolve_selected_channels(
    const CaptureViewRef& view, const std::vector<std::string>& requested) {
  if (requested.empty()) {
    return resolve_default_channels(view);
  }
  SelectedChannels out;
  std::array<bool, kAnalogChannelCount> seen_analog{};
  for (const auto& name : requested) {
    if (auto r = add_requested_channel(view, name, seen_analog, out);
        !r.has_value()) {
      return std::unexpected(std::move(r.error()));
    }
  }
  return out;
}

struct SampleSliceBounds {
  std::size_t i_start = 0;
  std::size_t i_end = 0;
  std::int64_t t_start_ns = 0;
  std::int64_t t_end_ns = 0;
};

[[nodiscard]] AcquisitionResult<SampleSliceBounds> resolve_sample_slice_bounds(
    const SampleMetadata& meta, std::optional<std::int64_t> req_t_start_ns,
    std::optional<std::int64_t> req_t_end_ns) {
  if (meta.num_samples == 0U) {
    return std::unexpected(make_acq_error(AcquisitionErrorCode::InvalidViewport,
                                          "Capture contains 0 samples"));
  }

  const auto n = static_cast<std::size_t>(meta.num_samples);
  const double dt = effective_sample_interval_ns(meta.sample_interval_ns,
                                                 meta.sample_rate_hz);

  if (!req_t_start_ns.has_value() && !req_t_end_ns.has_value()) {
    return SampleSliceBounds{
        .i_start = 0U,
        .i_end = n,
        .t_start_ns = meta.t_start_ns,
        .t_end_ns = meta.t_end_ns,
    };
  }

  const std::int64_t t_start = req_t_start_ns.value_or(meta.t_start_ns);
  const std::int64_t t_end = req_t_end_ns.value_or(meta.t_end_ns);
  if (t_start >= t_end) {
    return std::unexpected(
        make_acq_error(AcquisitionErrorCode::InvalidViewport,
                       "Viewport requires t_start_ns < t_end_ns"));
  }

  if (n == 1U) {
    if (t_end < meta.t_start_ns || t_start > meta.t_start_ns) {
      return std::unexpected(
          make_acq_error(AcquisitionErrorCode::InvalidViewport,
                         "Viewport does not overlap capture time range"));
    }
    return SampleSliceBounds{
        .i_start = 0U,
        .i_end = 1U,
        .t_start_ns = meta.t_start_ns,
        .t_end_ns = meta.t_start_ns,
    };
  }

  if (!std::isfinite(dt) || dt <= 0.0) {
    return std::unexpected(
        make_acq_error(AcquisitionErrorCode::InvalidViewport,
                       "Capture metadata has invalid sample_interval_ns"));
  }

  if (t_end < meta.t_start_ns || t_start > meta.t_end_ns) {
    return std::unexpected(
        make_acq_error(AcquisitionErrorCode::InvalidViewport,
                       "Viewport does not overlap capture time range"));
  }

  // Cast both operands to double BEFORE subtracting so extreme client bounds
  // (e.g. INT64_MIN / INT64_MAX with negative pre-trigger t_start_ns) never
  // trigger signed int64_t overflow UB.
  const double start_f = std::floor(
      (static_cast<double>(t_start) - static_cast<double>(meta.t_start_ns)) /
      dt);
  const double end_f = std::ceil(
      (static_cast<double>(t_end) - static_cast<double>(meta.t_start_ns)) / dt);

  const auto max_idx = static_cast<double>(n - 1U);
  const auto i_start =
      static_cast<std::size_t>(std::clamp(start_f, 0.0, max_idx));
  const auto i_end_incl =
      static_cast<std::size_t>(std::clamp(end_f, 0.0, max_idx));
  const std::size_t i_end = i_end_incl + 1U;
  if (i_start >= i_end || i_end > n) {
    return std::unexpected(
        make_acq_error(AcquisitionErrorCode::InvalidViewport,
                       "Viewport maps to an empty sample range"));
  }

  const std::int64_t eff_t_start =
      meta.t_start_ns + std::llround(static_cast<double>(i_start) * dt);
  const std::int64_t eff_t_end =
      meta.t_start_ns + std::llround(static_cast<double>(i_end - 1U) * dt);
  return SampleSliceBounds{
      .i_start = i_start,
      .i_end = i_end,
      .t_start_ns = eff_t_start,
      .t_end_ns = eff_t_end,
  };
}

[[nodiscard]] AcquisitionResult<void> decimate_analog_channels(
    const CaptureViewRef& view, const SelectedChannels& channels,
    const SampleSliceBounds& bounds, std::size_t effective_bins,
    SliceResult& slice) {
  const SampleMetadata& meta = view.metadata();
  const std::size_t slice_len = bounds.i_end - bounds.i_start;
  slice.envelope.analog.reserve(channels.analog_channels.size());
  slice.analog_stats.reserve(channels.analog_channels.size());
  std::vector<AnalogEnvelopeBin> tmp_bins(effective_bins);

  for (const std::uint8_t ch : channels.analog_channels) {
    const ChannelScale* scale = meta.find_analog_scale(ch);
    if (scale == nullptr) {
      return std::unexpected(
          make_acq_error(AcquisitionErrorCode::InvalidChannel,
                         "Missing ChannelScale for analog channel"));
    }
    const auto full_span = view.analog_span(ch);
    if (bounds.i_end > full_span.size()) {
      return std::unexpected(make_acq_error(
          AcquisitionErrorCode::InvalidViewport,
          "Analog sample span shorter than metadata num_samples"));
    }
    auto dec_res = detail::decimate_analog_minmax_with_stats(
        full_span.subspan(bounds.i_start, slice_len), *scale, effective_bins,
        tmp_bins);
    if (!dec_res.has_value()) {
      return std::unexpected(std::move(dec_res.error()));
    }

    const std::size_t written = dec_res->bins_written;
    AnalogEnvelopeSeries series;
    series.channel = ch;
    series.scale = *scale;
    series.clipped = dec_res->stats.clipped;
    series.min_v.resize(written);
    series.max_v.resize(written);
    series.min_raw.resize(written);
    series.max_raw.resize(written);
    for (std::size_t b = 0; b < written; ++b) {
      series.min_v[b] = tmp_bins[b].min_v;
      series.max_v[b] = tmp_bins[b].max_v;
      series.min_raw[b] = tmp_bins[b].min_raw;
      series.max_raw[b] = tmp_bins[b].max_raw;
    }

    slice.envelope.analog.push_back(std::move(series));
    slice.analog_stats.push_back(dec_res->stats);
  }
  return {};
}

[[nodiscard]] AcquisitionResult<void> decimate_digital_channels(
    const CaptureViewRef& view, const SelectedChannels& channels,
    const SampleSliceBounds& bounds, std::size_t effective_bins,
    SliceResult& slice) {
  if (!channels.digital_port0 && !channels.digital_port1) {
    return {};
  }
  const SampleMetadata& meta = view.metadata();
  const std::size_t slice_len = bounds.i_end - bounds.i_start;
  std::span<const std::int16_t> p0_sub;
  std::span<const std::int16_t> p1_sub;

  if (channels.digital_port0) {
    const auto full_p0 = view.digital_span(kDigitalPort0);
    if (bounds.i_end > full_p0.size()) {
      return std::unexpected(make_acq_error(
          AcquisitionErrorCode::InvalidViewport,
          "PORT0 sample span shorter than metadata num_samples"));
    }
    p0_sub = full_p0.subspan(bounds.i_start, slice_len);
  }
  if (channels.digital_port1) {
    const auto full_p1 = view.digital_span(kDigitalPort1);
    if (bounds.i_end > full_p1.size()) {
      return std::unexpected(make_acq_error(
          AcquisitionErrorCode::InvalidViewport,
          "PORT1 sample span shorter than metadata num_samples"));
    }
    p1_sub = full_p1.subspan(bounds.i_start, slice_len);
  }

  std::vector<DigitalEnvelopeBin> tmp_dig_bins(effective_bins);
  auto dig_env_res = detail::decimate_digital_envelope(
      p0_sub, p1_sub, effective_bins, tmp_dig_bins);
  if (!dig_env_res.has_value()) {
    return std::unexpected(std::move(dig_env_res.error()));
  }

  const std::size_t written = dig_env_res->bins_written;
  DigitalEnvelopeSeries dig_series;
  dig_series.low_mask.resize(written);
  dig_series.high_mask.resize(written);
  dig_series.toggle_mask.resize(written);
  for (std::size_t b = 0; b < written; ++b) {
    dig_series.low_mask[b] = tmp_dig_bins[b].low_mask;
    dig_series.high_mask[b] = tmp_dig_bins[b].high_mask;
    dig_series.toggle_mask[b] = tmp_dig_bins[b].toggle_mask;
  }
  slice.envelope.digital_envelope = std::move(dig_series);

  const double dt = effective_sample_interval_ns(meta.sample_interval_ns,
                                                 meta.sample_rate_hz, 1.0);
  const std::size_t rle_cap =
      std::min<std::size_t>(slice_len, kMaxEnvelopeRleTransitions);
  std::vector<DigitalTransition> rle_buf(rle_cap);
  auto rle_res = detail::compress_digital_rle(p0_sub, p1_sub, bounds.t_start_ns,
                                              dt, rle_buf);
  if (!rle_res.has_value()) {
    return std::unexpected(std::move(rle_res.error()));
  }
  rle_buf.resize(rle_res->transitions_written);
  slice.envelope.digital_rle = std::move(rle_buf);

  if (channels.digital_port0) {
    slice.digital_summary.push_back(dig_env_res->port_summaries[kDigitalPort0]);
  }
  if (channels.digital_port1) {
    slice.digital_summary.push_back(dig_env_res->port_summaries[kDigitalPort1]);
  }
  return {};
}

struct DecimatedViewportResult {
  SliceResult slice;
  std::vector<std::string> channel_names;
};

[[nodiscard]] AcquisitionResult<DecimatedViewportResult>
decimate_viewport_from_view(const CaptureViewRef& view,
                            std::optional<std::int64_t> req_t_start_ns,
                            std::optional<std::int64_t> req_t_end_ns,
                            std::uint32_t requested_bins,
                            const std::vector<std::string>& req_channels) {
  const SampleMetadata& meta = view.metadata();

  auto channels_res = resolve_selected_channels(view, req_channels);
  if (!channels_res.has_value()) {
    return std::unexpected(std::move(channels_res.error()));
  }

  auto bounds_res =
      resolve_sample_slice_bounds(meta, req_t_start_ns, req_t_end_ns);
  if (!bounds_res.has_value()) {
    return std::unexpected(std::move(bounds_res.error()));
  }

  const std::size_t slice_len = bounds_res->i_end - bounds_res->i_start;
  const std::size_t effective_bins =
      std::min<std::size_t>(requested_bins, slice_len);

  DecimatedViewportResult out;
  out.channel_names = channels_res->channel_names;
  out.slice.envelope.capture_id = meta.capture_id;
  out.slice.envelope.t_start_ns = bounds_res->t_start_ns;
  out.slice.envelope.t_end_ns = bounds_res->t_end_ns;
  out.slice.envelope.bin_count = static_cast<std::uint32_t>(effective_bins);
  out.slice.envelope.sample_rate_hz = meta.sample_rate_hz;

  if (auto r = decimate_analog_channels(view, *channels_res, *bounds_res,
                                        effective_bins, out.slice);
      !r.has_value()) {
    return std::unexpected(std::move(r.error()));
  }
  if (auto r = decimate_digital_channels(view, *channels_res, *bounds_res,
                                         effective_bins, out.slice);
      !r.has_value()) {
    return std::unexpected(std::move(r.error()));
  }
  return out;
}

[[nodiscard]] SampleMetadata build_sample_metadata_from_hw(
    const CaptureId& capture_id,
    const ws::systems::hardware::CapturedBlockMetadata& hw_meta) {
  SampleMetadata metadata;
  metadata.capture_id = capture_id;
  metadata.captured_at_ns = hw_meta.captured_at_ns;
  metadata.sample_rate_hz = hw_meta.sample_rate_hz;
  metadata.sample_interval_ns = effective_sample_interval_ns(
      hw_meta.sample_interval_ns, hw_meta.sample_rate_hz);
  metadata.num_samples = hw_meta.num_samples;
  metadata.trigger_index = hw_meta.trigger_index;
  metadata.t_start_ns = hw_meta.t_start_ns;
  metadata.t_end_ns = hw_meta.t_end_ns;
  metadata.resolution_bits =
      ws::systems::hardware::to_bits(hw_meta.resolution_bits);
  metadata.trigger_fired = hw_meta.trigger_fired;

  metadata.analog_scales.reserve(hw_meta.analog_scale_count);
  for (const auto& hw_scale : hw_meta.active_analog_scales()) {
    metadata.analog_scales.push_back(convert_channel_scale(hw_scale));
  }
  metadata.enabled_digital_ports.reserve(hw_meta.enabled_digital_port_count);
  for (const auto hw_port : hw_meta.active_digital_ports()) {
    metadata.enabled_digital_ports.push_back(static_cast<std::uint8_t>(
        ws::systems::hardware::digital_port_index(hw_port)));
  }
  return metadata;
}

[[nodiscard]] AcquisitionResult<PreviewEnvelopeReady>
build_preview_envelope_from_slab(
    std::uint64_t sequence, std::uint64_t config_revision,
    const ws::systems::hardware::CapturedBlockMetadata& hw_meta,
    const SlabHandle& slab, std::uint32_t requested_bins) {
  if (!slab.valid()) {
    return std::unexpected(make_acq_error(AcquisitionErrorCode::NoFreeSlab,
                                          "Invalid preview SlabHandle"));
  }
  if (hw_meta.num_samples == 0U ||
      hw_meta.num_samples > slab.capacity_samples()) {
    return std::unexpected(
        make_acq_error(AcquisitionErrorCode::SampleLimitExceeded,
                       "Preview sample count exceeds preview slab capacity"));
  }

  const CaptureId preview_id = "preview-" + std::to_string(sequence);
  SampleMetadata metadata = build_sample_metadata_from_hw(preview_id, hw_meta);
  CaptureViewRef view = CaptureViewRef::from_slab(slab, metadata);
  if (!view.valid()) {
    return std::unexpected(make_acq_error(AcquisitionErrorCode::NoFreeSlab,
                                          "Failed to pin preview slab view"));
  }

  auto dec_res = decimate_viewport_from_view(view, std::nullopt, std::nullopt,
                                             requested_bins, {});
  if (!dec_res.has_value()) {
    return std::unexpected(std::move(dec_res.error()));
  }

  return PreviewEnvelopeReady{
      .sequence = sequence,
      .config_revision = config_revision,
      .trigger_fired = hw_meta.trigger_fired,
      .metadata = std::move(metadata),
      .envelope = std::move(dec_res->slice.envelope),
      .analog_stats = std::move(dec_res->slice.analog_stats),
      .digital_summary = std::move(dec_res->slice.digital_summary),
  };
}

[[nodiscard]] AcquisitionResult<CaptureSummary> build_capture_summary_from_slab(
    const CaptureId& capture_id, const RequestCapture& req,
    std::uint64_t config_revision,
    const ws::systems::hardware::CapturedBlockMetadata& hw_meta,
    const SlabHandle& slab) {
  const auto n = static_cast<std::size_t>(hw_meta.num_samples);
  SampleMetadata metadata = build_sample_metadata_from_hw(capture_id, hw_meta);

  CaptureSummary summary;
  summary.capture_id = capture_id;
  summary.request_id = req.request_id;
  summary.deduplicated = false;
  summary.config_revision = config_revision;
  summary.metadata = std::move(metadata);
  summary.in_ram = true;
  summary.persisted = false;

  summary.analog_stats.reserve(summary.metadata.analog_scales.size());
  for (const auto& scale : summary.metadata.analog_scales) {
    auto stats_res = detail::compute_analog_stats(
        slab.const_analog_span(scale.channel).first(n), scale);
    if (!stats_res.has_value()) {
      return std::unexpected(std::move(stats_res.error()));
    }
    summary.analog_stats.push_back(*stats_res);
  }

  if (!summary.metadata.enabled_digital_ports.empty()) {
    std::span<const std::int16_t> p0;
    std::span<const std::int16_t> p1;
    if (summary.metadata.has_digital_port(kDigitalPort0)) {
      p0 = slab.const_digital_span(kDigitalPort0).first(n);
    }
    if (summary.metadata.has_digital_port(kDigitalPort1)) {
      p1 = slab.const_digital_span(kDigitalPort1).first(n);
    }
    DigitalEnvelopeBin summary_bin{};
    auto dig_res = detail::decimate_digital_envelope(
        p0, p1, 1U, std::span<DigitalEnvelopeBin>(&summary_bin, 1U));
    if (!dig_res.has_value()) {
      return std::unexpected(std::move(dig_res.error()));
    }
    for (const std::uint8_t port : summary.metadata.enabled_digital_ports) {
      if (port < kDigitalPortCount) {
        summary.digital_summary.push_back(dig_res->port_summaries[port]);
      }
    }
  }

  return summary;
}

}  // namespace

struct AcquisitionSystem::Impl {
  struct ResolvedCapturePlan {
    std::uint64_t target_num_samples = 0;
    std::uint64_t known_config_revision = 0;
    bool have_hw_status = false;
    std::optional<ws::systems::hardware::AcquisitionConfig> config_override;
  };

  Impl(const AcquisitionSystem* owner, ws::Bus& bus_ref,
       AcquisitionSystemOptions opts)
      : owner_system(owner),
        bus(bus_ref),
        options(std::move(opts)),
        schema(make_acquisition_schema()) {}

  ~Impl() {
    const auto res = stop_impl();
    if (!res.has_value()) {
      (void)res.error().code;
    }
    if (owner_system != nullptr) {
      detail::clear_preview_decimate_hook(*owner_system);
    }
    // Explicitly tear down CaptureStore before SlabPool destroys.
    capture_store.reset();
    request_id_cache.reset();
    slab_pool.reset();
  }

  template <typename EventT>
  void publish_event(EventT event, ws::CorrelationId correlation_id =
                                       ws::kNoCorrelationId) const {
    if (bus.is_stopped()) {
      return;
    }
    const ws::MessageContext ctx{
        .correlation_id = correlation_id,
        .source = std::string(kSystemName),
    };
    const auto res = bus.publish(std::move(event), ctx);
    if (!res.has_value()) {
      (void)res.error().code;
    }
  }

  [[nodiscard]] CaptureId next_capture_id() {
    const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::system_clock::now().time_since_epoch())
                            .count();
    const std::uint64_t epoch_ms =
        now_ms > 0 ? static_cast<std::uint64_t>(now_ms) : 0ULL;
    const std::uint64_t seq =
        capture_sequence.fetch_add(1ULL, std::memory_order_relaxed) + 1ULL;
    return "cap-" + std::to_string(epoch_ms) + "-" + std::to_string(seq);
  }

  void handle_persist_completed(const CaptureId& capture_id, bool success,
                                std::uint64_t bytes_written,
                                std::optional<AcquisitionError> error) {
    bool should_publish = false;
    {
      std::scoped_lock lk(state_mutex);
      if (stopping || !started) {
        return;
      }
      should_publish = true;
      if (success) {
        if (health.state == ws::systems::Health::Degraded) {
          health = ws::systems::HealthStatus{
              .state = ws::systems::Health::Healthy,
              .detail = std::nullopt,
          };
        }
      } else {
        const std::string detail_msg =
            error.has_value()
                ? format_acquisition_error(*error)
                : std::string(
                      "[acquisition] PersistenceFailed: disk write "
                      "failed for capture '" +
                      capture_id + "'");
        health = ws::systems::HealthStatus{
            .state = ws::systems::Health::Degraded,
            .detail = detail_msg,
        };
      }
    }

    if (should_publish && success) {
      publish_event(CapturePersisted{
          .capture_id = capture_id,
          .bytes_written = bytes_written,
      });
    }
  }

  [[nodiscard]] std::optional<ws::systems::hardware::HardwareStatusSnapshot>
  query_hardware_status(ws::CorrelationId correlation_id) const {
    ws::CommandOptions status_opts;
    status_opts.correlation_id = correlation_id;
    status_opts.source = std::string(kSystemName);
    auto res = bus.send_request<ws::systems::hardware::HardwareStatusSnapshot>(
        ws::systems::hardware::GetHardwareStatus{}, std::move(status_opts),
        kHardwareStatusTimeout);
    if (!res.has_value()) {
      return std::nullopt;
    }
    return *res;
  }

  [[nodiscard]] AcquisitionResult<ResolvedCapturePlan> resolve_capture_plan(
      const RequestCapture& req, const AcquisitionSystemSettings& cur_settings,
      ws::CorrelationId correlation_id) const {
    if (req.timeout_ms.has_value() &&
        (*req.timeout_ms == 0U || *req.timeout_ms > kMaxCaptureTimeoutMs)) {
      return std::unexpected(
          make_acq_error(AcquisitionErrorCode::TimeoutOutOfRange,
                         "timeout_ms must be in (0, " +
                             std::to_string(kMaxCaptureTimeoutMs) + "]"));
    }

    ws::systems::hardware::AcquisitionConfig base_hw_config =
        ws::systems::hardware::default_acquisition_config();
    ResolvedCapturePlan plan;
    if (const auto status = query_hardware_status(correlation_id);
        status.has_value()) {
      base_hw_config = status->active_config;
      plan.known_config_revision = status->config_revision;
      plan.have_hw_status = true;
    }

    if (req.config_override_json.has_value() &&
        !trim_ascii(*req.config_override_json).empty()) {
      auto parsed = parse_acquisition_config_override(*req.config_override_json,
                                                      base_hw_config);
      if (!parsed.has_value()) {
        return std::unexpected(std::move(parsed.error()));
      }
      plan.config_override = std::move(*parsed);
    }

    plan.target_num_samples = plan.config_override.has_value()
                                  ? plan.config_override->num_samples
                                  : base_hw_config.num_samples;
    if (req.num_samples.has_value()) {
      plan.target_num_samples = *req.num_samples;
    }

    if (plan.target_num_samples == 0U) {
      return std::unexpected(make_acq_error(
          AcquisitionErrorCode::InvalidViewport, "num_samples must be >= 1"));
    }
    if (plan.target_num_samples > cur_settings.max_samples_per_capture) {
      return std::unexpected(make_acq_error(
          AcquisitionErrorCode::SampleLimitExceeded,
          "Requested num_samples (" + std::to_string(plan.target_num_samples) +
              ") exceeds max_samples_per_capture (" +
              std::to_string(cur_settings.max_samples_per_capture) + ")"));
    }

    if (req.num_samples.has_value()) {
      if (plan.config_override.has_value()) {
        plan.config_override->num_samples = plan.target_num_samples;
      } else if (plan.have_hw_status &&
                 plan.target_num_samples != base_hw_config.num_samples) {
        ws::systems::hardware::AcquisitionConfig patched = base_hw_config;
        patched.num_samples = plan.target_num_samples;
        plan.config_override = std::move(patched);
      }
    }
    return plan;
  }

  [[nodiscard]] AcquisitionResult<SlabHandle> acquire_capture_slab_with_evict()
      const {
    auto slab_res = slab_pool->acquire_capture();
    if (slab_res.has_value()) {
      return slab_res;
    }

    if (capture_store->evict_oldest_unpinned_ram_entry()) {
      slab_res = slab_pool->acquire_capture();
      if (slab_res.has_value()) {
        return slab_res;
      }
    }

    // If RAM entries are pinned only by in-flight background persistence jobs,
    // wait briefly for persistence to drop its pin, then retry unpinned
    // reclamation without disturbing externally pinned CaptureViewRefs.
    (void)capture_store->flush_persistence(std::chrono::milliseconds{2000});
    slab_res = slab_pool->acquire_capture();
    if (slab_res.has_value()) {
      return slab_res;
    }

    while (capture_store->evict_oldest_unpinned_ram_entry()) {
      slab_res = slab_pool->acquire_capture();
      if (slab_res.has_value()) {
        return slab_res;
      }
    }
    return slab_res;
  }

  [[nodiscard]] std::expected<ws::systems::hardware::CapturedBlockMetadata,
                              CaptureError>
  dispatch_hardware_capture(const RequestCapture& req,
                            const ResolvedCapturePlan& plan,
                            const SlabHandle& slab,
                            ws::CorrelationId correlation_id) const {
    ws::systems::hardware::ExecuteBlockCapture hw_req{
        .target = detail::to_hardware_capture_buffer_target(
            slab, static_cast<std::size_t>(plan.target_num_samples)),
        .config_override = plan.config_override,
        .expected_config_revision = req.expected_config_revision,
        .timeout_ms = req.timeout_ms,
        .holder_id = req.holder_id,
        .request_id = req.request_id.value_or(std::string{}),
    };

    const std::uint32_t wait_ms =
        req.timeout_ms.value_or(kDefaultHardwareWaitTimeoutMs) +
        kHardwareBusTimeoutHeadroomMs;
    ws::CommandOptions cap_opts;
    cap_opts.correlation_id = correlation_id;
    cap_opts.source = std::string(kSystemName);

    auto bus_res = bus.send_request<ws::systems::hardware::HardwareResult<
        ws::systems::hardware::CapturedBlockMetadata>>(
        std::move(hw_req), std::move(cap_opts),
        std::chrono::milliseconds{wait_ms});
    if (!bus_res.has_value()) {
      return std::unexpected(translate_bus_capture_error(bus_res.error()));
    }
    if (!bus_res->has_value()) {
      return std::unexpected(translate_hardware_error(bus_res->error()));
    }
    const auto& hw_meta = **bus_res;
    if (hw_meta.num_samples == 0U ||
        hw_meta.num_samples > slab.capacity_samples()) {
      return std::unexpected(CaptureError::from_acquisition(make_acq_error(
          AcquisitionErrorCode::SampleLimitExceeded,
          "Hardware returned invalid sample count (" +
              std::to_string(hw_meta.num_samples) + ") for slab capacity (" +
              std::to_string(slab.capacity_samples()) + ")")));
    }
    return hw_meta;
  }

  [[nodiscard]] CaptureResult execute_new_capture(
      const RequestCapture& req, const AcquisitionSystemSettings& cur_settings,
      ws::CorrelationId correlation_id) {
    auto plan_res = resolve_capture_plan(req, cur_settings, correlation_id);
    if (!plan_res.has_value()) {
      return std::unexpected(
          CaptureError::from_acquisition(std::move(plan_res.error())));
    }

    auto slab_res = acquire_capture_slab_with_evict();
    if (!slab_res.has_value()) {
      return std::unexpected(
          CaptureError::from_acquisition(std::move(slab_res.error())));
    }
    SlabHandle slab = std::move(*slab_res);

    {
      std::scoped_lock lk(capture_queue_mutex);
      if (capture_worker_stopping) {
        return std::unexpected(CaptureError{
            .error = make_acq_error(
                AcquisitionErrorCode::CaptureNotFound,
                "AcquisitionSystem stopping before hardware capture arm"),
            .upstream_domain = std::string("hardware"),
            .upstream_code = std::string("CaptureAborted"),
        });
      }
    }

    auto hw_meta_res =
        dispatch_hardware_capture(req, *plan_res, slab, correlation_id);
    if (!hw_meta_res.has_value()) {
      return std::unexpected(std::move(hw_meta_res.error()));
    }

    std::uint64_t final_rev = plan_res->known_config_revision;
    if (plan_res->config_override.has_value() && plan_res->have_hw_status) {
      if (const auto post_status = query_hardware_status(correlation_id);
          post_status.has_value()) {
        final_rev = post_status->config_revision;
      }
    }

    auto summary_res = build_capture_summary_from_slab(
        next_capture_id(), req, final_rev, *hw_meta_res, slab);
    if (!summary_res.has_value()) {
      return std::unexpected(
          CaptureError::from_acquisition(std::move(summary_res.error())));
    }

    auto stored = capture_store->store_capture(
        std::move(slab), std::move(*summary_res), req.persist);
    if (!stored.has_value()) {
      return std::unexpected(
          CaptureError::from_acquisition(std::move(stored.error())));
    }
    return std::move(*stored);
  }

  void publish_capture_failed(const std::optional<std::string>& request_id,
                              const CaptureError& err,
                              ws::CorrelationId correlation_id) const {
    publish_event(
        CaptureFailed{
            .request_id = request_id,
            .error = err.error,
            .upstream_domain = err.upstream_domain,
            .upstream_code = err.upstream_code,
        },
        correlation_id);
  }

  void send_hardware_abort_capture(std::string_view reason) const {
    if (bus.is_stopped()) {
      return;
    }
    ws::CommandOptions opts;
    opts.source = std::string(kSystemName);
    const auto res = bus.send_command(
        ws::systems::hardware::AbortCapture{.reason = std::string(reason)},
        std::move(opts));
    if (!res.has_value()) {
      (void)res.error().code;
    }
  }

  struct CaptureJob {
    RequestCapture req;
    AcquisitionSystemSettings settings_snapshot;
    ws::CorrelationId correlation_id = ws::kNoCorrelationId;
    std::optional<detail::RequestIdCache::OwnerGuard> owner_guard;
    std::promise<CaptureResult> owner_promise;
  };

  void fail_capture_job(CaptureJob& job, const CaptureError& err) const {
    if (job.owner_guard.has_value()) {
      job.owner_guard->complete_failure(err);
    }
    publish_capture_failed(job.req.request_id, err, job.correlation_id);
    job.owner_promise.set_value(std::unexpected(err));
  }

  void capture_worker_loop() {
    for (;;) {
      CaptureJob job;
      {
        std::unique_lock lk(capture_queue_mutex);
        capture_queue_cv.wait(lk, [this]() {
          return capture_worker_stopping || !capture_queue.empty();
        });
        if (capture_worker_stopping) {
          break;
        }
        job = std::move(capture_queue.front());
        capture_queue.pop_front();
      }

      auto res = execute_new_capture(job.req, job.settings_snapshot,
                                     job.correlation_id);
      if (!res.has_value()) {
        fail_capture_job(job, res.error());
        continue;
      }

      if (job.owner_guard.has_value()) {
        job.owner_guard->complete_success(*res);
      }
      publish_event(CaptureReady{.summary = *res}, job.correlation_id);
      job.owner_promise.set_value(std::move(*res));
    }

    std::deque<CaptureJob> remaining;
    {
      std::scoped_lock lk(capture_queue_mutex);
      remaining.swap(capture_queue);
      capture_worker_exited = true;
    }
    capture_queue_cv.notify_all();

    const CaptureError stop_err{
        .error = make_acq_error(
            AcquisitionErrorCode::CaptureNotFound,
            "AcquisitionSystem stopping while request was queued"),
        .upstream_domain = std::string("hardware"),
        .upstream_code = std::string("CaptureAborted"),
    };
    for (auto& pending : remaining) {
      fail_capture_job(pending, stop_err);
    }
  }

  [[nodiscard]] AcquisitionResult<CaptureSubmission> handle_request_capture(
      const RequestCapture& req, ws::CorrelationId correlation_id) {
    AcquisitionSystemSettings cur_settings;
    {
      std::scoped_lock lk(state_mutex);
      if (!started || stopping || !slab_pool || !capture_store ||
          !request_id_cache) {
        return std::unexpected(
            make_acq_error(AcquisitionErrorCode::CaptureNotFound,
                           "AcquisitionSystem is not running"));
      }
      cur_settings = settings;
    }

    auto reject_admission =
        [&](AcquisitionError err) -> AcquisitionResult<CaptureSubmission> {
      publish_capture_failed(
          req.request_id, CaptureError::from_acquisition(err), correlation_id);
      return std::unexpected(std::move(err));
    };

    if (req.timeout_ms.has_value() &&
        (*req.timeout_ms == 0U || *req.timeout_ms > kMaxCaptureTimeoutMs)) {
      return reject_admission(
          make_acq_error(AcquisitionErrorCode::TimeoutOutOfRange,
                         "timeout_ms must be in (0, " +
                             std::to_string(kMaxCaptureTimeoutMs) + "]"));
    }
    if (req.num_samples.has_value()) {
      if (*req.num_samples == 0U) {
        return reject_admission(make_acq_error(
            AcquisitionErrorCode::InvalidViewport, "num_samples must be >= 1"));
      }
      if (*req.num_samples > cur_settings.max_samples_per_capture) {
        return reject_admission(make_acq_error(
            AcquisitionErrorCode::SampleLimitExceeded,
            "Requested num_samples (" + std::to_string(*req.num_samples) +
                ") exceeds max_samples_per_capture (" +
                std::to_string(cur_settings.max_samples_per_capture) + ")"));
      }
    }

    std::optional<detail::RequestIdCache::OwnerGuard> owner_guard;
    if (req.request_id.has_value()) {
      if (req.request_id->empty() ||
          req.request_id->size() > kMaxCaptureIdLength) {
        return reject_admission(
            make_acq_error(AcquisitionErrorCode::InvalidCaptureId,
                           "request_id must be between 1 and 128 characters"));
      }

      auto begin_res = request_id_cache->begin_or_attach(*req.request_id);
      if (auto* hit =
              std::get_if<detail::RequestIdCache::CachedHit>(&begin_res);
          hit != nullptr) {
        return CaptureSubmission{
            .future = make_ready_capture_future(
                CaptureResult(std::move(hit->summary))),
            .deduplicated = true,
        };
      }
      if (auto* attach =
              std::get_if<detail::RequestIdCache::AttachInFlight>(&begin_res);
          attach != nullptr) {
        return CaptureSubmission{
            .future = std::move(attach->future),
            .deduplicated = true,
        };
      }
      auto& owner = std::get<detail::RequestIdCache::OwnerStarted>(begin_res);
      owner_guard.emplace(std::move(owner.guard));
    }

    const std::size_t max_depth =
        std::max<std::size_t>(1U, options.max_queue_depth);
    std::shared_future<CaptureResult> owner_future;
    {
      std::scoped_lock lk(capture_queue_mutex);
      if (capture_worker_stopping) {
        auto err = make_acq_error(AcquisitionErrorCode::CaptureNotFound,
                                  "AcquisitionSystem is stopping");
        if (owner_guard.has_value()) {
          owner_guard->complete_failure(CaptureError::from_acquisition(err));
        }
        return std::unexpected(std::move(err));
      }
      if (capture_queue.size() >= max_depth) {
        auto err =
            make_acq_error(AcquisitionErrorCode::QueueFull,
                           "Acquisition capture execution queue is saturated");
        const CaptureError cap_err = CaptureError::from_acquisition(err);
        if (owner_guard.has_value()) {
          owner_guard->complete_failure(cap_err);
        }
        publish_capture_failed(req.request_id, cap_err, correlation_id);
        return std::unexpected(std::move(err));
      }

      CaptureJob job;
      job.req = req;
      job.settings_snapshot = cur_settings;
      job.correlation_id = correlation_id;
      job.owner_guard = std::move(owner_guard);
      owner_future = job.owner_promise.get_future().share();
      capture_queue.push_back(std::move(job));
    }

    capture_queue_cv.notify_one();
    return CaptureSubmission{
        .future = std::move(owner_future),
        .deduplicated = false,
    };
  }

  // -------------------------------------------------------------------------
  // Zero-copy 2-slab preview handoff & 1-slot drop-oldest decimation mailbox
  // -------------------------------------------------------------------------

  struct PendingPreviewFrame {
    SlabHandle slab;
    ws::systems::hardware::CapturedBlockMetadata hw_meta;
    std::uint64_t config_revision = 0;
    std::uint32_t bins = 1200;
    ws::CorrelationId correlation_id = ws::kNoCorrelationId;
  };

  [[nodiscard]] AcquisitionResult<SlabHandle> acquire_preview_slab_for_producer(
      bool allow_drop_mailbox) {
    auto slab_res = slab_pool->acquire_preview();
    if (slab_res.has_value()) {
      return slab_res;
    }

    if (allow_drop_mailbox) {
      SlabHandle dropped_slab;
      {
        std::scoped_lock lk(preview_mailbox_mutex);
        if (preview_mailbox_slot.has_value()) {
          dropped_slab = std::move(preview_mailbox_slot->slab);
          preview_mailbox_slot.reset();
          preview_dropped_count.fetch_add(1ULL, std::memory_order_acq_rel);
        }
      }
      dropped_slab.reset();

      slab_res = slab_pool->acquire_preview();
      if (slab_res.has_value()) {
        return slab_res;
      }
    }

    // Briefly wait for the decimator thread to finish its current slab if both
    // preview slabs were momentarily busy.
    for (int attempt = 0; attempt < 40; ++attempt) {
      {
        std::scoped_lock lk(preview_pump_mutex);
        if (preview_pump_stopping) {
          break;
        }
      }
      std::this_thread::sleep_for(std::chrono::milliseconds{5});
      slab_res = slab_pool->acquire_preview();
      if (slab_res.has_value()) {
        return slab_res;
      }
    }
    return slab_res;
  }

  void submit_preview_to_mailbox(PendingPreviewFrame frame) {
    SlabHandle dropped_slab;
    {
      std::scoped_lock lk(preview_mailbox_mutex);
      if (preview_decimator_stopping) {
        dropped_slab = std::move(frame.slab);
      } else {
        if (preview_mailbox_slot.has_value()) {
          dropped_slab = std::move(preview_mailbox_slot->slab);
          preview_dropped_count.fetch_add(1ULL, std::memory_order_acq_rel);
        }
        preview_mailbox_slot.emplace(std::move(frame));
      }
    }
    dropped_slab.reset();
    preview_mailbox_cv.notify_one();
  }

  struct HardwarePreviewResult {
    ws::systems::hardware::CapturedBlockMetadata metadata;
    std::uint64_t config_revision = 0;
  };

  [[nodiscard]] AcquisitionResult<HardwarePreviewResult>
  dispatch_hardware_preview_capture(
      std::optional<std::uint64_t> req_num_samples, const SlabHandle& slab,
      ws::CorrelationId correlation_id) const {
    std::uint64_t config_rev = 0;
    if (const auto status = query_hardware_status(correlation_id);
        status.has_value()) {
      config_rev = status->config_revision;
    }

    const std::size_t target_samples =
        req_num_samples.has_value()
            ? std::min<std::size_t>(static_cast<std::size_t>(*req_num_samples),
                                    slab.capacity_samples())
            : slab.capacity_samples();

    ws::systems::hardware::ExecutePreviewCapture hw_req{
        .target =
            detail::to_hardware_capture_buffer_target(slab, target_samples),
        .num_samples = req_num_samples,
        .timeout_ms = kDefaultPreviewTimeoutMs,
    };

    ws::CommandOptions opts;
    opts.correlation_id = correlation_id;
    opts.source = std::string(kSystemName);

    auto bus_res = bus.send_request<ws::systems::hardware::HardwareResult<
        ws::systems::hardware::CapturedBlockMetadata>>(
        hw_req, std::move(opts),
        std::chrono::milliseconds{kDefaultPreviewTimeoutMs +
                                  kHardwareBusTimeoutHeadroomMs});
    if (!bus_res.has_value()) {
      return std::unexpected(
          translate_bus_capture_error(bus_res.error()).error);
    }
    if (!bus_res->has_value()) {
      return std::unexpected(translate_hardware_error(bus_res->error()).error);
    }
    const auto& hw_meta = **bus_res;
    if (hw_meta.num_samples == 0U ||
        hw_meta.num_samples > slab.capacity_samples()) {
      return std::unexpected(make_acq_error(
          AcquisitionErrorCode::SampleLimitExceeded,
          "Preview returned invalid sample count for preview slab capacity"));
    }
    return HardwarePreviewResult{
        .metadata = hw_meta,
        .config_revision = config_rev,
    };
  }

  void preview_decimator_loop() {
    for (;;) {
      PendingPreviewFrame frame;
      {
        std::unique_lock lk(preview_mailbox_mutex);
        preview_mailbox_cv.wait(lk, [this]() {
          return preview_decimator_stopping || preview_mailbox_slot.has_value();
        });
        if (preview_decimator_stopping) {
          break;
        }
        if (!preview_mailbox_slot.has_value()) {
          continue;
        }
        frame = std::move(*preview_mailbox_slot);
        preview_mailbox_slot.reset();
      }

      invoke_preview_decimate_hook(owner_system);

      bool is_stopping = false;
      {
        std::scoped_lock lk(preview_mailbox_mutex);
        is_stopping = preview_decimator_stopping;
      }
      if (is_stopping) {
        frame.slab.reset();
        break;
      }

      const std::uint64_t seq =
          preview_sequence.fetch_add(1ULL, std::memory_order_acq_rel) + 1ULL;
      auto env_res = build_preview_envelope_from_slab(
          seq, frame.config_revision, frame.hw_meta, frame.slab, frame.bins);
      // Release preview slab immediately before bus publish so producer can
      // reuse it for 2-slab ping-pong.
      frame.slab.reset();

      if (env_res.has_value()) {
        publish_event(std::move(*env_res), frame.correlation_id);
      }
    }

    SlabHandle leftover;
    {
      std::scoped_lock lk(preview_mailbox_mutex);
      if (preview_mailbox_slot.has_value()) {
        leftover = std::move(preview_mailbox_slot->slab);
        preview_mailbox_slot.reset();
      }
    }
    leftover.reset();
  }

  void preview_pump_loop() {
    auto next_tick = std::chrono::steady_clock::now();
    bool tick_initialized = false;

    for (;;) {
      std::uint32_t fps = kDefaultPreviewFps;
      std::uint32_t bins = 1200;
      std::optional<std::uint64_t> num_samples;
      {
        std::unique_lock lk(preview_pump_mutex);
        if (!preview_stream_active && !preview_pump_stopping) {
          tick_initialized = false;
          preview_pump_cv.wait(lk, [this]() {
            return preview_pump_stopping || preview_stream_active;
          });
        }
        if (preview_pump_stopping) {
          break;
        }
        if (!preview_stream_active) {
          continue;
        }
        fps = std::clamp(preview_stream_fps, kMinPreviewFps, kMaxPreviewFps);
        bins = preview_stream_bins;
        num_samples = preview_stream_num_samples;

        const auto period = std::chrono::microseconds(1'000'000ULL / fps);
        const auto now = std::chrono::steady_clock::now();
        if (!tick_initialized || now >= next_tick) {
          next_tick = now + period;
          tick_initialized = true;
        } else {
          preview_pump_cv.wait_until(lk, next_tick, [this]() {
            return preview_pump_stopping || !preview_stream_active;
          });
          if (preview_pump_stopping) {
            break;
          }
          if (!preview_stream_active) {
            continue;
          }
          next_tick = std::chrono::steady_clock::now() + period;
        }
      }

      auto slab_res = acquire_preview_slab_for_producer(true);
      if (!slab_res.has_value()) {
        continue;
      }
      SlabHandle slab = std::move(*slab_res);

      auto hw_res = dispatch_hardware_preview_capture(num_samples, slab,
                                                      ws::kNoCorrelationId);
      if (!hw_res.has_value()) {
        slab.reset();
        continue;
      }

      submit_preview_to_mailbox(PendingPreviewFrame{
          .slab = std::move(slab),
          .hw_meta = hw_res->metadata,
          .config_revision = hw_res->config_revision,
          .bins = bins,
          .correlation_id = ws::kNoCorrelationId,
      });
    }

    {
      std::scoped_lock lk(preview_pump_mutex);
      preview_pump_exited = true;
    }
    preview_pump_cv.notify_all();
  }

  [[nodiscard]] AcquisitionResult<PreviewEnvelopeReady>
  handle_capture_preview_frame(const CapturePreviewFrame& req,
                               ws::CorrelationId correlation_id) {
    AcquisitionSystemSettings cur_settings;
    {
      std::scoped_lock lk(state_mutex);
      if (!started || stopping || !slab_pool) {
        return std::unexpected(
            make_acq_error(AcquisitionErrorCode::CaptureNotFound,
                           "AcquisitionSystem is not running"));
      }
      cur_settings = settings;
    }

    const std::uint32_t bins =
        req.bins.value_or(cur_settings.default_envelope_bins);
    if (bins == 0U || bins > kMaxEnvelopeBins) {
      return std::unexpected(make_acq_error(
          AcquisitionErrorCode::InvalidViewport,
          "bins must be in [1, " + std::to_string(kMaxEnvelopeBins) + "]"));
    }
    if (req.num_samples.has_value()) {
      if (*req.num_samples == 0U) {
        return std::unexpected(make_acq_error(
            AcquisitionErrorCode::InvalidViewport, "num_samples must be >= 1"));
      }
      if (*req.num_samples > cur_settings.max_samples_per_capture) {
        return std::unexpected(make_acq_error(
            AcquisitionErrorCode::SampleLimitExceeded,
            "Preview num_samples exceeds max_samples_per_capture"));
      }
    }

    auto slab_res = acquire_preview_slab_for_producer(true);
    if (!slab_res.has_value()) {
      return std::unexpected(std::move(slab_res.error()));
    }
    SlabHandle slab = std::move(*slab_res);

    auto hw_res = dispatch_hardware_preview_capture(req.num_samples, slab,
                                                    correlation_id);
    if (!hw_res.has_value()) {
      slab.reset();
      return std::unexpected(std::move(hw_res.error()));
    }

    const std::uint64_t seq =
        preview_sequence.fetch_add(1ULL, std::memory_order_acq_rel) + 1ULL;
    auto env_res = build_preview_envelope_from_slab(
        seq, hw_res->config_revision, hw_res->metadata, slab, bins);
    slab.reset();
    if (!env_res.has_value()) {
      return std::unexpected(std::move(env_res.error()));
    }

    publish_event(*env_res, correlation_id);
    return *env_res;
  }

  [[nodiscard]] AcquisitionResult<void> handle_start_preview_stream(
      const StartPreviewStream& req) {
    AcquisitionSystemSettings cur_settings;
    {
      std::scoped_lock lk(state_mutex);
      if (!started || stopping || !slab_pool) {
        return std::unexpected(
            make_acq_error(AcquisitionErrorCode::CaptureNotFound,
                           "AcquisitionSystem is not running"));
      }
      cur_settings = settings;
    }

    const std::uint32_t fps = req.target_fps.value_or(kDefaultPreviewFps);
    if (fps < kMinPreviewFps || fps > kMaxPreviewFps) {
      return std::unexpected(
          make_acq_error(AcquisitionErrorCode::InvalidViewport,
                         "Preview target_fps must be between 1 and 60"));
    }
    const std::uint32_t bins =
        req.bins.value_or(cur_settings.default_envelope_bins);
    if (bins == 0U || bins > kMaxEnvelopeBins) {
      return std::unexpected(make_acq_error(
          AcquisitionErrorCode::InvalidViewport,
          "bins must be in [1, " + std::to_string(kMaxEnvelopeBins) + "]"));
    }
    if (req.num_samples.has_value()) {
      if (*req.num_samples == 0U) {
        return std::unexpected(make_acq_error(
            AcquisitionErrorCode::InvalidViewport, "num_samples must be >= 1"));
      }
      if (*req.num_samples > cur_settings.max_samples_per_capture) {
        return std::unexpected(make_acq_error(
            AcquisitionErrorCode::SampleLimitExceeded,
            "Preview num_samples exceeds max_samples_per_capture"));
      }
    }

    {
      std::scoped_lock lk(preview_pump_mutex);
      preview_stream_fps = fps;
      preview_stream_bins = bins;
      preview_stream_num_samples = req.num_samples;
      preview_stream_active = true;
    }
    preview_pump_cv.notify_one();
    return {};
  }

  [[nodiscard]] AcquisitionResult<void> handle_stop_preview_stream(
      const StopPreviewStream& /*req*/) {
    {
      std::scoped_lock lk(preview_pump_mutex);
      preview_stream_active = false;
    }
    preview_pump_cv.notify_one();
    return {};
  }

  [[nodiscard]] AcquisitionResult<EnvelopePayload> handle_get_capture_envelope(
      const GetCaptureEnvelope& req) {
    if (!is_valid_capture_id(req.capture_id)) {
      return std::unexpected(
          make_acq_error(AcquisitionErrorCode::InvalidCaptureId,
                         "Invalid capture_id '" + req.capture_id + "'"));
    }

    std::uint32_t default_bins = 1200;
    {
      std::scoped_lock lk(state_mutex);
      if (!started || stopping || !capture_store) {
        return std::unexpected(
            make_acq_error(AcquisitionErrorCode::CaptureNotFound,
                           "AcquisitionSystem is not running"));
      }
      default_bins = settings.default_envelope_bins;
    }

    const std::uint32_t bins = req.bins.value_or(default_bins);
    if (bins == 0U || bins > kMaxEnvelopeBins) {
      return std::unexpected(make_acq_error(
          AcquisitionErrorCode::InvalidViewport,
          "bins must be in [1, " + std::to_string(kMaxEnvelopeBins) + "]"));
    }
    if (req.t_start_ns.has_value() && req.t_end_ns.has_value() &&
        *req.t_start_ns >= *req.t_end_ns) {
      return std::unexpected(
          make_acq_error(AcquisitionErrorCode::InvalidViewport,
                         "Viewport requires t_start_ns < t_end_ns"));
    }

    auto view_res = capture_store->get_capture_view(req.capture_id);
    if (!view_res.has_value()) {
      return std::unexpected(std::move(view_res.error()));
    }

    auto dec_res = decimate_viewport_from_view(
        *view_res, req.t_start_ns, req.t_end_ns, bins, req.channels);
    if (!dec_res.has_value()) {
      return std::unexpected(std::move(dec_res.error()));
    }
    return std::move(dec_res->slice.envelope);
  }

  [[nodiscard]] AcquisitionResult<SliceResult> handle_get_capture_slice(
      const GetCaptureSlice& req, ws::CorrelationId correlation_id) {
    const SliceRequest& slice_req = req.request;
    if (!is_valid_capture_id(slice_req.capture_id)) {
      return std::unexpected(
          make_acq_error(AcquisitionErrorCode::InvalidCaptureId,
                         "Invalid capture_id '" + slice_req.capture_id + "'"));
    }

    std::uint32_t default_bins = 1200;
    {
      std::scoped_lock lk(state_mutex);
      if (!started || stopping || !capture_store) {
        return std::unexpected(
            make_acq_error(AcquisitionErrorCode::CaptureNotFound,
                           "AcquisitionSystem is not running"));
      }
      default_bins = settings.default_envelope_bins;
    }

    const std::uint32_t bins = slice_req.bins.value_or(default_bins);
    if (bins == 0U || bins > kMaxEnvelopeBins) {
      return std::unexpected(make_acq_error(
          AcquisitionErrorCode::InvalidViewport,
          "bins must be in [1, " + std::to_string(kMaxEnvelopeBins) + "]"));
    }
    if (slice_req.t_start_ns.has_value() && slice_req.t_end_ns.has_value() &&
        *slice_req.t_start_ns >= *slice_req.t_end_ns) {
      return std::unexpected(
          make_acq_error(AcquisitionErrorCode::InvalidViewport,
                         "Viewport requires t_start_ns < t_end_ns"));
    }

    auto view_res = capture_store->get_capture_view(slice_req.capture_id);
    if (!view_res.has_value()) {
      return std::unexpected(std::move(view_res.error()));
    }

    auto dec_res = decimate_viewport_from_view(*view_res, slice_req.t_start_ns,
                                               slice_req.t_end_ns, bins,
                                               slice_req.channels);
    if (!dec_res.has_value()) {
      return std::unexpected(std::move(dec_res.error()));
    }

    if (slice_req.is_agent_inspection) {
      publish_event(
          AgentInspectionRecorded{
              .inspection =
                  AgentInspectionEvent{
                      .capture_id = slice_req.capture_id,
                      .t_start_ns = dec_res->slice.envelope.t_start_ns,
                      .t_end_ns = dec_res->slice.envelope.t_end_ns,
                      .channels = std::move(dec_res->channel_names),
                      .bins = dec_res->slice.envelope.bin_count,
                      .source_tool = slice_req.source_tool,
                      .summary = std::nullopt,
                  },
          },
          correlation_id);
    }

    return std::move(dec_res->slice);
  }

  [[nodiscard]] AcquisitionResult<CaptureListResult> handle_list_captures()
      const {
    {
      std::scoped_lock lk(state_mutex);
      if (!started || stopping || !capture_store) {
        return std::unexpected(
            make_acq_error(AcquisitionErrorCode::CaptureNotFound,
                           "AcquisitionSystem is not running"));
      }
    }
    return capture_store->list_captures();
  }

  [[nodiscard]] AcquisitionResult<CaptureSummary> handle_get_capture_metadata(
      const GetCaptureMetadata& req) const {
    {
      std::scoped_lock lk(state_mutex);
      if (!started || stopping || !capture_store) {
        return std::unexpected(
            make_acq_error(AcquisitionErrorCode::CaptureNotFound,
                           "AcquisitionSystem is not running"));
      }
    }
    return capture_store->get_metadata(req.capture_id);
  }

  [[nodiscard]] AcquisitionResult<RawCaptureStreamInfo>
  handle_open_capture_raw_stream(const OpenCaptureRawStream& req) const {
    {
      std::scoped_lock lk(state_mutex);
      if (!started || stopping || !capture_store) {
        return std::unexpected(
            make_acq_error(AcquisitionErrorCode::CaptureNotFound,
                           "AcquisitionSystem is not running"));
      }
    }
    return capture_store->open_raw_stream(req.capture_id, req.part);
  }

  [[nodiscard]] AcquisitionResult<CaptureViewRef> handle_get_capture_view(
      const GetCaptureView& req) const {
    {
      std::scoped_lock lk(state_mutex);
      if (!started || stopping || !capture_store) {
        return std::unexpected(
            make_acq_error(AcquisitionErrorCode::CaptureNotFound,
                           "AcquisitionSystem is not running"));
      }
    }
    return capture_store->get_capture_view(req.capture_id);
  }

  [[nodiscard]] AcquisitionLimits handle_get_acquisition_limits() const {
    std::scoped_lock lk(state_mutex);
    return AcquisitionLimits{
        .max_samples_per_capture = settings.max_samples_per_capture,
        .preview_slab_count = settings.preview_slab_count,
        .capture_ring_slabs = settings.capture_ring_slabs,
        .default_envelope_bins = settings.default_envelope_bins,
        .persist_captures = settings.persist_captures,
    };
  }

  void handle_config_changed(const ws::systems::config::ConfigChanged& ev) {
    if (ev.target != ws::systems::config::ConfigTarget::System ||
        ev.system != kSystemName) {
      return;
    }

    AcquisitionSystemSettings next;
    bool changed = false;
    std::optional<HotConfigRejection> rejection;

    {
      std::scoped_lock lk(state_mutex);
      next = settings;
      for (const auto& diff : ev.diffs) {
        rejection = apply_hot_config_diff_item(diff, next, changed);
        if (rejection.has_value()) {
          break;
        }
      }
      if (!rejection.has_value() && changed) {
        settings = next;
      }
    }

    if (rejection.has_value()) {
      publish_event(ws::systems::config::ConfigRejected{
          .target = ws::systems::config::ConfigTarget::System,
          .system = std::string(kSystemName),
          .field_path = std::move(rejection->field_path),
          .reason = std::move(rejection->reason),
      });
      return;
    }

    if (!changed) {
      return;
    }

    if (capture_store) {
      capture_store->set_persist_captures(next.persist_captures);
    }
    if (request_id_cache) {
      request_id_cache->set_ttl_s(next.request_id_ttl_s);
    }
  }

  void unsubscribe_all_handles() {
    for (auto& h : bus_handles) {
      h.unsubscribe();
    }
    bus_handles.clear();
  }

  auto register_bus_handlers(const std::shared_ptr<ws::Endpoint>& ctrl_ep,
                             const std::shared_ptr<ws::Endpoint>& wrk_ep,
                             const std::shared_ptr<ws::Endpoint>& prv_ep,
                             std::vector<ws::RegistrationHandle>& out_handles)
      -> std::expected<void, ws::systems::SystemError> {
    auto add = [&](ws::BusResult<ws::RegistrationHandle> reg)
        -> std::expected<void, ws::systems::SystemError> {
      if (!reg.has_value()) {
        return ws::unexpected_error(ws::systems::SystemErrorCode::StartFailed,
                                    ws::format_bus_error(reg.error()),
                                    "AcquisitionSystem::start");
      }
      out_handles.push_back(std::move(*reg));
      return {};
    };

    if (auto r = add(bus.register_request_handler<GetCaptureEnvelope>(
            ctrl_ep,
            [this](const GetCaptureEnvelope& req)
                -> AcquisitionResult<EnvelopePayload> {
              return handle_get_capture_envelope(req);
            }));
        !r.has_value()) {
      return r;
    }
    if (auto r = add(bus.register_request_handler<GetCaptureSlice>(
            ctrl_ep,
            [this](const GetCaptureSlice& req,
                   ws::CorrelationId corr) -> AcquisitionResult<SliceResult> {
              return handle_get_capture_slice(req, corr);
            }));
        !r.has_value()) {
      return r;
    }
    if (auto r = add(bus.register_request_handler<ListCaptures>(
            ctrl_ep,
            [this](
                const ListCaptures&) -> AcquisitionResult<CaptureListResult> {
              return handle_list_captures();
            }));
        !r.has_value()) {
      return r;
    }
    if (auto r = add(bus.register_request_handler<GetCaptureMetadata>(
            ctrl_ep,
            [this](const GetCaptureMetadata& req)
                -> AcquisitionResult<CaptureSummary> {
              return handle_get_capture_metadata(req);
            }));
        !r.has_value()) {
      return r;
    }
    if (auto r = add(bus.register_request_handler<OpenCaptureRawStream>(
            ctrl_ep,
            [this](const OpenCaptureRawStream& req)
                -> AcquisitionResult<RawCaptureStreamInfo> {
              return handle_open_capture_raw_stream(req);
            }));
        !r.has_value()) {
      return r;
    }
    if (auto r = add(bus.register_request_handler<GetCaptureView>(
            ctrl_ep,
            [this](const GetCaptureView& req)
                -> AcquisitionResult<CaptureViewRef> {
              return handle_get_capture_view(req);
            }));
        !r.has_value()) {
      return r;
    }
    if (auto r = add(bus.register_request_handler<GetAcquisitionLimits>(
            ctrl_ep,
            [this](const GetAcquisitionLimits&) -> AcquisitionLimits {
              return handle_get_acquisition_limits();
            }));
        !r.has_value()) {
      return r;
    }
    if (auto r = add(bus.register_request_handler<StartPreviewStream>(
            ctrl_ep,
            [this](const StartPreviewStream& req) -> AcquisitionResult<void> {
              return handle_start_preview_stream(req);
            }));
        !r.has_value()) {
      return r;
    }
    if (auto r = add(bus.register_request_handler<StopPreviewStream>(
            ctrl_ep,
            [this](const StopPreviewStream& req) -> AcquisitionResult<void> {
              return handle_stop_preview_stream(req);
            }));
        !r.has_value()) {
      return r;
    }
    if (auto r = add(bus.subscribe<ws::systems::config::ConfigChanged>(
            ctrl_ep,
            [this](const ws::systems::config::ConfigChanged& ev) {
              handle_config_changed(ev);
            }));
        !r.has_value()) {
      return r;
    }
    if (auto r = add(bus.register_request_handler<RequestCapture>(
            wrk_ep,
            [this](const RequestCapture& req, ws::CorrelationId corr)
                -> AcquisitionResult<CaptureSubmission> {
              return handle_request_capture(req, corr);
            }));
        !r.has_value()) {
      return r;
    }
    if (auto r = add(bus.register_request_handler<CapturePreviewFrame>(
            prv_ep,
            [this](const CapturePreviewFrame& req, ws::CorrelationId corr)
                -> AcquisitionResult<PreviewEnvelopeReady> {
              return handle_capture_preview_frame(req, corr);
            }));
        !r.has_value()) {
      return r;
    }

    return {};
  }

  void start_internal_workers() {
    {
      std::scoped_lock lk(capture_queue_mutex);
      capture_worker_stopping = false;
      capture_worker_exited = false;
      capture_queue.clear();
    }
    {
      std::scoped_lock lk(preview_mailbox_mutex);
      preview_decimator_stopping = false;
      preview_mailbox_slot.reset();
    }
    {
      std::scoped_lock lk(preview_pump_mutex);
      preview_pump_stopping = false;
      preview_pump_exited = false;
      preview_stream_active = false;
    }
    preview_dropped_count.store(0ULL, std::memory_order_release);

    capture_worker_thread = std::jthread([this]() { capture_worker_loop(); });
    preview_decimator_thread =
        std::jthread([this]() { preview_decimator_loop(); });
    preview_pump_thread = std::jthread([this]() { preview_pump_loop(); });
  }

  void stop_internal_workers() {
    // 1. Signal capture & preview pump workers to stop and drain any pending
    //    queued captures cleanly before waiting on in-flight hardware work.
    std::deque<CaptureJob> cancelled_jobs;
    {
      std::scoped_lock lk(capture_queue_mutex);
      capture_worker_stopping = true;
      cancelled_jobs.swap(capture_queue);
    }
    capture_queue_cv.notify_all();

    {
      std::scoped_lock lk(preview_pump_mutex);
      preview_pump_stopping = true;
      preview_stream_active = false;
    }
    preview_pump_cv.notify_all();

    const CaptureError stop_err{
        .error = make_acq_error(
            AcquisitionErrorCode::CaptureNotFound,
            "AcquisitionSystem stopping while request was queued"),
        .upstream_domain = std::string("hardware"),
        .upstream_code = std::string("CaptureAborted"),
    };
    for (auto& pending : cancelled_jobs) {
      fail_capture_job(pending, stop_err);
    }

    // 2. Abort any active hardware capture / preview capture so reverse-order
    //    shutdown (AcquisitionSystem -> HardwareSystem) completes in < 1 s.
    //    Re-issue AbortCapture briefly while either worker is still exiting to
    //    close the narrow race where ExecuteBlockCapture arms right after the
    //    first AbortCapture command was handled.
    send_hardware_abort_capture("acquisition stopping");
    for (;;) {
      bool cap_done = true;
      bool prv_done = true;
      {
        std::unique_lock lk(capture_queue_mutex);
        cap_done = !capture_worker_thread.joinable() || capture_worker_exited;
        if (!cap_done) {
          cap_done = capture_queue_cv.wait_for(
              lk, kStopAbortRetryInterval,
              [this]() { return capture_worker_exited; });
        }
      }
      {
        std::unique_lock lk(preview_pump_mutex);
        prv_done = !preview_pump_thread.joinable() || preview_pump_exited;
        if (!prv_done) {
          prv_done = preview_pump_cv.wait_for(
              lk, kStopAbortRetryInterval,
              [this]() { return preview_pump_exited; });
        }
      }
      if (cap_done && prv_done) {
        break;
      }
      send_hardware_abort_capture("acquisition stopping");
    }

    if (preview_pump_thread.joinable()) {
      preview_pump_thread.join();
    }
    if (capture_worker_thread.joinable()) {
      capture_worker_thread.join();
    }

    // 3. Stop the preview decimator thread and drop any undecimated preview
    //    slab strictly outside locks.
    SlabHandle leftover_preview;
    {
      std::scoped_lock lk(preview_mailbox_mutex);
      preview_decimator_stopping = true;
      if (preview_mailbox_slot.has_value()) {
        leftover_preview = std::move(preview_mailbox_slot->slab);
        preview_mailbox_slot.reset();
      }
    }
    leftover_preview.reset();
    preview_mailbox_cv.notify_all();
    if (preview_decimator_thread.joinable()) {
      preview_decimator_thread.join();
    }
  }

  auto stop_impl() -> std::expected<void, ws::systems::SystemError> {
    std::shared_ptr<ws::Endpoint> ctrl_ep;
    std::shared_ptr<ws::Endpoint> wrk_ep;
    std::shared_ptr<ws::Endpoint> prv_ep;
    {
      std::scoped_lock lk(state_mutex);
      if (!started) {
        health = ws::systems::HealthStatus{
            .state = ws::systems::Health::Stopped,
            .detail = std::nullopt,
        };
        return {};
      }
      stopping = true;
      ctrl_ep = control_endpoint;
      wrk_ep = work_endpoint;
      prv_ep = preview_endpoint;
    }

    unsubscribe_all_handles();

    // Stop internal capture/preview workers and abort any active hardware
    // capture FIRST so SlabHandles are safely released before SlabPool
    // destruction and stop() completes in < 1 s.
    stop_internal_workers();

    if (request_id_cache) {
      request_id_cache->cancel_all(CaptureError{
          .error = make_acq_error(
              AcquisitionErrorCode::CaptureNotFound,
              "AcquisitionSystem stopping while request was in flight"),
          .upstream_domain = std::string("hardware"),
          .upstream_code = std::string("CaptureAborted"),
      });
    }

    std::optional<ws::BusError> drain_error;
    if (prv_ep) {
      if (auto res = prv_ep->stop_and_drain(); !res.has_value()) {
        drain_error = res.error();
      }
    }
    if (wrk_ep) {
      if (auto res = wrk_ep->stop_and_drain();
          !res.has_value() && !drain_error.has_value()) {
        drain_error = res.error();
      }
    }
    if (ctrl_ep) {
      if (auto res = ctrl_ep->stop_and_drain();
          !res.has_value() && !drain_error.has_value()) {
        drain_error = res.error();
      }
    }

    if (capture_store) {
      capture_store->stop();
      capture_store->release_ram_slabs();
    }

    {
      std::scoped_lock lk(state_mutex);
      control_endpoint.reset();
      work_endpoint.reset();
      preview_endpoint.reset();
      started = false;
      stopping = false;
      if (drain_error.has_value()) {
        health = ws::systems::HealthStatus{
            .state = ws::systems::Health::Failed,
            .detail = ws::format_bus_error(*drain_error),
        };
      } else {
        health = ws::systems::HealthStatus{
            .state = ws::systems::Health::Stopped,
            .detail = "stopped",
        };
      }
    }

    if (drain_error.has_value()) {
      return ws::unexpected_error(ws::systems::SystemErrorCode::StopFailed,
                                  ws::format_bus_error(*drain_error),
                                  "AcquisitionSystem::stop");
    }
    return {};
  }

  const AcquisitionSystem* owner_system = nullptr;
  ws::Bus& bus;
  AcquisitionSystemOptions options;
  ws::ConfigSchema schema;

  mutable std::mutex state_mutex;
  bool initialized = false;
  bool started = false;
  bool stopping = false;
  ws::systems::HealthStatus health{
      .state = ws::systems::Health::Stopped,
      .detail = std::nullopt,
  };

  AcquisitionSystemSettings settings;
  std::filesystem::path resolved_data_dir;
  std::atomic<std::uint64_t> capture_sequence{0};
  std::atomic<std::uint64_t> preview_sequence{0};
  std::atomic<std::uint64_t> preview_dropped_count{0};

  // Destruction order invariant:
  // slab_pool MUST be declared before capture_store and worker threads so all
  // SlabHandles are released BEFORE ~SlabPool() runs.
  std::unique_ptr<detail::SlabPool> slab_pool;
  std::unique_ptr<detail::CaptureStore> capture_store;
  std::unique_ptr<detail::RequestIdCache> request_id_cache;

  // Bounded asynchronous capture execution queue (decouples acquisition.work
  // admission from blocking hardware waits).
  std::mutex capture_queue_mutex;
  std::condition_variable capture_queue_cv;
  std::deque<CaptureJob> capture_queue;
  bool capture_worker_stopping = false;
  bool capture_worker_exited = true;
  std::jthread capture_worker_thread;

  // 1-slot drop-oldest preview decimation mailbox.
  std::mutex preview_mailbox_mutex;
  std::condition_variable preview_mailbox_cv;
  std::optional<PendingPreviewFrame> preview_mailbox_slot;
  bool preview_decimator_stopping = false;
  std::jthread preview_decimator_thread;

  // Continuous preview cadence pump (ping-ponging strictly across preview
  // slabs from SlabPool::acquire_preview()).
  std::mutex preview_pump_mutex;
  std::condition_variable preview_pump_cv;
  bool preview_pump_stopping = false;
  bool preview_pump_exited = true;
  bool preview_stream_active = false;
  std::uint32_t preview_stream_fps = kDefaultPreviewFps;
  std::uint32_t preview_stream_bins = 1200;
  std::optional<std::uint64_t> preview_stream_num_samples = std::nullopt;
  std::jthread preview_pump_thread;

  std::shared_ptr<ws::Endpoint> control_endpoint;
  std::shared_ptr<ws::Endpoint> work_endpoint;
  std::shared_ptr<ws::Endpoint> preview_endpoint;
  std::vector<ws::RegistrationHandle> bus_handles;
};

namespace detail {

void set_preview_decimate_hook(const AcquisitionSystem& system,
                               std::function<void()> hook) {
  auto& reg = preview_hook_registry();
  std::scoped_lock lk(reg.mutex);
  if (hook) {
    reg.hooks[&system] = std::move(hook);
  } else {
    reg.hooks.erase(&system);
  }
  reg.active_count.store(reg.hooks.size(), std::memory_order_release);
}

void clear_preview_decimate_hook(const AcquisitionSystem& system) noexcept {
  auto& reg = preview_hook_registry();
  std::scoped_lock lk(reg.mutex);
  reg.hooks.erase(&system);
  reg.active_count.store(reg.hooks.size(), std::memory_order_release);
}

}  // namespace detail

AcquisitionSystem::AcquisitionSystem(ws::Bus& bus)
    : AcquisitionSystem(bus, AcquisitionSystemOptions{}) {}

AcquisitionSystem::AcquisitionSystem(ws::Bus& bus,
                                     AcquisitionSystemOptions options)
    : impl_(std::make_unique<Impl>(this, bus, std::move(options))) {}

AcquisitionSystem::~AcquisitionSystem() = default;

auto AcquisitionSystem::initialize(std::filesystem::path const& config_path,
                                   std::string_view user_overrides_json)
    -> std::expected<void, ws::systems::SystemError> {
  std::optional<ws::systems::config::ConfigRejected> rejected_event;
  std::optional<ws::systems::SystemError> init_error;

  {
    std::scoped_lock lk(impl_->state_mutex);
    if (impl_->started) {
      return ws::unexpected_error(
          ws::systems::SystemErrorCode::InvalidState,
          "Cannot initialize AcquisitionSystem while running",
          "AcquisitionSystem::initialize");
    }

    auto fail_init = [&](std::string field_path, std::string msg) {
      impl_->health = ws::systems::HealthStatus{
          .state = ws::systems::Health::Failed,
          .detail = msg,
      };
      rejected_event = ws::systems::config::ConfigRejected{
          .target = ws::systems::config::ConfigTarget::System,
          .system = std::string(kSystemName),
          .field_path = std::move(field_path),
          .reason = msg,
      };
      init_error =
          ws::make_error(ws::systems::SystemErrorCode::InitFailed,
                         std::move(msg), "AcquisitionSystem::initialize");
    };

    auto init_body = [&]() {
      if (config_path.empty()) {
        fail_init(std::string(kSystemName), "config_path must not be empty");
        return;
      }

      auto loaded = load_merged_acquisition_config(
          impl_->schema, config_path, impl_->options.tier1_overrides_json,
          user_overrides_json);
      if (!loaded.has_value()) {
        fail_init(extract_error_field_path(kSystemName, loaded.error()),
                  ws::format_config_error(loaded.error()));
        return;
      }

      const AcquisitionSystemSettings next_settings = extract_settings(*loaded);
      const std::filesystem::path resolved_dir =
          resolve_data_dir(config_path, next_settings.data_dir);

      auto new_pool_res = detail::SlabPool::create(detail::SlabPoolConfig{
          .max_samples_per_capture =
              static_cast<std::size_t>(next_settings.max_samples_per_capture),
          .preview_slab_count = next_settings.preview_slab_count,
          .capture_ring_slabs = next_settings.capture_ring_slabs,
      });
      if (!new_pool_res.has_value()) {
        fail_init("acquisition.max_samples_per_capture",
                  format_acquisition_error(new_pool_res.error()));
        return;
      }

      auto new_cache =
          std::make_unique<detail::RequestIdCache>(detail::RequestIdCacheConfig{
              .max_entries = next_settings.request_id_cache_size,
              .ttl_s = next_settings.request_id_ttl_s,
              .clock_now = impl_->options.clock_now,
          });

      auto persist_cb = [impl = impl_.get()](
                            const CaptureId& cap_id, bool success,
                            std::uint64_t bytes_written,
                            std::optional<AcquisitionError> err) {
        impl->handle_persist_completed(cap_id, success, bytes_written,
                                       std::move(err));
      };
      auto new_store = std::make_unique<detail::CaptureStore>(
          detail::CaptureStoreConfig{
              .data_dir = resolved_dir,
              .max_ram_entries = next_settings.capture_ring_slabs,
              .persist_captures = next_settings.persist_captures,
              .scan_existing_on_start = true,
          },
          std::move(persist_cb));

      // Release prior CaptureStore before replacing SlabPool to preserve the
      // slab-lifetime invariant across re-initialization.
      impl_->capture_store.reset();
      impl_->request_id_cache.reset();
      impl_->slab_pool = std::move(*new_pool_res);
      impl_->capture_store = std::move(new_store);
      impl_->request_id_cache = std::move(new_cache);
      impl_->settings = next_settings;
      impl_->resolved_data_dir = resolved_dir;
      impl_->initialized = true;
      impl_->health = ws::systems::HealthStatus{
          .state = ws::systems::Health::Stopped,
          .detail = "initialized",
      };
    };

    init_body();
  }

  if (rejected_event.has_value()) {
    impl_->publish_event(std::move(*rejected_event));
  }
  if (init_error.has_value()) {
    return std::unexpected(std::move(*init_error));
  }
  return {};
}

auto AcquisitionSystem::start()
    -> std::expected<void, ws::systems::SystemError> {
  {
    std::scoped_lock lk(impl_->state_mutex);
    if (!impl_->initialized || !impl_->slab_pool || !impl_->capture_store ||
        !impl_->request_id_cache) {
      return ws::unexpected_error(
          ws::systems::SystemErrorCode::InvalidState,
          "AcquisitionSystem must be initialized before start",
          "AcquisitionSystem::start");
    }
    if (impl_->started) {
      return ws::unexpected_error(ws::systems::SystemErrorCode::InvalidState,
                                  "AcquisitionSystem is already running",
                                  "AcquisitionSystem::start");
    }
  }

  auto ctrl_ep_res = impl_->bus.create_endpoint(ws::EndpointConfig{
      .name = "acquisition.control",
      .queue_capacity = kControlEndpointCapacity,
      .overflow_policy = ws::OverflowPolicy::DropOldest,
  });
  if (!ctrl_ep_res.has_value()) {
    std::scoped_lock lk(impl_->state_mutex);
    impl_->health = ws::systems::HealthStatus{
        .state = ws::systems::Health::Failed,
        .detail = ws::format_bus_error(ctrl_ep_res.error()),
    };
    return ws::unexpected_error(ws::systems::SystemErrorCode::StartFailed,
                                ws::format_bus_error(ctrl_ep_res.error()),
                                "AcquisitionSystem::start");
  }

  const std::size_t work_capacity =
      std::max<std::size_t>(16U, impl_->options.max_queue_depth);
  auto wrk_ep_res = impl_->bus.create_endpoint(ws::EndpointConfig{
      .name = "acquisition.work",
      .queue_capacity = work_capacity,
      .overflow_policy = ws::OverflowPolicy::Reject,
  });
  if (!wrk_ep_res.has_value()) {
    discard_stop_drain(*ctrl_ep_res);
    std::scoped_lock lk(impl_->state_mutex);
    impl_->health = ws::systems::HealthStatus{
        .state = ws::systems::Health::Failed,
        .detail = ws::format_bus_error(wrk_ep_res.error()),
    };
    return ws::unexpected_error(ws::systems::SystemErrorCode::StartFailed,
                                ws::format_bus_error(wrk_ep_res.error()),
                                "AcquisitionSystem::start");
  }

  auto prv_ep_res = impl_->bus.create_endpoint(ws::EndpointConfig{
      .name = "acquisition.preview",
      .queue_capacity = kPreviewEndpointCapacity,
      .overflow_policy = ws::OverflowPolicy::Reject,
  });
  if (!prv_ep_res.has_value()) {
    discard_stop_drain(*wrk_ep_res);
    discard_stop_drain(*ctrl_ep_res);
    std::scoped_lock lk(impl_->state_mutex);
    impl_->health = ws::systems::HealthStatus{
        .state = ws::systems::Health::Failed,
        .detail = ws::format_bus_error(prv_ep_res.error()),
    };
    return ws::unexpected_error(ws::systems::SystemErrorCode::StartFailed,
                                ws::format_bus_error(prv_ep_res.error()),
                                "AcquisitionSystem::start");
  }

  auto ctrl_ep = std::move(*ctrl_ep_res);
  auto wrk_ep = std::move(*wrk_ep_res);
  auto prv_ep = std::move(*prv_ep_res);
  std::vector<ws::RegistrationHandle> handles;
  auto reg_res = impl_->register_bus_handlers(ctrl_ep, wrk_ep, prv_ep, handles);
  if (!reg_res.has_value()) {
    for (auto& h : handles) {
      h.unsubscribe();
    }
    discard_stop_drain(prv_ep);
    discard_stop_drain(wrk_ep);
    discard_stop_drain(ctrl_ep);
    std::scoped_lock lk(impl_->state_mutex);
    impl_->health = ws::systems::HealthStatus{
        .state = ws::systems::Health::Failed,
        .detail = reg_res.error().message.value_or("Bus registration failed"),
    };
    return reg_res;
  }

  impl_->start_internal_workers();

  {
    std::scoped_lock lk(impl_->state_mutex);
    impl_->control_endpoint = ctrl_ep;
    impl_->work_endpoint = wrk_ep;
    impl_->preview_endpoint = prv_ep;
    impl_->bus_handles = std::move(handles);
    impl_->started = true;
    impl_->stopping = false;
    impl_->health = ws::systems::HealthStatus{
        .state = ws::systems::Health::Healthy,
        .detail = std::nullopt,
    };
  }

  auto rollback_start = [&](const ws::BusError& err) {
    impl_->unsubscribe_all_handles();
    impl_->stop_internal_workers();
    discard_stop_drain(prv_ep);
    discard_stop_drain(wrk_ep);
    discard_stop_drain(ctrl_ep);
    std::scoped_lock lk(impl_->state_mutex);
    impl_->control_endpoint.reset();
    impl_->work_endpoint.reset();
    impl_->preview_endpoint.reset();
    impl_->started = false;
    impl_->health = ws::systems::HealthStatus{
        .state = ws::systems::Health::Failed,
        .detail = ws::format_bus_error(err),
    };
    return ws::unexpected_error(ws::systems::SystemErrorCode::StartFailed,
                                ws::format_bus_error(err),
                                "AcquisitionSystem::start");
  };

  if (auto st = ctrl_ep->start_worker(); !st.has_value()) {
    return rollback_start(st.error());
  }
  if (auto st = wrk_ep->start_worker(); !st.has_value()) {
    return rollback_start(st.error());
  }
  if (auto st = prv_ep->start_worker(); !st.has_value()) {
    return rollback_start(st.error());
  }

  return {};
}

auto AcquisitionSystem::stop()
    -> std::expected<void, ws::systems::SystemError> {
  return impl_->stop_impl();
}

auto AcquisitionSystem::name() const -> std::string_view { return kSystemName; }

auto AcquisitionSystem::version() const -> std::string_view {
  return kSystemVersion;
}

auto AcquisitionSystem::health() const -> ws::systems::HealthStatus {
  std::scoped_lock lk(impl_->state_mutex);
  return impl_->health;
}

AcquisitionSystemSettings AcquisitionSystem::settings() const {
  std::scoped_lock lk(impl_->state_mutex);
  return impl_->settings;
}

bool AcquisitionSystem::flush_persistence(std::chrono::milliseconds timeout) {
  detail::CaptureStore* store = nullptr;
  {
    std::scoped_lock lk(impl_->state_mutex);
    store = impl_->capture_store.get();
  }
  if (store == nullptr) {
    return true;
  }
  return store->flush_persistence(timeout);
}

std::uint64_t AcquisitionSystem::preview_frames_dropped() const noexcept {
  return impl_->preview_dropped_count.load(std::memory_order_acquire);
}

}  // namespace ws::systems::acquisition
