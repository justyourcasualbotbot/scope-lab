#include "details/systems/transport/api_dispatcher.h"

#include <systems/acquisition/acquisition_types.h>
#include <systems/analysis/analysis_types.h>
#include <systems/config/config_types.h>
#include <systems/hardware/hardware_types.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "details/common/string_helpers.h"
#include "details/platform/platform.h"
#include "details/systems/transport/api_dispatcher_internal.h"
#include "details/systems/transport/api_error_mapper.h"
#include "details/systems/transport/api_wire_json.h"

namespace ws::details::transport {

namespace internal {

namespace {

[[nodiscard]] int hex_digit_value(char ch) noexcept {
  if (ch >= '0' && ch <= '9') {
    return ch - '0';
  }
  if (ch >= 'a' && ch <= 'f') {
    return 10 + (ch - 'a');
  }
  if (ch >= 'A' && ch <= 'F') {
    return 10 + (ch - 'A');
  }
  return -1;
}

}  // namespace

std::optional<std::string> percent_decode(std::string_view raw,
                                          bool decode_plus_as_space) {
  std::string out;
  out.reserve(raw.size());
  for (std::size_t i = 0; i < raw.size(); ++i) {
    const char ch = raw[i];
    if (ch == '%') {
      if (i + 2 >= raw.size()) {
        return std::nullopt;
      }
      const int hi = hex_digit_value(raw[i + 1]);
      const int lo = hex_digit_value(raw[i + 2]);
      if (hi < 0 || lo < 0) {
        return std::nullopt;
      }
      out.push_back(static_cast<char>((hi << 4) | lo));
      i += 2;
    } else if (decode_plus_as_space && ch == '+') {
      out.push_back(' ');
    } else {
      out.push_back(ch);
    }
  }
  return out;
}

ws::systems::transport::TransportResult<std::vector<QueryParam>>
parse_query_params(std::string_view query) {
  std::vector<QueryParam> out;
  if (query.empty()) {
    return out;
  }
  std::size_t pos = 0;
  while (pos <= query.size()) {
    const std::size_t amp = query.find('&', pos);
    const std::string_view part = (amp == std::string_view::npos)
                                      ? query.substr(pos)
                                      : query.substr(pos, amp - pos);
    if (!part.empty()) {
      const std::size_t eq = part.find('=');
      const std::string_view raw_k =
          (eq == std::string_view::npos) ? part : part.substr(0, eq);
      const std::string_view raw_v = (eq == std::string_view::npos)
                                         ? std::string_view{}
                                         : part.substr(eq + 1);
      auto decoded_k = percent_decode(raw_k, true);
      auto decoded_v = percent_decode(raw_v, true);
      if (!decoded_k.has_value() || !decoded_v.has_value() ||
          decoded_k->empty()) {
        return std::unexpected(ws::make_error(
            ws::systems::transport::TransportErrorCode::BadRequest,
            "Malformed percent-encoding in query string",
            std::string("transport")));
      }
      out.push_back(QueryParam{
          .key = std::move(*decoded_k),
          .value = std::move(*decoded_v),
      });
    }
    if (amp == std::string_view::npos) {
      break;
    }
    pos = amp + 1;
  }
  return out;
}

}  // namespace internal

namespace {

using internal::error_response;
using internal::json_ok;
using internal::make_cmd_options;
using internal::parse_query_params;
using internal::transport_error_response;
using ws::details::common::trim_ascii;
namespace acq = ws::systems::acquisition;
namespace an = ws::systems::analysis;
namespace cfg = ws::systems::config;
namespace hw = ws::systems::hardware;
namespace tx = ws::systems::transport;

[[nodiscard]] HttpResponse method_not_allowed_response(
    std::string_view method, std::string_view path, std::string_view corr_id) {
  return error_response(
      MappedApiError{
          .http_status = 405,
          .code = "BadRequest",
          .message = "Method " + std::string(method) + " is not allowed for " +
                     std::string(path),
          .source = "transport",
          .severity = tx::ApiErrorSeverity::Recoverable,
      },
      corr_id);
}

enum class RouteKind : std::uint8_t {
  NotFound,
  Status,
  Capabilities,
  Config,
  Capture,
  CaptureCancel,
  CapturesList,
  CaptureMetadata,
  CaptureEnvelope,
  CaptureRaw,
  Analyze,
  Lock,
  LockForceRelease,
  HardwareRelease,
  HardwareAcquire,
  UiConfig,
  AuthWsTicket,
  SettingsProfiles,
  SettingsProfileUse,
  SettingsProfileSave,
  SettingsProfileDelete,
};

struct MatchedRoute {
  RouteKind kind = RouteKind::NotFound;
  std::string_view capture_id_raw;
};

[[nodiscard]] MatchedRoute match_route(std::string_view path) noexcept {
  if (path == "/api/v1/status") {
    return {.kind = RouteKind::Status, .capture_id_raw = {}};
  }
  if (path == "/api/v1/capabilities") {
    return {.kind = RouteKind::Capabilities, .capture_id_raw = {}};
  }
  if (path == "/api/v1/config") {
    return {.kind = RouteKind::Config, .capture_id_raw = {}};
  }
  if (path == "/api/v1/capture") {
    return {.kind = RouteKind::Capture, .capture_id_raw = {}};
  }
  if (path == "/api/v1/capture/cancel") {
    return {.kind = RouteKind::CaptureCancel, .capture_id_raw = {}};
  }
  if (path == "/api/v1/captures") {
    return {.kind = RouteKind::CapturesList, .capture_id_raw = {}};
  }
  constexpr std::string_view kCapturesPrefix = "/api/v1/captures/";
  if (path.starts_with(kCapturesPrefix)) {
    const std::string_view rest = path.substr(kCapturesPrefix.size());
    constexpr std::string_view kEnvelopeSuffix = "/envelope";
    constexpr std::string_view kRawSuffix = "/raw";
    if (rest.ends_with(kEnvelopeSuffix) &&
        rest.size() > kEnvelopeSuffix.size()) {
      return {.kind = RouteKind::CaptureEnvelope,
              .capture_id_raw =
                  rest.substr(0, rest.size() - kEnvelopeSuffix.size())};
    }
    if (rest.ends_with(kRawSuffix) && rest.size() > kRawSuffix.size()) {
      return {
          .kind = RouteKind::CaptureRaw,
          .capture_id_raw = rest.substr(0, rest.size() - kRawSuffix.size())};
    }
    return {.kind = RouteKind::CaptureMetadata, .capture_id_raw = rest};
  }
  if (path == "/api/v1/analyze") {
    return {.kind = RouteKind::Analyze, .capture_id_raw = {}};
  }
  if (path == "/api/v1/lock") {
    return {.kind = RouteKind::Lock, .capture_id_raw = {}};
  }
  if (path == "/api/v1/lock/force-release") {
    return {.kind = RouteKind::LockForceRelease, .capture_id_raw = {}};
  }
  if (path == "/api/v1/hardware/release") {
    return {.kind = RouteKind::HardwareRelease, .capture_id_raw = {}};
  }
  if (path == "/api/v1/hardware/acquire") {
    return {.kind = RouteKind::HardwareAcquire, .capture_id_raw = {}};
  }
  if (path == "/api/v1/ui-config") {
    return {.kind = RouteKind::UiConfig, .capture_id_raw = {}};
  }
  if (path == "/api/v1/auth/ws-ticket") {
    return {.kind = RouteKind::AuthWsTicket, .capture_id_raw = {}};
  }
  if (path == "/api/v1/settings-profiles") {
    return {.kind = RouteKind::SettingsProfiles, .capture_id_raw = {}};
  }
  if (path == "/api/v1/settings-profiles/use") {
    return {.kind = RouteKind::SettingsProfileUse, .capture_id_raw = {}};
  }
  if (path == "/api/v1/settings-profiles/save") {
    return {.kind = RouteKind::SettingsProfileSave, .capture_id_raw = {}};
  }
  if (path == "/api/v1/settings-profiles/delete") {
    return {.kind = RouteKind::SettingsProfileDelete, .capture_id_raw = {}};
  }
  return {};
}

}  // namespace

ApiDispatcher::ApiDispatcher(ws::Bus& bus, AuthMiddleware& auth,
                             ApiDispatcherConfig config)
    : bus_(bus),
      auth_(auth),
      config_(std::move(config)),
      resolved_node_id_(trim_ascii(config_.node_id).empty()
                            ? ws::details::platform::default_node_id()
                            : std::string(trim_ascii(config_.node_id))),
      started_at_(now()) {}

std::chrono::steady_clock::time_point ApiDispatcher::now() const {
  return config_.clock_now ? config_.clock_now()
                           : std::chrono::steady_clock::now();
}

void ApiDispatcher::begin_shutdown() noexcept {
  shutting_down_.store(true, std::memory_order_release);
}

void ApiDispatcher::end_shutdown() noexcept {
  shutting_down_.store(false, std::memory_order_release);
}

void ApiDispatcher::set_max_request_body_bytes(std::uint64_t max_bytes) {
  std::scoped_lock lk(config_mutex_);
  config_.max_request_body_bytes = max_bytes;
}

std::uint64_t ApiDispatcher::max_request_body_bytes() const {
  std::scoped_lock lk(config_mutex_);
  return config_.max_request_body_bytes;
}

std::string ApiDispatcher::node_id() const { return resolved_node_id_; }

HttpResponse ApiDispatcher::dispatch(const HttpRequest& req) {
  const std::string corr_id = resolve_correlation_id(req.correlation_id_header);

  const std::size_t qpos = req.target.find('?');
  const std::string_view path =
      (qpos == std::string::npos)
          ? std::string_view(req.target)
          : std::string_view(req.target).substr(0, qpos);
  const std::string_view query =
      (qpos == std::string::npos)
          ? std::string_view{}
          : std::string_view(req.target).substr(qpos + 1);

  const MatchedRoute route = match_route(path);
  const bool is_public_boot =
      (route.kind == RouteKind::UiConfig && req.method == "GET");
  const bool require_uds_or_bearer =
      (route.kind == RouteKind::LockForceRelease);

  const AuthRequestMeta auth_meta{
      .channel = req.channel,
      .method = req.method,
      .path = path,
      .remote_ip = req.remote_ip,
      .host_header = req.host_header,
      .origin_header = req.origin_header,
      .authorization_header = req.authorization_header,
      .is_public_boot_route = is_public_boot,
      .require_uds_or_bearer = require_uds_or_bearer,
  };
  if (auto auth_res = auth_.authorize_http(auth_meta); !auth_res.has_value()) {
    return error_response(map_transport_error(auth_res.error()), corr_id);
  }

  const std::uint64_t body_limit = max_request_body_bytes();
  if (req.body.size() > body_limit) {
    return transport_error_response(
        tx::TransportErrorCode::BadRequest,
        "Request body size (" + std::to_string(req.body.size()) +
            " bytes) exceeds max_request_body_bytes (" +
            std::to_string(body_limit) + " bytes)",
        corr_id);
  }

  const ws::CorrelationId bus_corr = ws::next_correlation_id();
  return dispatch_capture_or_core_route(req.method, path, query, req.body,
                                        corr_id, bus_corr, req.received_at);
}

HttpResponse ApiDispatcher::dispatch_capture_or_core_route(
    std::string_view method, std::string_view path, std::string_view query,
    std::string_view body, std::string_view corr_id, ws::CorrelationId bus_corr,
    std::chrono::steady_clock::time_point received_at) {
  const MatchedRoute route = match_route(path);
  auto require_method = [&](std::string_view expected, auto&& fn) {
    return (method == expected)
               ? fn()
               : method_not_allowed_response(method, path, corr_id);
  };

  switch (route.kind) {
    case RouteKind::Status:
      return require_method(
          "GET", [&] { return handle_get_status(corr_id, bus_corr); });
    case RouteKind::Capabilities:
      return require_method(
          "GET", [&] { return handle_get_capabilities(corr_id, bus_corr); });
    case RouteKind::Config:
      if (method == "GET") {
        return handle_get_config(corr_id, bus_corr);
      }
      if (method == "PUT") {
        return handle_put_config(query, body, corr_id, bus_corr);
      }
      return method_not_allowed_response(method, path, corr_id);
    case RouteKind::Capture:
      return require_method("POST", [&] {
        return handle_post_capture(body, corr_id, bus_corr, received_at);
      });
    case RouteKind::CaptureCancel:
      return require_method("POST", [&] {
        return handle_post_capture_cancel(body, corr_id, bus_corr);
      });
    case RouteKind::CapturesList:
      return require_method(
          "GET", [&] { return handle_get_captures(query, corr_id, bus_corr); });
    case RouteKind::CaptureMetadata:
      return require_method("GET", [&] {
        return handle_get_capture_metadata(route.capture_id_raw, corr_id,
                                           bus_corr);
      });
    case RouteKind::CaptureEnvelope:
      return require_method("GET", [&] {
        return handle_get_capture_envelope(route.capture_id_raw, query, corr_id,
                                           bus_corr);
      });
    case RouteKind::CaptureRaw:
      return require_method("GET", [&] {
        return handle_get_capture_raw(route.capture_id_raw, query, corr_id,
                                      bus_corr);
      });
    case RouteKind::Analyze:
      return require_method(
          "POST", [&] { return handle_post_analyze(body, corr_id, bus_corr); });
    case RouteKind::Lock:
      if (method == "GET") {
        return handle_get_lock(corr_id, bus_corr);
      }
      if (method == "POST") {
        return handle_post_lock(body, corr_id, bus_corr);
      }
      return method_not_allowed_response(method, path, corr_id);
    case RouteKind::LockForceRelease:
      return require_method("POST", [&] {
        return handle_post_lock_force_release(body, corr_id, bus_corr);
      });
    case RouteKind::HardwareRelease:
      return require_method("POST", [&] {
        return handle_post_hardware_release(body, corr_id, bus_corr);
      });
    case RouteKind::HardwareAcquire:
      return require_method("POST", [&] {
        return handle_post_hardware_acquire(body, corr_id, bus_corr);
      });
    case RouteKind::UiConfig:
      return require_method(
          "GET", [&] { return handle_get_ui_config(corr_id, bus_corr); });
    case RouteKind::AuthWsTicket:
      return require_method(
          "POST", [&] { return handle_post_ws_ticket(body, corr_id); });
    case RouteKind::SettingsProfiles:
      return require_method("GET", [&] {
        return handle_get_settings_profiles(corr_id, bus_corr);
      });
    case RouteKind::SettingsProfileUse:
      return require_method("POST", [&] {
        return handle_post_settings_profile_use(body, corr_id, bus_corr);
      });
    case RouteKind::SettingsProfileSave:
      return require_method("POST", [&] {
        return handle_post_settings_profile_save(body, corr_id, bus_corr);
      });
    case RouteKind::SettingsProfileDelete:
      return require_method("POST", [&] {
        return handle_post_settings_profile_delete(body, corr_id, bus_corr);
      });
    case RouteKind::NotFound:
      return transport_error_response(tx::TransportErrorCode::NotFound,
                                      "Unknown API route: " + std::string(path),
                                      corr_id);
  }
  return transport_error_response(tx::TransportErrorCode::NotFound,
                                  "Unknown API route", corr_id);
}

HttpResponse ApiDispatcher::handle_get_status(std::string_view corr_id,
                                              ws::CorrelationId bus_corr) {
  auto hw_res = bus_.send_request<hw::HardwareStatusSnapshot>(
      hw::GetHardwareStatus{}, make_cmd_options(bus_corr),
      config_.metadata_timeout);
  if (!hw_res.has_value()) {
    return error_response(map_bus_error(hw_res.error(), "hardware"), corr_id);
  }

  const double uptime_s =
      std::max(0.0, std::chrono::duration<double>(now() - started_at_).count());
  const std::size_t active_ws = config_.active_ws_clients_provider
                                    ? config_.active_ws_clients_provider()
                                    : 0U;
  std::string app_status_json = config_.app_status_json_provider
                                    ? config_.app_status_json_provider()
                                    : std::string{};

  StatusResponseInput input{
      .node_id = resolved_node_id_,
      .version = config_.version,
      .uptime_s = uptime_s,
      .hardware = std::move(*hw_res),
      .transport_mode = auth_.mode(),
      .auth_required = auth_.auth_required(),
      .active_ws_clients = active_ws,
      .app_status_json = std::move(app_status_json),
      .config_state = std::nullopt,
  };
  // The status is worth having without it.
  if (auto state = bus_.send_request<ws::systems::config::ConfigStateSnapshot>(
          ws::systems::config::GetConfigState{}, make_cmd_options(bus_corr),
          config_.metadata_timeout);
      state.has_value()) {
    input.config_state = *std::move(state);
  }
  return json_ok(build_status_response_json(input), corr_id);
}

HttpResponse ApiDispatcher::handle_get_capabilities(
    std::string_view corr_id, ws::CorrelationId bus_corr) {
  auto caps_res = bus_.send_request<hw::DeviceCapabilities>(
      hw::GetCapabilities{}, make_cmd_options(bus_corr),
      config_.metadata_timeout);
  if (!caps_res.has_value()) {
    return error_response(map_bus_error(caps_res.error(), "hardware"), corr_id);
  }

  auto limits_res = bus_.send_request<acq::GetAcquisitionLimits::Response>(
      acq::GetAcquisitionLimits{}, make_cmd_options(bus_corr),
      config_.metadata_timeout);
  if (!limits_res.has_value()) {
    return error_response(map_bus_error(limits_res.error(), "acquisition"),
                          corr_id);
  }

  auto plugins_res = bus_.send_request<an::ListPlugins::Response>(
      an::ListPlugins{}, make_cmd_options(bus_corr), config_.metadata_timeout);
  if (!plugins_res.has_value()) {
    return error_response(map_bus_error(plugins_res.error(), "analysis"),
                          corr_id);
  }

  return json_ok(build_capabilities_response_json(resolved_node_id_, *caps_res,
                                                  *limits_res, *plugins_res),
                 corr_id);
}

HttpResponse ApiDispatcher::handle_get_config(std::string_view corr_id,
                                              ws::CorrelationId bus_corr) {
  auto hw_res = bus_.send_request<hw::HardwareStatusSnapshot>(
      hw::GetHardwareStatus{}, make_cmd_options(bus_corr),
      config_.metadata_timeout);
  if (!hw_res.has_value()) {
    return error_response(map_bus_error(hw_res.error(), "hardware"), corr_id);
  }
  return json_ok(build_hardware_config_response_json(hw_res->config_revision,
                                                     hw_res->active_config),
                 corr_id);
}

HttpResponse ApiDispatcher::handle_put_config(std::string_view query,
                                              std::string_view body,
                                              std::string_view corr_id,
                                              ws::CorrelationId bus_corr) {
  bool dry_run = false;
  auto q_res = parse_query_params(query);
  if (!q_res.has_value()) {
    return error_response(map_transport_error(q_res.error()), corr_id);
  }
  for (const auto& [k, v] : *q_res) {
    if (k != "dry_run") {
      return transport_error_response(
          tx::TransportErrorCode::BadRequest,
          "Unknown query parameter '" + k + "' on PUT /api/v1/config", corr_id);
    }
    if (v == "true" || v == "1") {
      dry_run = true;
    } else if (v == "false" || v == "0") {
      dry_run = false;
    } else {
      return transport_error_response(
          tx::TransportErrorCode::BadRequest,
          "Query parameter 'dry_run' must be 'true' or 'false'", corr_id);
    }
  }

  auto req_res = parse_update_hardware_config_request(body);
  if (!req_res.has_value()) {
    return error_response(map_transport_error(req_res.error()), corr_id);
  }

  if (dry_run) {
    auto bus_res = bus_.send_request<
        hw::HardwareResult<hw::HardwareConfigOperationResult>>(
        hw::ValidateHardwareConfig{
            .config = std::move(req_res->config),
            .expected_config_revision = req_res->expected_config_revision,
        },
        make_cmd_options(bus_corr), config_.metadata_timeout);
    if (!bus_res.has_value()) {
      return error_response(map_bus_error(bus_res.error(), "hardware"),
                            corr_id);
    }
    if (!bus_res->has_value()) {
      return error_response(map_hardware_error(bus_res->error()), corr_id);
    }
    return json_ok(build_update_hardware_config_response_json(**bus_res),
                   corr_id);
  }

  // Expire slightly before our own wait does, so a request answered with a
  // timeout is not applied once the running capture finishes.
  const auto not_after =
      std::chrono::steady_clock::now() + (config_.metadata_timeout * 9 / 10);
  auto bus_res =
      bus_.send_request<hw::HardwareResult<hw::HardwareConfigOperationResult>>(
          hw::ApplyHardwareConfig{
              .config = std::move(req_res->config),
              .expected_config_revision = req_res->expected_config_revision,
              .holder_id = std::move(req_res->holder_id),
              .not_after = not_after,
          },
          make_cmd_options(bus_corr), config_.metadata_timeout);
  if (!bus_res.has_value()) {
    if (bus_res.error().code == ws::BusErrorCode::Timeout) {
      return error_response(internal::busy_hardware_error("GET /api/v1/config"),
                            corr_id);
    }
    return error_response(map_bus_error(bus_res.error(), "hardware"), corr_id);
  }
  if (!bus_res->has_value()) {
    // Dropped as too late: the capture ended just before our own wait did.
    if (bus_res->error().code == hw::HardwareErrorCode::QueueFull &&
        std::chrono::steady_clock::now() >= not_after) {
      return error_response(internal::busy_hardware_error("GET /api/v1/config"),
                            corr_id);
    }
    return error_response(map_hardware_error(bus_res->error()), corr_id);
  }
  return json_ok(build_update_hardware_config_response_json(**bus_res),
                 corr_id);
}

HttpResponse ApiDispatcher::handle_get_lock(std::string_view corr_id,
                                            ws::CorrelationId bus_corr) {
  auto hw_res = bus_.send_request<hw::HardwareStatusSnapshot>(
      hw::GetHardwareStatus{}, make_cmd_options(bus_corr),
      config_.metadata_timeout);
  if (!hw_res.has_value()) {
    return error_response(map_bus_error(hw_res.error(), "hardware"), corr_id);
  }
  return json_ok(serialize_lease_status(hw_res->lease), corr_id);
}

HttpResponse ApiDispatcher::handle_post_lock(std::string_view body,
                                             std::string_view corr_id,
                                             ws::CorrelationId bus_corr) {
  auto parsed = parse_lock_request(body);
  if (!parsed.has_value()) {
    return error_response(map_transport_error(parsed.error()), corr_id);
  }

  if (parsed->action == LockAction::Release) {
    auto bus_res =
        bus_.send_request<hw::HardwareResult<hw::LeaseOperationResult>>(
            hw::ReleaseLease{.holder_id = std::move(parsed->holder_id)},
            make_cmd_options(bus_corr), config_.metadata_timeout);
    if (!bus_res.has_value()) {
      return error_response(map_bus_error(bus_res.error(), "hardware"),
                            corr_id);
    }
    if (!bus_res->has_value()) {
      return error_response(map_hardware_error(bus_res->error()), corr_id);
    }
    return json_ok(build_lock_response_json(**bus_res), corr_id);
  }

  auto bus_res =
      bus_.send_request<hw::HardwareResult<hw::LeaseOperationResult>>(
          hw::AcquireLease{
              .holder_id = std::move(parsed->holder_id),
              .ws_client_id = std::move(parsed->ws_client_id),
              .renew_only = (parsed->action == LockAction::Renew),
          },
          make_cmd_options(bus_corr), config_.metadata_timeout);
  if (!bus_res.has_value()) {
    return error_response(map_bus_error(bus_res.error(), "hardware"), corr_id);
  }
  if (!bus_res->has_value()) {
    return error_response(map_hardware_error(bus_res->error()), corr_id);
  }
  return json_ok(build_lock_response_json(**bus_res), corr_id);
}

HttpResponse ApiDispatcher::handle_post_lock_force_release(
    std::string_view body, std::string_view corr_id,
    ws::CorrelationId bus_corr) {
  auto reason = parse_optional_reason_request(body);
  if (!reason.has_value()) {
    return error_response(map_transport_error(reason.error()), corr_id);
  }
  auto bus_res =
      bus_.send_request<hw::HardwareResult<hw::LeaseOperationResult>>(
          hw::ForceReleaseLease{.reason = std::move(*reason)},
          make_cmd_options(bus_corr), config_.metadata_timeout);
  if (!bus_res.has_value()) {
    return error_response(map_bus_error(bus_res.error(), "hardware"), corr_id);
  }
  if (!bus_res->has_value()) {
    return error_response(map_hardware_error(bus_res->error()), corr_id);
  }
  return json_ok(build_lock_response_json(**bus_res), corr_id);
}

HttpResponse ApiDispatcher::handle_post_hardware_release(
    std::string_view body, std::string_view corr_id,
    ws::CorrelationId bus_corr) {
  auto request = parse_lifecycle_request(body);
  if (!request.has_value()) {
    return error_response(map_transport_error(request.error()), corr_id);
  }
  auto bus_res =
      bus_.send_request<hw::HardwareResult<hw::HardwareLifecycleResult>>(
          hw::ReleaseHardware{.reason = std::move(request->reason),
                              .holder_id = std::move(request->holder_id)},
          make_cmd_options(bus_corr), config_.metadata_timeout);
  if (!bus_res.has_value()) {
    return error_response(map_bus_error(bus_res.error(), "hardware"), corr_id);
  }
  if (!bus_res->has_value()) {
    return error_response(map_hardware_error(bus_res->error()), corr_id);
  }
  return json_ok(build_hardware_lifecycle_response_json(**bus_res), corr_id);
}

HttpResponse ApiDispatcher::handle_post_hardware_acquire(
    std::string_view body, std::string_view corr_id,
    ws::CorrelationId bus_corr) {
  auto request = parse_lifecycle_request(body);
  if (!request.has_value()) {
    return error_response(map_transport_error(request.error()), corr_id);
  }
  auto bus_res =
      bus_.send_request<hw::HardwareResult<hw::HardwareLifecycleResult>>(
          hw::AcquireHardware{.reason = std::move(request->reason),
                              .holder_id = std::move(request->holder_id)},
          make_cmd_options(bus_corr), config_.metadata_timeout);
  if (!bus_res.has_value()) {
    return error_response(map_bus_error(bus_res.error(), "hardware"), corr_id);
  }
  if (!bus_res->has_value()) {
    return error_response(map_hardware_error(bus_res->error()), corr_id);
  }
  return json_ok(build_hardware_lifecycle_response_json(**bus_res), corr_id);
}

HttpResponse ApiDispatcher::handle_get_ui_config(std::string_view corr_id,
                                                 ws::CorrelationId bus_corr) {
  auto bus_res = bus_.send_request<cfg::UiConfigSnapshot>(
      cfg::GetUiConfig{}, make_cmd_options(bus_corr), config_.metadata_timeout);
  if (!bus_res.has_value()) {
    return error_response(map_bus_error(bus_res.error(), "config"), corr_id);
  }
  return json_ok(build_ui_config_response_json(*bus_res), corr_id);
}

HttpResponse ApiDispatcher::handle_post_ws_ticket(std::string_view body,
                                                  std::string_view corr_id) {
  if (auto valid = validate_empty_object_request(body); !valid.has_value()) {
    return error_response(map_transport_error(valid.error()), corr_id);
  }
  auto ticket = auth_.issue_ws_ticket();
  if (!ticket.has_value()) {
    return error_response(map_transport_error(ticket.error()), corr_id);
  }
  return json_ok(build_ws_ticket_response_json(*ticket), corr_id);
}

}  // namespace ws::details::transport
