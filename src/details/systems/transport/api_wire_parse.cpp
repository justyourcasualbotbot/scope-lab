#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "details/common/string_helpers.h"
#include "details/systems/transport/api_wire_json.h"

namespace ws::details::transport {

namespace {

using ws::details::common::trim_ascii;
namespace acq = ws::systems::acquisition;
namespace an = ws::systems::analysis;
namespace cfg = ws::systems::config;
namespace hw = ws::systems::hardware;
namespace tx = ws::systems::transport;

[[nodiscard]] tx::TransportError bad_request(std::string message) {
  return ws::make_error(tx::TransportErrorCode::BadRequest, std::move(message),
                        std::string("transport"));
}

[[nodiscard]] tx::TransportResult<nlohmann::json> parse_json_object_body(
    std::string_view body, bool allow_empty) {
  const std::string_view trimmed = trim_ascii(body);
  if (trimmed.empty()) {
    if (allow_empty) {
      return nlohmann::json::object();
    }
    return std::unexpected(bad_request("Request body must be a JSON object"));
  }
  nlohmann::json parsed =
      nlohmann::json::parse(trimmed.begin(), trimmed.end(), nullptr, false);
  if (parsed.is_discarded()) {
    return std::unexpected(bad_request("Malformed JSON request body"));
  }
  if (!parsed.is_object()) {
    return std::unexpected(bad_request("Request body must be a JSON object"));
  }
  return parsed;
}

[[nodiscard]] bool is_non_negative_int(const nlohmann::json& val) {
  if (val.is_boolean()) {
    return false;
  }
  if (val.is_number_unsigned()) {
    return true;
  }
  return val.is_number_integer() && val.get<std::int64_t>() >= 0;
}

[[nodiscard]] std::optional<std::uint64_t> read_u64(const nlohmann::json& val) {
  if (!is_non_negative_int(val)) {
    return std::nullopt;
  }
  if (val.is_number_unsigned()) {
    return val.get<std::uint64_t>();
  }
  return static_cast<std::uint64_t>(val.get<std::int64_t>());
}

[[nodiscard]] std::optional<std::int64_t> read_i64(const nlohmann::json& val) {
  if (val.is_boolean()) {
    return std::nullopt;
  }
  if (val.is_number_unsigned()) {
    const auto u = val.get<std::uint64_t>();
    if (u >
        static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
      return std::nullopt;
    }
    return static_cast<std::int64_t>(u);
  }
  if (val.is_number_integer()) {
    return val.get<std::int64_t>();
  }
  return std::nullopt;
}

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

[[nodiscard]] std::optional<hw::AnalogChannelId> parse_hw_analog_channel(
    std::string_view sv) noexcept {
  if (sv == "A") {
    return hw::AnalogChannelId::A;
  }
  if (sv == "B") {
    return hw::AnalogChannelId::B;
  }
  if (sv == "C") {
    return hw::AnalogChannelId::C;
  }
  if (sv == "D") {
    return hw::AnalogChannelId::D;
  }
  return std::nullopt;
}

[[nodiscard]] std::optional<hw::DigitalPortId> parse_hw_digital_port(
    std::string_view sv) noexcept {
  if (sv == "PORT0") {
    return hw::DigitalPortId::Port0;
  }
  if (sv == "PORT1") {
    return hw::DigitalPortId::Port1;
  }
  return std::nullopt;
}

[[nodiscard]] std::optional<hw::Coupling> parse_coupling(
    std::string_view sv) noexcept {
  if (sv == "DC") {
    return hw::Coupling::Dc;
  }
  if (sv == "AC") {
    return hw::Coupling::Ac;
  }
  return std::nullopt;
}

[[nodiscard]] std::optional<hw::ProbeAttenuation> parse_probe_attenuation(
    std::uint64_t v) noexcept {
  switch (v) {
    case 1:
      return hw::ProbeAttenuation::X1;
    case 10:
      return hw::ProbeAttenuation::X10;
    case 100:
      return hw::ProbeAttenuation::X100;
    default:
      return std::nullopt;
  }
}

[[nodiscard]] std::optional<hw::FlexResBits> parse_flexres_bits(
    std::uint64_t v) noexcept {
  switch (v) {
    case 8:
      return hw::FlexResBits::Bits8;
    case 12:
      return hw::FlexResBits::Bits12;
    case 14:
      return hw::FlexResBits::Bits14;
    case 15:
      return hw::FlexResBits::Bits15;
    case 16:
      return hw::FlexResBits::Bits16;
    default:
      return std::nullopt;
  }
}

[[nodiscard]] std::optional<hw::TriggerSource> parse_trigger_source(
    std::string_view sv) noexcept {
  if (sv == "A") {
    return hw::TriggerSource::A;
  }
  if (sv == "B") {
    return hw::TriggerSource::B;
  }
  if (sv == "C") {
    return hw::TriggerSource::C;
  }
  if (sv == "D") {
    return hw::TriggerSource::D;
  }
  if (sv == "EXT") {
    return hw::TriggerSource::Ext;
  }
  if (sv == "PORT0") {
    return hw::TriggerSource::Port0;
  }
  if (sv == "PORT1") {
    return hw::TriggerSource::Port1;
  }
  return std::nullopt;
}

[[nodiscard]] std::optional<hw::TriggerMode> parse_trigger_mode(
    std::string_view sv) noexcept {
  if (sv == "auto") {
    return hw::TriggerMode::Auto;
  }
  if (sv == "normal") {
    return hw::TriggerMode::Normal;
  }
  if (sv == "single") {
    return hw::TriggerMode::Single;
  }
  if (sv == "none") {
    return hw::TriggerMode::None;
  }
  return std::nullopt;
}

[[nodiscard]] std::optional<hw::TriggerDirection> parse_trigger_direction(
    std::string_view sv) noexcept {
  if (sv == "rising") {
    return hw::TriggerDirection::Rising;
  }
  if (sv == "falling") {
    return hw::TriggerDirection::Falling;
  }
  if (sv == "either") {
    return hw::TriggerDirection::Either;
  }
  return std::nullopt;
}

[[nodiscard]] tx::TransportResult<hw::ChannelConfig> parse_channel_config(
    const nlohmann::json& obj) {
  if (!obj.is_object()) {
    return std::unexpected(bad_request("ChannelConfig must be a JSON object"));
  }
  for (const auto& [k, _] : obj.items()) {
    if (k != "channel" && k != "enabled" && k != "coupling" &&
        k != "range_mv" && k != "offset_v" && k != "probe_attenuation" &&
        k != "bandwidth_limit_mhz") {
      return std::unexpected(
          bad_request("Unknown field '" + k + "' in ChannelConfig"));
    }
  }
  if (!obj.contains("channel") || !obj.contains("enabled") ||
      !obj.contains("coupling") || !obj.contains("range_mv") ||
      !obj.contains("offset_v") || !obj.contains("probe_attenuation")) {
    return std::unexpected(
        bad_request("ChannelConfig missing required field(s)"));
  }
  if (!obj["channel"].is_string() || !obj["enabled"].is_boolean() ||
      !obj["coupling"].is_string()) {
    return std::unexpected(bad_request("Invalid field type in ChannelConfig"));
  }
  const auto ch =
      parse_hw_analog_channel(obj["channel"].get_ref<const std::string&>());
  const auto coupling =
      parse_coupling(obj["coupling"].get_ref<const std::string&>());
  const auto range_mv = read_u64(obj["range_mv"]);
  const auto offset_v = read_finite_double(obj["offset_v"]);
  const auto atten_u64 = read_u64(obj["probe_attenuation"]);
  if (!ch.has_value() || !coupling.has_value() || !range_mv.has_value() ||
      *range_mv < 10U || *range_mv > 20000U || !offset_v.has_value() ||
      !atten_u64.has_value()) {
    return std::unexpected(bad_request("Invalid value in ChannelConfig"));
  }
  const auto atten = parse_probe_attenuation(*atten_u64);
  if (!atten.has_value()) {
    return std::unexpected(
        bad_request("probe_attenuation must be 1, 10, or 100"));
  }

  std::uint32_t bw_limit = 0;
  if (obj.contains("bandwidth_limit_mhz")) {
    const auto bw = read_u64(obj["bandwidth_limit_mhz"]);
    if (!bw.has_value() || *bw > std::numeric_limits<std::uint32_t>::max()) {
      return std::unexpected(
          bad_request("bandwidth_limit_mhz must be a non-negative integer"));
    }
    bw_limit = static_cast<std::uint32_t>(*bw);
  }

  return hw::ChannelConfig{
      .channel = *ch,
      .enabled = obj["enabled"].get<bool>(),
      .coupling = *coupling,
      .range_mv = static_cast<std::uint32_t>(*range_mv),
      .offset_v = *offset_v,
      .probe_attenuation = *atten,
      .bandwidth_limit_mhz = bw_limit,
  };
}

[[nodiscard]] tx::TransportResult<hw::DigitalPortConfig>
parse_digital_port_config(const nlohmann::json& obj) {
  if (!obj.is_object()) {
    return std::unexpected(
        bad_request("DigitalPortConfig must be a JSON object"));
  }
  for (const auto& [k, _] : obj.items()) {
    if (k != "port" && k != "enabled" && k != "threshold_v") {
      return std::unexpected(
          bad_request("Unknown field '" + k + "' in DigitalPortConfig"));
    }
  }
  if (!obj.contains("port") || !obj.contains("enabled") ||
      !obj.contains("threshold_v") || !obj["port"].is_string() ||
      !obj["enabled"].is_boolean()) {
    return std::unexpected(
        bad_request("DigitalPortConfig missing or invalid required field"));
  }
  const auto port =
      parse_hw_digital_port(obj["port"].get_ref<const std::string&>());
  const auto thresh = read_finite_double(obj["threshold_v"]);
  if (!port.has_value() || !thresh.has_value() || *thresh < -5.0 ||
      *thresh > 5.0) {
    return std::unexpected(bad_request("Invalid DigitalPortConfig value"));
  }
  return hw::DigitalPortConfig{
      .port = *port,
      .enabled = obj["enabled"].get<bool>(),
      .threshold_v = *thresh,
  };
}

[[nodiscard]] tx::TransportResult<hw::TriggerConfig> parse_trigger_config(
    const nlohmann::json& obj) {
  if (!obj.is_object()) {
    return std::unexpected(bad_request("TriggerConfig must be a JSON object"));
  }
  for (const auto& [k, _] : obj.items()) {
    if (k != "mode" && k != "source" && k != "direction" &&
        k != "threshold_v" && k != "auto_trigger_ms" && k != "digital_pin") {
      return std::unexpected(
          bad_request("Unknown field '" + k + "' in TriggerConfig"));
    }
  }
  if (!obj.contains("mode") || !obj.contains("source") ||
      !obj.contains("direction") || !obj.contains("threshold_v") ||
      !obj.contains("auto_trigger_ms") || !obj["mode"].is_string() ||
      !obj["source"].is_string() || !obj["direction"].is_string()) {
    return std::unexpected(
        bad_request("TriggerConfig missing or invalid required field"));
  }
  const auto mode =
      parse_trigger_mode(obj["mode"].get_ref<const std::string&>());
  const auto source =
      parse_trigger_source(obj["source"].get_ref<const std::string&>());
  const auto dir =
      parse_trigger_direction(obj["direction"].get_ref<const std::string&>());
  const auto thresh = read_finite_double(obj["threshold_v"]);
  const auto auto_ms = read_u64(obj["auto_trigger_ms"]);
  if (!mode.has_value() || !source.has_value() || !dir.has_value() ||
      !thresh.has_value() || !auto_ms.has_value() || *auto_ms > 60000U) {
    return std::unexpected(bad_request("Invalid TriggerConfig value"));
  }

  std::optional<std::uint8_t> digital_pin = std::nullopt;
  if (obj.contains("digital_pin")) {
    const auto pin = read_u64(obj["digital_pin"]);
    if (!pin.has_value() || *pin > 15U) {
      return std::unexpected(
          bad_request("TriggerConfig.digital_pin must be in [0, 15]"));
    }
    digital_pin = static_cast<std::uint8_t>(*pin);
  }

  return hw::TriggerConfig{
      .mode = *mode,
      .source = *source,
      .direction = *dir,
      .threshold_v = *thresh,
      .auto_trigger_ms = static_cast<std::uint32_t>(*auto_ms),
      .digital_pin = digital_pin,
  };
}

[[nodiscard]] tx::TransportResult<std::string> parse_bounded_string(
    const nlohmann::json& val, std::string_view field_name,
    std::size_t max_len) {
  if (!val.is_string()) {
    return std::unexpected(
        bad_request(std::string(field_name) + " must be a string"));
  }
  const auto& s = val.get_ref<const std::string&>();
  if (s.empty() || s.size() > max_len) {
    return std::unexpected(bad_request(std::string(field_name) +
                                       " length must be in [1, " +
                                       std::to_string(max_len) + "]"));
  }
  return s;
}

[[nodiscard]] tx::TransportResult<void> apply_capture_request_field(
    std::string_view key, const nlohmann::json& val,
    ParsedCaptureRequest& out) {
  if (key == "timeout_ms") {
    const auto v = read_u64(val);
    if (!v.has_value() || *v < 1U ||
        *v > std::numeric_limits<std::uint32_t>::max()) {
      return std::unexpected(
          bad_request("timeout_ms must be a positive 32-bit integer"));
    }
    out.timeout_ms = static_cast<std::uint32_t>(*v);
    return {};
  }
  if (key == "num_samples") {
    const auto v = read_u64(val);
    if (!v.has_value() || *v < 1U) {
      return std::unexpected(
          bad_request("num_samples must be an integer >= 1"));
    }
    out.num_samples = v;
    return {};
  }
  if (key == "config") {
    auto cfg_res = parse_acquisition_config_json(val);
    if (!cfg_res.has_value()) {
      return std::unexpected(std::move(cfg_res.error()));
    }
    out.config_override_json = serialize_acquisition_config(*cfg_res).dump();
    return {};
  }
  if (key == "expected_config_revision") {
    const auto rev = read_u64(val);
    if (!rev.has_value()) {
      return std::unexpected(bad_request(
          "expected_config_revision must be a non-negative integer"));
    }
    out.expected_config_revision = rev;
    return {};
  }
  if (key == "holder_id") {
    auto s = parse_bounded_string(val, "holder_id", 1024U);
    if (!s.has_value()) {
      return std::unexpected(std::move(s.error()));
    }
    out.holder_id = std::move(*s);
    return {};
  }
  if (key == "request_id") {
    auto s = parse_bounded_string(val, "request_id", 128U);
    if (!s.has_value()) {
      return std::unexpected(std::move(s.error()));
    }
    out.request_id = std::move(*s);
    return {};
  }
  if (key == "persist") {
    if (!val.is_boolean()) {
      return std::unexpected(bad_request("persist must be a boolean"));
    }
    out.persist = val.get<bool>();
    return {};
  }
  return std::unexpected(bad_request("Unknown field '" + std::string(key) +
                                     "' in CaptureRequest"));
}

}  // namespace

tx::TransportResult<hw::AcquisitionConfig> parse_acquisition_config_json(
    const nlohmann::json& obj) {
  if (!obj.is_object()) {
    return std::unexpected(
        bad_request("AcquisitionConfig must be a JSON object"));
  }
  for (const auto& [k, _] : obj.items()) {
    if (k != "resolution_bits" && k != "sample_rate_hz" && k != "num_samples" &&
        k != "pre_trigger_ratio" && k != "channels" && k != "digital_ports" &&
        k != "trigger") {
      return std::unexpected(
          bad_request("Unknown field '" + k + "' in AcquisitionConfig"));
    }
  }
  if (!obj.contains("resolution_bits") || !obj.contains("sample_rate_hz") ||
      !obj.contains("num_samples") || !obj.contains("pre_trigger_ratio") ||
      !obj.contains("channels") || !obj.contains("digital_ports") ||
      !obj.contains("trigger")) {
    return std::unexpected(
        bad_request("AcquisitionConfig missing required field(s)"));
  }

  const auto res_u64 = read_u64(obj["resolution_bits"]);
  const auto rate = read_finite_double(obj["sample_rate_hz"]);
  const auto samples = read_u64(obj["num_samples"]);
  const auto pre_ratio = read_finite_double(obj["pre_trigger_ratio"]);
  if (!res_u64.has_value() || !rate.has_value() || *rate <= 0.0 ||
      !samples.has_value() || *samples < 1U || !pre_ratio.has_value() ||
      *pre_ratio < 0.0 || *pre_ratio > 1.0) {
    return std::unexpected(bad_request("Invalid AcquisitionConfig field"));
  }
  const auto bits = parse_flexres_bits(*res_u64);
  if (!bits.has_value()) {
    return std::unexpected(
        bad_request("resolution_bits must be one of 8, 12, 14, 15, 16"));
  }
  if (!obj["channels"].is_array() || !obj["digital_ports"].is_array()) {
    return std::unexpected(
        bad_request("channels and digital_ports must be JSON arrays"));
  }

  hw::AcquisitionConfig out;
  out.resolution_bits = *bits;
  out.sample_rate_hz = *rate;
  out.num_samples = *samples;
  out.pre_trigger_ratio = *pre_ratio;

  out.channels.reserve(obj["channels"].size());
  for (const auto& item : obj["channels"]) {
    auto ch = parse_channel_config(item);
    if (!ch.has_value()) {
      return std::unexpected(std::move(ch.error()));
    }
    out.channels.push_back(*ch);
  }

  out.digital_ports.reserve(obj["digital_ports"].size());
  for (const auto& item : obj["digital_ports"]) {
    auto dp = parse_digital_port_config(item);
    if (!dp.has_value()) {
      return std::unexpected(std::move(dp.error()));
    }
    out.digital_ports.push_back(*dp);
  }

  auto trig = parse_trigger_config(obj["trigger"]);
  if (!trig.has_value()) {
    return std::unexpected(std::move(trig.error()));
  }
  out.trigger = *trig;
  return out;
}

tx::TransportResult<ParsedUpdateHardwareConfigRequest>
parse_update_hardware_config_request(std::string_view body) {
  auto obj_res = parse_json_object_body(body, false);
  if (!obj_res.has_value()) {
    return std::unexpected(std::move(obj_res.error()));
  }
  const nlohmann::json& obj = *obj_res;
  for (const auto& [k, _] : obj.items()) {
    if (k != "config" && k != "expected_config_revision" && k != "holder_id") {
      return std::unexpected(bad_request("Unknown field '" + k +
                                         "' in UpdateHardwareConfigRequest"));
    }
  }
  if (!obj.contains("config")) {
    return std::unexpected(
        bad_request("UpdateHardwareConfigRequest requires 'config'"));
  }
  auto cfg_res = parse_acquisition_config_json(obj["config"]);
  if (!cfg_res.has_value()) {
    return std::unexpected(std::move(cfg_res.error()));
  }

  ParsedUpdateHardwareConfigRequest out;
  out.config = std::move(*cfg_res);
  if (obj.contains("expected_config_revision")) {
    const auto rev = read_u64(obj["expected_config_revision"]);
    if (!rev.has_value()) {
      return std::unexpected(bad_request(
          "expected_config_revision must be a non-negative integer"));
    }
    out.expected_config_revision = rev;
  }
  if (obj.contains("holder_id")) {
    if (!obj["holder_id"].is_string() ||
        obj["holder_id"].get_ref<const std::string&>().empty()) {
      return std::unexpected(
          bad_request("holder_id must be a non-empty string"));
    }
    out.holder_id = obj["holder_id"].get<std::string>();
  }
  return out;
}

tx::TransportResult<ParsedCaptureRequest> parse_capture_request(
    std::string_view body) {
  auto obj_res = parse_json_object_body(body, true);
  if (!obj_res.has_value()) {
    return std::unexpected(std::move(obj_res.error()));
  }
  ParsedCaptureRequest out;
  for (const auto& [k, v] : obj_res->items()) {
    if (auto r = apply_capture_request_field(k, v, out); !r.has_value()) {
      return std::unexpected(std::move(r.error()));
    }
  }
  return out;
}

tx::TransportResult<an::AnalyzeRequest> parse_analyze_request(
    std::string_view body) {
  auto obj_res = parse_json_object_body(body, false);
  if (!obj_res.has_value()) {
    return std::unexpected(std::move(obj_res.error()));
  }
  const nlohmann::json& obj = *obj_res;
  for (const auto& [k, _] : obj.items()) {
    if (k != "capture_id" && k != "plugin" && k != "params" &&
        k != "t_start_ns" && k != "t_end_ns") {
      return std::unexpected(
          bad_request("Unknown field '" + k + "' in AnalyzeRequest"));
    }
  }
  if (!obj.contains("capture_id") || !obj["capture_id"].is_string() ||
      !obj.contains("plugin") || !obj["plugin"].is_string()) {
    return std::unexpected(bad_request(
        "AnalyzeRequest requires string fields 'capture_id' and 'plugin'"));
  }
  const auto& cid = obj["capture_id"].get_ref<const std::string&>();
  const auto& plugin = obj["plugin"].get_ref<const std::string&>();
  if (plugin.empty()) {
    return std::unexpected(
        bad_request("AnalyzeRequest.plugin must not be empty"));
  }

  an::AnalyzeRequest out;
  out.capture_id = cid;
  out.plugin = plugin;
  if (obj.contains("params")) {
    if (!obj["params"].is_object()) {
      return std::unexpected(
          bad_request("AnalyzeRequest.params must be a JSON object"));
    }
    out.params_json = obj["params"].dump();
  }
  if (obj.contains("t_start_ns")) {
    const auto ts = read_i64(obj["t_start_ns"]);
    if (!ts.has_value()) {
      return std::unexpected(
          bad_request("AnalyzeRequest.t_start_ns must be an integer"));
    }
    out.t_start_ns = ts;
  }
  if (obj.contains("t_end_ns")) {
    const auto te = read_i64(obj["t_end_ns"]);
    if (!te.has_value()) {
      return std::unexpected(
          bad_request("AnalyzeRequest.t_end_ns must be an integer"));
    }
    out.t_end_ns = te;
  }
  return out;
}

tx::TransportResult<ParsedLockRequest> parse_lock_request(
    std::string_view body) {
  auto obj_res = parse_json_object_body(body, false);
  if (!obj_res.has_value()) {
    return std::unexpected(std::move(obj_res.error()));
  }
  const nlohmann::json& obj = *obj_res;
  for (const auto& [k, _] : obj.items()) {
    if (k != "action" && k != "holder_id" && k != "ws_client_id") {
      return std::unexpected(
          bad_request("Unknown field '" + k + "' in LockRequest"));
    }
  }
  if (!obj.contains("action") || !obj["action"].is_string()) {
    return std::unexpected(bad_request("LockRequest requires string 'action'"));
  }
  const auto& action_str = obj["action"].get_ref<const std::string&>();
  ParsedLockRequest out;
  if (action_str == "acquire") {
    out.action = LockAction::Acquire;
  } else if (action_str == "release") {
    out.action = LockAction::Release;
  } else if (action_str == "renew") {
    out.action = LockAction::Renew;
  } else {
    return std::unexpected(
        bad_request("LockRequest.action must be 'acquire', 'release', or "
                    "'renew'"));
  }

  if (!obj.contains("holder_id") || !obj["holder_id"].is_string() ||
      obj["holder_id"].get_ref<const std::string&>().empty()) {
    return std::unexpected(
        bad_request("LockRequest requires non-empty string 'holder_id'"));
  }
  out.holder_id = obj["holder_id"].get<std::string>();

  if (obj.contains("ws_client_id")) {
    if (!obj["ws_client_id"].is_string() ||
        obj["ws_client_id"].get_ref<const std::string&>().empty()) {
      return std::unexpected(
          bad_request("LockRequest.ws_client_id must be a non-empty string"));
    }
    out.ws_client_id = obj["ws_client_id"].get<std::string>();
  }
  return out;
}

tx::TransportResult<acq::CancelCapture> parse_cancel_capture_request(
    std::string_view body) {
  auto obj_res = parse_json_object_body(body, false);
  if (!obj_res.has_value()) {
    return std::unexpected(std::move(obj_res.error()));
  }
  acq::CancelCapture out;
  for (const auto& [k, v] : obj_res->items()) {
    if (k != "request_id" && k != "holder_id") {
      return std::unexpected(
          bad_request("Unknown field '" + k + "' in CancelCaptureRequest"));
    }
    auto s = parse_bounded_string(v, k, (k == "request_id") ? 128U : 1024U);
    if (!s.has_value()) {
      return std::unexpected(std::move(s.error()));
    }
    if (k == "request_id") {
      out.request_id = std::move(*s);
    } else {
      out.holder_id = std::move(*s);
    }
  }
  if (out.request_id.empty()) {
    return std::unexpected(
        bad_request("CancelCaptureRequest requires 'request_id'"));
  }
  return out;
}

tx::TransportResult<std::string> parse_optional_reason_request(
    std::string_view body) {
  auto obj_res = parse_json_object_body(body, true);
  if (!obj_res.has_value()) {
    return std::unexpected(std::move(obj_res.error()));
  }
  const nlohmann::json& obj = *obj_res;
  for (const auto& [k, _] : obj.items()) {
    if (k != "reason") {
      return std::unexpected(
          bad_request("Unknown field '" + k + "' in request body"));
    }
  }
  if (obj.contains("reason")) {
    if (!obj["reason"].is_string()) {
      return std::unexpected(bad_request("'reason' must be a string"));
    }
    return obj["reason"].get<std::string>();
  }
  return std::string{};
}

tx::TransportResult<void> validate_empty_object_request(std::string_view body) {
  auto obj_res = parse_json_object_body(body, true);
  if (!obj_res.has_value()) {
    return std::unexpected(std::move(obj_res.error()));
  }
  if (!obj_res->empty()) {
    return std::unexpected(
        bad_request("Endpoint expects an empty JSON object body"));
  }
  return {};
}

}  // namespace ws::details::transport
