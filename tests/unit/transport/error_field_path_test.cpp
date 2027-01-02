// field_path of ApiError: from the request parser and from other systems.

#include "details/common/error_field_path.h"

#include <systems/acquisition/acquisition_types.h>
#include <systems/hardware/hardware_types.h>

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>
#include <string>
#include <utility>
#include <vector>

#include "details/systems/transport/api_error_mapper.h"
#include "details/systems/transport/api_wire_json.h"

namespace {

namespace dt = ws::details::transport;
namespace acq = ws::systems::acquisition;
namespace hw = ws::systems::hardware;
using nlohmann::json;
using ws::details::common::with_field_path;

}  // namespace

TEST_CASE("A malformed config names the field in both requests",
          "[transport][field_path]") {
  const json valid =
      dt::serialize_acquisition_config(hw::default_acquisition_config());
  const std::vector<std::pair<std::string, json>> edits = {
      {"num_samples", 0},          {"trigger.threshold_v", "high"},
      {"channels[1].range_mv", 1}, {"digital_ports[0].threshold_v", 9.0},
      {"channels", "none"},        {"channels[2]", 5},
  };
  for (const auto& [path, value] : edits) {
    CAPTURE(path);
    json config = valid;
    std::string pointer = "/";
    for (const char c : path) {
      if (c == '.' || c == '[') {
        pointer += '/';
      } else if (c != ']') {
        pointer += c;
      }
    }
    config[json::json_pointer(pointer)] = value;
    const std::string body = json{{"config", config}}.dump();

    const auto update = dt::parse_update_hardware_config_request(body);
    REQUIRE(!update.has_value());
    const auto wire =
        dt::serialize_api_error(dt::map_transport_error(update.error()), "c-1");
    CHECK(wire.at("code") == "BadRequest");
    CHECK(wire.value("field_path", "") == path);

    const auto capture = dt::parse_capture_request(body);
    REQUIRE(!capture.has_value());
    CHECK(dt::map_transport_error(capture.error()).field_path == path);
  }

  // A missing field is named too; the config as a whole has no name.
  json incomplete = valid;
  incomplete["trigger"].erase("mode");
  const auto missing = dt::parse_acquisition_config_json(incomplete);
  REQUIRE(!missing.has_value());
  CHECK(dt::map_transport_error(missing.error()).field_path == "trigger.mode");

  // An unknown field is not: its name could be the path of another field.
  for (const char* where : {"", "/trigger", "/channels/1"}) {
    CAPTURE(where);
    json unknown = valid;
    unknown[json::json_pointer(where)]["channels[0].range_mv"] = 1;
    const auto refused = dt::parse_acquisition_config_json(unknown);
    REQUIRE(!refused.has_value());
    CHECK(!dt::map_transport_error(refused.error()).field_path.has_value());
  }

  const auto whole = dt::parse_acquisition_config_json(json(1));
  REQUIRE(!whole.has_value());
  CHECK(!dt::serialize_api_error(dt::map_transport_error(whole.error()), "c-1")
             .contains("field_path"));
}

TEST_CASE("field_path survives the way through a capture",
          "[transport][field_path]") {
  const auto refused = with_field_path(
      ws::make_error(acq::AcquisitionErrorCode::InvalidViewport, "no"),
      "channels[1].range_mv");
  const auto upstream =
      dt::map_capture_error({.error = refused,
                             .upstream_domain = "hardware",
                             .upstream_code = "ConfigInvalid"});
  CHECK(upstream.code == "ConfigInvalid");
  CHECK(upstream.field_path == "channels[1].range_mv");
  CHECK(dt::map_capture_error(acq::CaptureError::from_acquisition(refused))
            .field_path == "channels[1].range_mv");
}
