#ifndef SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_API_DISPATCHER_INTERNAL_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_API_DISPATCHER_INTERNAL_H_

#include <systems/acquisition/acquisition_types.h>
#include <systems/transport/transport_types.h>
#include <ws/bus/bus.h>

#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "details/common/json_helpers.h"
#include "details/systems/transport/api_dispatcher.h"
#include "details/systems/transport/api_error_mapper.h"

namespace ws::details::transport::internal {

struct QueryParam {
  std::string key;
  std::string value;
};

[[nodiscard]] inline HttpResponse json_ok(const nlohmann::json& payload,
                                          std::string_view corr_id) {
  return HttpResponse{
      .status = 200,
      .content_type = "application/json",
      .correlation_id = std::string(corr_id),
      .body = ws::details::common::dump_json_utf8_safe(payload),
      .raw_stream = std::nullopt,
  };
}

[[nodiscard]] inline HttpResponse error_response(const MappedApiError& err,
                                                 std::string_view corr_id) {
  return HttpResponse{
      .status = err.http_status,
      .content_type = "application/json",
      .correlation_id = std::string(corr_id),
      .body = ws::details::common::dump_json_utf8_safe(
          serialize_api_error(err, corr_id)),
      .raw_stream = std::nullopt,
      .error_code = err.code,
  };
}

[[nodiscard]] inline HttpResponse transport_error_response(
    ws::systems::transport::TransportErrorCode code, std::string message,
    std::string_view corr_id) {
  return error_response(
      map_transport_error(
          ws::make_error(code, std::move(message), std::string("transport"))),
      corr_id);
}

// A change of the settings waited behind a capture until it was too late.
[[nodiscard]] inline MappedApiError busy_hardware_error(
    std::string_view check_route) {
  return map_transport_error(ws::make_error(
      ws::systems::transport::TransportErrorCode::RequestTimeout,
      "Hardware is busy with a capture, so the configuration change was "
      "dropped; retry after checking " +
          std::string(check_route),
      std::string("transport")));
}

[[nodiscard]] inline HttpResponse acquisition_error_response(
    ws::systems::acquisition::AcquisitionErrorCode code, std::string message,
    std::string_view corr_id) {
  return error_response(
      map_acquisition_error(
          ws::make_error(code, std::move(message), std::string("acquisition"))),
      corr_id);
}

[[nodiscard]] inline ws::CommandOptions make_cmd_options(
    ws::CorrelationId bus_corr) {
  return ws::CommandOptions{
      .target = {},
      .correlation_id = bus_corr,
      .source = "transport",
  };
}

[[nodiscard]] std::optional<std::string> percent_decode(
    std::string_view raw, bool decode_plus_as_space = false);

[[nodiscard]] ws::systems::transport::TransportResult<std::vector<QueryParam>>
parse_query_params(std::string_view query);

}  // namespace ws::details::transport::internal

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_API_DISPATCHER_INTERNAL_H_
