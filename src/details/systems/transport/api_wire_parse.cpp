#include <algorithm>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "details/common/error_field_path.h"
#include "details/common/hardware_config_json.h"
#include "details/common/json_helpers.h"
#include "details/common/string_helpers.h"
#include "details/systems/transport/api_wire_json.h"

namespace ws::details::transport {

namespace {

using ws::details::common::read_i64;
using ws::details::common::read_u64;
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

[[nodiscard]] tx::TransportResult<void> read_source(
    const nlohmann::json& val, std::optional<ws::RequestSource>& out) {
  if (val.is_string()) {
    out = ws::parse_request_source(val.get_ref<const std::string&>());
  }
  if (!out.has_value()) {
    return std::unexpected(bad_request("source must be 'ui' or 'agent'"));
  }
  return {};
}

// One limit for every request, so that a lock holder can use its ID everywhere.
[[nodiscard]] tx::TransportResult<std::string> parse_holder_id(
    const nlohmann::json& val) {
  return parse_bounded_string(val, "holder_id", 1024U);
}

// Reads the fields that requests to change a settings profile share.
// ConfigSystem checks the name itself.
template <typename Request>
[[nodiscard]] tx::TransportResult<nlohmann::json> parse_profile_request(
    std::string_view body, std::initializer_list<std::string_view> more_fields,
    Request& out) {
  auto obj = parse_json_object_body(body, false);
  if (!obj.has_value()) {
    return obj;
  }
  for (const auto& [key, _] : obj->items()) {
    if (key != "name" && key != "holder_id" &&
        std::ranges::find(more_fields, key) == more_fields.end()) {
      return std::unexpected(bad_request("Unknown field '" + key + "'"));
    }
  }
  if (!obj->contains("name") || !obj->at("name").is_string()) {
    return std::unexpected(bad_request("The request needs a string 'name'"));
  }
  out.name = obj->at("name").template get<std::string>();
  if (obj->contains("holder_id")) {
    auto holder = parse_holder_id(obj->at("holder_id"));
    if (!holder.has_value()) {
      return std::unexpected(std::move(holder.error()));
    }
    out.holder_id = *std::move(holder);
  }
  return obj;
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
      return std::unexpected(ws::details::common::with_field_path(
          bad_request("num_samples must be an integer >= 1"), "num_samples"));
    }
    out.num_samples = v;
    return {};
  }
  if (key == "config") {
    auto cfg_res = parse_acquisition_config_json(val);
    if (!cfg_res.has_value()) {
      return std::unexpected(std::move(cfg_res.error()));
    }
    auto override_json = serialize_acquisition_config(*cfg_res);
    if (!cfg_res->trigger.digital_pin.has_value()) {
      // The override merges into the active config: clear its pin explicitly.
      override_json["trigger"]["digital_pin"] = nullptr;
    }
    out.config_override_json = override_json.dump();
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
    auto s = parse_holder_id(val);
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
  auto parsed = ws::details::common::parse_acquisition_config(
      obj, ws::details::common::ConfigJsonMode::Complete);
  if (!parsed.has_value()) {
    return std::unexpected(ws::details::common::with_field_path(
        bad_request(std::move(parsed.error().message)),
        parsed.error().field_path));
  }
  return *std::move(parsed);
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
    auto s = parse_holder_id(obj["holder_id"]);
    if (!s.has_value()) {
      return std::unexpected(std::move(s.error()));
    }
    out.holder_id = std::move(*s);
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
    if (auto r = k == "source" ? read_source(v, out.source)
                               : apply_capture_request_field(k, v, out);
        !r.has_value()) {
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
        k != "t_start_ns" && k != "t_end_ns" && k != "source") {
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
  if (obj.contains("source")) {
    if (auto r = read_source(obj["source"], out.source); !r.has_value()) {
      return std::unexpected(std::move(r.error()));
    }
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

  if (!obj.contains("holder_id")) {
    return std::unexpected(bad_request("LockRequest requires 'holder_id'"));
  }
  auto holder = parse_holder_id(obj["holder_id"]);
  if (!holder.has_value()) {
    return std::unexpected(std::move(holder.error()));
  }
  out.holder_id = std::move(*holder);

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
    auto s = (k == "request_id") ? parse_bounded_string(v, k, 128U)
                                 : parse_holder_id(v);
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

tx::TransportResult<ParsedLifecycleRequest> parse_lifecycle_request(
    std::string_view body) {
  auto obj_res = parse_json_object_body(body, true);
  if (!obj_res.has_value()) {
    return std::unexpected(std::move(obj_res.error()));
  }
  ParsedLifecycleRequest out;
  for (const auto& [k, v] : obj_res->items()) {
    if (k == "reason") {
      if (!v.is_string()) {
        return std::unexpected(bad_request("'reason' must be a string"));
      }
      out.reason = v.get<std::string>();
    } else if (k == "holder_id") {
      auto holder = parse_holder_id(v);
      if (!holder.has_value()) {
        return std::unexpected(std::move(holder.error()));
      }
      out.holder_id = std::move(*holder);
    } else {
      return std::unexpected(
          bad_request("Unknown field '" + k + "' in HardwareLifecycleRequest"));
    }
  }
  return out;
}

tx::TransportResult<cfg::UseSettingsProfile> parse_use_settings_profile_request(
    std::string_view body) {
  cfg::UseSettingsProfile out;
  return parse_profile_request(body, {}, out).transform([&out](const auto&) {
    return std::move(out);
  });
}

tx::TransportResult<cfg::DeleteSettingsProfile>
parse_delete_settings_profile_request(std::string_view body) {
  cfg::DeleteSettingsProfile out;
  return parse_profile_request(body, {}, out).transform([&out](const auto&) {
    return std::move(out);
  });
}

tx::TransportResult<cfg::SaveSettingsProfile>
parse_save_settings_profile_request(std::string_view body) {
  cfg::SaveSettingsProfile out;
  const auto obj = parse_profile_request(
      body, {"config", "create", "expected_config_revision"}, out);
  if (!obj.has_value()) {
    return std::unexpected(obj.error());
  }
  if (!obj->contains("create") || !obj->at("create").is_boolean()) {
    return std::unexpected(bad_request("The request needs a boolean 'create'"));
  }
  out.create = obj->at("create").get<bool>();
  if (!obj->contains("config")) {
    return std::unexpected(bad_request("The request needs a 'config'"));
  }
  auto config = parse_acquisition_config_json(obj->at("config"));
  if (!config.has_value()) {
    return std::unexpected(std::move(config.error()));
  }
  out.config = *std::move(config);
  if (obj->contains("expected_config_revision")) {
    out.expected_config_revision =
        read_u64(obj->at("expected_config_revision"));
    if (!out.expected_config_revision.has_value()) {
      return std::unexpected(bad_request(
          "expected_config_revision must be a non-negative integer"));
    }
  }
  return out;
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
