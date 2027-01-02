// /api/v1/settings-profiles: named oscilloscope settings, kept by ConfigSystem.

#include <systems/config/config_types.h>

#include <chrono>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>

#include "details/systems/transport/api_dispatcher.h"
#include "details/systems/transport/api_dispatcher_internal.h"
#include "details/systems/transport/api_error_mapper.h"
#include "details/systems/transport/api_wire_json.h"

namespace ws::details::transport {

namespace {

using internal::error_response;
using internal::json_ok;
using internal::make_cmd_options;
namespace cfg = ws::systems::config;
namespace hw = ws::systems::hardware;

[[nodiscard]] MappedApiError map_failure(
    const cfg::SettingsProfileFailure& failure) {
  return std::visit(
      [](const auto& error) {
        using Error = std::decay_t<decltype(error)>;
        if constexpr (std::is_same_v<Error, cfg::SettingsProfileError>) {
          return map_settings_profile_error(error);
        } else if constexpr (std::is_same_v<Error, hw::HardwareError>) {
          return map_hardware_error(error);
        } else {
          if (error.code == ws::BusErrorCode::Timeout) {
            return internal::busy_hardware_error(
                "GET /api/v1/settings-profiles");
          }
          return map_bus_error(error, "hardware");
        }
      },
      failure);
}

}  // namespace

HttpResponse ApiDispatcher::handle_get_settings_profiles(
    std::string_view corr_id, ws::CorrelationId bus_corr) {
  const auto list = bus_.send_request<cfg::ListSettingsProfiles::Response>(
      cfg::ListSettingsProfiles{}, make_cmd_options(bus_corr),
      config_.metadata_timeout);
  if (!list.has_value()) {
    return error_response(map_bus_error(list.error(), "config"), corr_id);
  }
  return json_ok(build_settings_profile_list_response_json(*list), corr_id);
}

template <typename Request>
HttpResponse ApiDispatcher::change_settings_profiles(
    ws::systems::transport::TransportResult<Request> request,
    std::string_view corr_id, ws::CorrelationId bus_corr) {
  if (!request.has_value()) {
    return error_response(map_transport_error(request.error()), corr_id);
  }
  // As for PUT /config. ConfigSystem waits up to 2 s longer for a driver that
  // has started. Waiting twice as long here covers that and the disk, so that a
  // change that was made is hardly ever answered with a timeout.
  request->not_after =
      std::chrono::steady_clock::now() + (config_.metadata_timeout * 9 / 10);
  const auto reply = bus_.send_request<cfg::SettingsProfileResult>(
      *std::move(request), make_cmd_options(bus_corr),
      config_.metadata_timeout * 2);
  if (!reply.has_value()) {
    return error_response(map_bus_error(reply.error(), "config"), corr_id);
  }
  if (!reply->has_value()) {
    return error_response(map_failure(reply->error()), corr_id);
  }
  return json_ok(build_settings_profile_change_response_json(**reply), corr_id);
}

HttpResponse ApiDispatcher::handle_post_settings_profile_use(
    std::string_view body, std::string_view corr_id,
    ws::CorrelationId bus_corr) {
  return change_settings_profiles(parse_use_settings_profile_request(body),
                                  corr_id, bus_corr);
}

HttpResponse ApiDispatcher::handle_post_settings_profile_save(
    std::string_view body, std::string_view corr_id,
    ws::CorrelationId bus_corr) {
  return change_settings_profiles(parse_save_settings_profile_request(body),
                                  corr_id, bus_corr);
}

HttpResponse ApiDispatcher::handle_post_settings_profile_delete(
    std::string_view body, std::string_view corr_id,
    ws::CorrelationId bus_corr) {
  return change_settings_profiles(parse_delete_settings_profile_request(body),
                                  corr_id, bus_corr);
}

}  // namespace ws::details::transport
