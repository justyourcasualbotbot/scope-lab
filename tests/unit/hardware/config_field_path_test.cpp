// Which field of a refused AcquisitionConfig the error names.

#include <systems/hardware/hardware_types.h>

#include <catch2/catch_test_macros.hpp>
#include <cstddef>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "details/common/error_field_path.h"
#include "details/systems/hardware/device_profile.h"
#include "details/systems/hardware/mock_capabilities.h"

namespace {

using namespace ws::systems::hardware;  // NOLINT(google-build-using-namespace)
using ws::details::common::field_path_of;
using Edit = std::function<void(AcquisitionConfig&)>;
using Path = std::optional<std::string>;

struct Refusal {
  Edit edit;
  Path path;
};

void check_all(const std::vector<Refusal>& refusals,
               const DeviceCapabilities& caps) {
  for (std::size_t i = 0; i < refusals.size(); ++i) {
    AcquisitionConfig config = default_acquisition_config();
    refusals[i].edit(config);
    const auto result =
        detail::validate_config_against_capabilities(config, caps);
    CAPTURE(i, refusals[i].path.value_or("(none)"));
    REQUIRE(!result.has_value());
    CHECK(result.error().code == HardwareErrorCode::ConfigInvalid);
    CHECK(field_path_of(result.error()) == refusals[i].path);
  }
}

}  // namespace

TEST_CASE("A refused config names the field that is wrong",
          "[hardware][validation][field_path]") {
  const DeviceCapabilities caps = detail::make_ps5444d_live_capabilities();
  const double nan = std::numeric_limits<double>::quiet_NaN();
  check_all(
      {
          {[](auto& c) { c.num_samples = 0; }, "num_samples"},
          {[](auto& c) { c.sample_rate_hz = 0.0; }, "sample_rate_hz"},
          {[](auto& c) { c.sample_rate_hz = 5.0e9; }, "sample_rate_hz"},
          {[](auto& c) { c.pre_trigger_ratio = 1.5; }, "pre_trigger_ratio"},
          {[](auto& c) { c.channels[1].range_mv = 3; }, "channels[1].range_mv"},
          {[](auto& c) { c.channels[2].bandwidth_limit_mhz = 7; },
           "channels[2].bandwidth_limit_mhz"},
          {[&](auto& c) { c.channels[3].offset_v = nan; },
           "channels[3].offset_v"},
          // The index is the place in the request, not the channel.
          {[](auto& c) {
             std::swap(c.channels[0], c.channels[3]);
             c.channels[0].range_mv = 3;
           },
           "channels[0].range_mv"},
          {[](auto& c) { c.digital_ports[1].threshold_v = 9.0; },
           "digital_ports[1].threshold_v"},
          {[&](auto& c) { c.trigger.threshold_v = nan; },
           "trigger.threshold_v"},
          {[](auto& c) { c.trigger.auto_trigger_ms = 60'001; },
           "trigger.auto_trigger_ms"},
          {[](auto& c) { c.trigger.digital_pin = 3; }, "trigger.digital_pin"},
          // This model has no EXT input.
          {[](auto& c) { c.trigger.source = TriggerSource::Ext; },
           "trigger.source"},
          // Only the first problem is reported.
          {[](auto& c) {
             c.trigger.auto_trigger_ms = 60'001;
             c.channels[1].range_mv = 3;
           },
           "channels[1].range_mv"},
      },
      caps);
}

TEST_CASE("No field is named when only a combination is refused",
          "[hardware][validation][field_path]") {
  check_all(
      {
          // Nothing enabled.
          {[](auto& c) { c.channels[0].enabled = false; }, std::nullopt},
          // Too many channels, or a digital port, for the resolution.
          {[](auto& c) {
             c.resolution_bits = FlexResBits::Bits16;
             c.channels[1].enabled = true;
           },
           std::nullopt},
          {[](auto& c) {
             c.resolution_bits = FlexResBits::Bits16;
             c.digital_ports[0].enabled = true;
           },
           std::nullopt},
          // The same channel twice.
          {[](auto& c) { c.channels[1].channel = AnalogChannelId::A; },
           std::nullopt},
          // The trigger source is switched off.
          {[](auto& c) { c.trigger.source = TriggerSource::B; }, std::nullopt},
      },
      detail::make_ps5444d_live_capabilities());
}

TEST_CASE("No device offers more than the longest automatic trigger time",
          "[hardware][profile]") {
  DeviceCapabilities live = detail::make_ps5444d_live_capabilities();
  live.auto_trigger_ms_max = 2 * kMaxAutoTriggerMs;
  detail::DeviceProfileData profile;
  profile.variant = live.variant;
  profile.auto_trigger_ms_max = 2 * kMaxAutoTriggerMs;
  CHECK(detail::intersect_capabilities(live, profile).auto_trigger_ms_max ==
        kMaxAutoTriggerMs);
  CHECK(
      detail::intersect_capabilities(live, std::nullopt).auto_trigger_ms_max ==
      kMaxAutoTriggerMs);
}

TEST_CASE("A device without a description offers neither EXT nor digital ports",
          "[hardware][validation][field_path]") {
  check_all(
      {
          {[](auto& c) { c.trigger.source = TriggerSource::Ext; },
           "trigger.source"},
          {[](auto& c) { c.digital_ports[1].enabled = true; },
           "digital_ports[1].enabled"},
      },
      detail::make_unknown_mock_capabilities("9999"));
}
