#include <systems/acquisition/acquisition_types.h>
#include <systems/analysis/analysis_types.h>
#include <systems/config/config_types.h>
#include <systems/hardware/hardware_types.h>
#include <systems/transport/transport_types.h>
#include <ws/bus/bus.h>

#include <array>
#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <limits>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "details/common/hardware_config_json.h"
#include "details/systems/transport/api_dispatcher.h"
#include "details/systems/transport/api_error_mapper.h"
#include "details/systems/transport/api_wire_json.h"
#include "details/systems/transport/auth_middleware.h"
#include "details/systems/transport/binary_ws_codec.h"

namespace {

namespace acq = ws::systems::acquisition;
namespace an = ws::systems::analysis;
namespace cfg = ws::systems::config;
namespace hw = ws::systems::hardware;
namespace tx = ws::systems::transport;
namespace dt = ws::details::transport;

// Deterministic controllable monotonic clock for ticket TTL and uptime tests.
class FakeClock {
 public:
  explicit FakeClock(std::int64_t initial_s = 1000) noexcept
      : now_(std::chrono::steady_clock::time_point(
            std::chrono::seconds(initial_s))) {}

  [[nodiscard]] std::chrono::steady_clock::time_point now() const noexcept {
    return now_;
  }

  void advance(std::chrono::seconds delta) noexcept { now_ += delta; }

  [[nodiscard]] dt::ClockNowFn fn() const {
    return [this]() noexcept { return now(); };
  }

 private:
  std::chrono::steady_clock::time_point now_;
};

[[nodiscard]] std::vector<std::byte> read_binary_file(
    const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary | std::ios::ate);
  REQUIRE(in.is_open());
  const auto sz = in.tellg();
  REQUIRE(sz >= 0);
  in.seekg(0, std::ios::beg);
  std::vector<std::byte> out(static_cast<std::size_t>(sz));
  if (sz > 0) {
    in.read(reinterpret_cast<char*>(out.data()), sz);
    REQUIRE(in.good());
  }
  return out;
}

[[nodiscard]] std::string read_text_file(const std::filesystem::path& path) {
  std::ifstream in(path);
  REQUIRE(in.is_open());
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

[[nodiscard]] hw::HardwareStatusSnapshot make_golden_hw_status() {
  hw::HardwareStatusSnapshot snap;
  snap.state = hw::HardwareState::Previewing;
  snap.driver_kind = hw::DriverKind::Mock;
  snap.profile_id = "picoscope_5444d_mso";
  snap.variant = "5444D MSO";
  snap.profile_matched = true;
  snap.config_revision = 3;
  snap.active_config = hw::default_acquisition_config();
  snap.lease = hw::LeaseStatus{
      .mode = hw::ControlMode::Observe,
      .holder_id = std::nullopt,
      .ws_client_id = std::nullopt,
      .acquired_at_ns = 0,
      .expires_at_ns = 0,
      .remaining_s = 0.0,
  };
  return snap;
}

[[nodiscard]] hw::DeviceCapabilities make_golden_capabilities() {
  hw::DeviceCapabilities caps;
  caps.profile_id = "picoscope_5444d_mso";
  caps.variant = "5444D MSO";
  caps.display_name = "PicoScope 5444D MSO";
  caps.driver_family = "ps5000a";
  caps.driver_kind = hw::DriverKind::Mock;
  caps.profile_matched = true;
  caps.bandwidth_mhz = 200.0;
  caps.analog_channel_count = 4;
  caps.couplings = {hw::Coupling::Dc, hw::Coupling::Ac};
  caps.voltage_ranges_mv = {10,   20,   50,   100,   200,  500,
                            1000, 2000, 5000, 10000, 20000};
  caps.probe_attenuations = {hw::ProbeAttenuation::X1,
                             hw::ProbeAttenuation::X10,
                             hw::ProbeAttenuation::X100};
  caps.resolution_modes = {
      hw::ResolutionModeCapabilities{
          .resolution_bits = hw::FlexResBits::Bits8,
          .max_analog_channels = 4,
          .digital_ports_allowed = true,
          .max_sample_rate_hz_by_channels = {1'000'000'000.0, 500'000'000.0,
                                             250'000'000.0, 250'000'000.0},
          .max_buffer_samples = 512'000'000,
      },
      hw::ResolutionModeCapabilities{
          .resolution_bits = hw::FlexResBits::Bits12,
          .max_analog_channels = 4,
          .digital_ports_allowed = true,
          .max_sample_rate_hz_by_channels = {500'000'000.0, 250'000'000.0,
                                             125'000'000.0, 125'000'000.0},
          .max_buffer_samples = 256'000'000,
      },
      hw::ResolutionModeCapabilities{
          .resolution_bits = hw::FlexResBits::Bits14,
          .max_analog_channels = 4,
          .digital_ports_allowed = false,
          .max_sample_rate_hz_by_channels = {125'000'000.0, 125'000'000.0,
                                             125'000'000.0, 125'000'000.0},
          .max_buffer_samples = 256'000'000,
      },
      hw::ResolutionModeCapabilities{
          .resolution_bits = hw::FlexResBits::Bits15,
          .max_analog_channels = 2,
          .digital_ports_allowed = false,
          .max_sample_rate_hz_by_channels = {125'000'000.0, 125'000'000.0, 0.0,
                                             0.0},
          .max_buffer_samples = 256'000'000,
      },
      hw::ResolutionModeCapabilities{
          .resolution_bits = hw::FlexResBits::Bits16,
          .max_analog_channels = 1,
          .digital_ports_allowed = false,
          .max_sample_rate_hz_by_channels = {62'500'000.0, 0.0, 0.0, 0.0},
          .max_buffer_samples = 256'000'000,
      },
  };
  caps.digital_mso_supported = true;
  caps.digital_channel_count = 16;
  caps.digital_ports = {
      hw::DigitalPortDescriptor{
          .id = hw::DigitalPortId::Port0,
          .bit_offset = 0,
          .pins = {"D0", "D1", "D2", "D3", "D4", "D5", "D6", "D7"},
      },
      hw::DigitalPortDescriptor{
          .id = hw::DigitalPortId::Port1,
          .bit_offset = 8,
          .pins = {"D8", "D9", "D10", "D11", "D12", "D13", "D14", "D15"},
      },
  };
  caps.logic_threshold_min_v = -5.0;
  caps.logic_threshold_max_v = 5.0;
  caps.logic_threshold_default_v = 1.5;
  caps.digital_max_sample_rate_hz = 500'000'000.0;
  caps.trigger_sources = {hw::TriggerSource::A,     hw::TriggerSource::B,
                          hw::TriggerSource::C,     hw::TriggerSource::D,
                          hw::TriggerSource::Port0, hw::TriggerSource::Port1};
  caps.trigger_modes = {hw::TriggerMode::Auto, hw::TriggerMode::Normal,
                        hw::TriggerMode::Single, hw::TriggerMode::None};
  caps.trigger_directions = {hw::TriggerDirection::Rising,
                             hw::TriggerDirection::Falling,
                             hw::TriggerDirection::Either};
  caps.awg_present = true;
  return caps;
}

[[nodiscard]] std::vector<an::PluginDescriptor> make_golden_plugins() {
  return {
      an::PluginDescriptor{
          .id = "basic_voltage",
          .kind = an::PluginKind::Measurement,
          .version = "0.1.0",
          .compiled = true,
          .enabled = true,
          .description =
              "Basic analog voltage statistics (Vmin, Vmax, Vpp, Vmean, Vrms, "
              "clipping)",
          .params_schema_json =
              R"({"type":"object","required":["channel"],"properties":{"channel":{"type":"string","enum":["A","B","C","D"]}},"additionalProperties":false})",
      },
      an::PluginDescriptor{
          .id = "timing_edges",
          .kind = an::PluginKind::Measurement,
          .version = "0.1.0",
          .compiled = true,
          .enabled = true,
          .description =
              "Edge-based frequency, period, duty cycle, pulse width, and "
              "rise/fall time measurements",
          .params_schema_json =
              R"({"type":"object","required":["channel"],"properties":{"channel":{"type":"string","enum":["A","B","C","D"]}},"additionalProperties":false})",
      },
      an::PluginDescriptor{
          .id = "gpio_events",
          .kind = an::PluginKind::Measurement,
          .version = "0.1.0",
          .compiled = true,
          .enabled = true,
          .description =
              "16-channel MSO digital pin transition counts, activity masks, "
              "and duty cycles",
          .params_schema_json =
              R"({"type":"object","properties":{"ports":{"type":"array","items":{"type":"string","enum":["PORT0","PORT1"]}}},"additionalProperties":false})",
      },
  };
}

[[nodiscard]] std::vector<std::byte> encode_golden_scpf_frame() {
  static constexpr std::array<std::int16_t, 4> kChAMin = {-16384, -8192, 0,
                                                          -32512};
  static constexpr std::array<std::int16_t, 4> kChAMax = {8192, 16384, 32512,
                                                          4096};
  static constexpr std::array<std::int16_t, 4> kChCMin = {-512, -256, 128,
                                                          -1024};
  static constexpr std::array<std::int16_t, 4> kChCMax = {512, 256, 1024, -128};
  static constexpr std::array<std::uint16_t, 4> kDigLow = {0x0103U, 0x0101U,
                                                           0x0002U, 0x0000U};
  static constexpr std::array<std::uint16_t, 4> kDigHigh = {0x0001U, 0x0002U,
                                                            0x0103U, 0x0103U};
  static constexpr std::array<std::uint16_t, 4> kDigToggle = {0x0001U, 0x0000U,
                                                              0x0103U, 0x0000U};

  const std::array<dt::BinaryAnalogChannelInput, 2> channels = {
      dt::BinaryAnalogChannelInput{
          .scale =
              dt::BinaryChannelScaleRecord{
                  .volts_per_count = 0.0001220703125F,  // 2^-13
                  .offset_volts = 0.0F,
                  .clip_low = -32512,
                  .clip_high = 32512,
                  .channel_index = 0,
                  .probe_attenuation = 1,
                  .channel_flags = dt::kChannelFlagClipped,
                  .reserved = 0,
              },
          .min_raw = kChAMin,
          .max_raw = kChAMax,
      },
      dt::BinaryAnalogChannelInput{
          .scale =
              dt::BinaryChannelScaleRecord{
                  .volts_per_count = 0.001953125F,  // 2^-9
                  .offset_volts = -0.25F,
                  .clip_low = -32512,
                  .clip_high = 32512,
                  .channel_index = 2,
                  .probe_attenuation = 10,
                  .channel_flags = dt::kChannelFlagAcCoupled,
                  .reserved = 0,
              },
          .min_raw = kChCMin,
          .max_raw = kChCMax,
      },
  };

  const dt::BinaryEnvelopeFrameInput input{
      .frame_kind = dt::BinaryFrameKind::CaptureEnvelope,
      .digital_mask = 0x0103U,
      .flags = static_cast<std::uint16_t>(dt::kFrameFlagClippedAny |
                                          dt::kFrameFlagTriggerFired),
      .bin_count = 4,
      .capture_id_hash = dt::fnv1a_64("cap-fixture-0001"),
      .t_start_ns = -10'000,
      .t_end_ns = 30'000,
      .analog_channels = channels,
      .digital =
          dt::BinaryDigitalEnvelopeInput{
              .low_mask = kDigLow,
              .high_mask = kDigHigh,
              .toggle_mask = kDigToggle,
          },
  };

  std::vector<std::byte> bytes;
  auto res = dt::encode_binary_envelope_frame(input, bytes);
  REQUIRE(res.has_value());
  REQUIRE(*res == 128U);
  return bytes;
}

[[nodiscard]] acq::CaptureSummary make_sample_capture_summary(
    std::string id = "cap-20261223-0001",
    std::optional<std::string> req_id = std::nullopt,
    bool deduplicated = false) {
  acq::SampleMetadata meta;
  meta.capture_id = id;
  meta.captured_at_ns = 1'734'950'000'000'000'000ULL;
  meta.sample_rate_hz = 10'000'000.0;
  meta.sample_interval_ns = 100.0;
  meta.num_samples = 4096;
  meta.trigger_index = 1024;
  meta.t_start_ns = -102'400;
  meta.t_end_ns = 307'100;
  meta.resolution_bits = 12;
  meta.trigger_fired = true;
  meta.analog_scales = {
      acq::ChannelScale{
          .channel = acq::kChannelA,
          .volts_per_count = 2.0 / 32512.0,
          .offset_volts = 0.0,
          .range_mv = 2000,
          .probe_attenuation = 1,
          .coupling = acq::SignalCoupling::Dc,
          .clip_low = -32512,
          .clip_high = 32512,
      },
  };
  meta.enabled_digital_ports = {acq::kDigitalPort0};

  return acq::CaptureSummary{
      .capture_id = std::move(id),
      .request_id = std::move(req_id),
      .deduplicated = deduplicated,
      .config_revision = 3,
      .metadata = std::move(meta),
      .analog_stats =
          {
              acq::AnalogStats{
                  .channel = acq::kChannelA,
                  .min_v = -1.0,
                  .max_v = 1.0,
                  .mean_v = 0.0,
                  .clipped = false,
              },
          },
      .digital_summary =
          {
              acq::DigitalPortSummary{
                  .port = acq::kDigitalPort0,
                  .transition_count = 16,
                  .active_pin_mask = 0x03U,
              },
          },
      .persisted = true,
      .in_ram = true,
  };
}

// Lightweight standalone ws::Bus test harness with mock handlers (zero sockets,
// zero sibling systems required).
struct MockBusHarness {
  ws::Bus bus;
  std::shared_ptr<ws::Endpoint> ep;
  std::vector<ws::SubscriptionHandle> handles;

  hw::HardwareStatusSnapshot hw_status = make_golden_hw_status();
  hw::DeviceCapabilities caps = make_golden_capabilities();
  acq::AcquisitionLimits limits{};
  std::vector<an::PluginDescriptor> plugins = make_golden_plugins();
  cfg::UiConfigSnapshot ui_cfg{};

  // Injectable failure / observation hooks
  std::optional<hw::HardwareError> force_apply_error;
  std::optional<acq::CaptureError> force_capture_error;
  std::optional<an::AnalyzeError> force_analyze_error;
  std::optional<acq::AcquisitionError> force_metadata_error;
  bool last_validate_called = false;
  bool last_apply_called = false;
  bool last_slice_called = false;
  bool last_envelope_called = false;
  std::string last_slice_source_tool;
  acq::RawCapturePart last_raw_part = acq::RawCapturePart::Bin;
  std::string last_lock_action;
  std::string last_lifecycle_reason;
  std::optional<std::string> last_lifecycle_holder;

  MockBusHarness() {
    auto ep_res = bus.create_endpoint(
        ws::EndpointConfig{.name = "mock.api", .queue_capacity = 64});
    REQUIRE(ep_res.has_value());
    ep = *ep_res;
    register_hardware_handlers();
    register_acquisition_and_other_handlers();
    REQUIRE(ep->start_worker().has_value());
  }

  void register_hardware_handlers() {
    auto add = [this](auto reg) {
      REQUIRE(reg.has_value());
      handles.push_back(std::move(*reg));
    };

    add(bus.register_request_handler<hw::GetHardwareStatus>(
        ep, [this](const hw::GetHardwareStatus&) -> hw::HardwareStatusSnapshot {
          return hw_status;
        }));
    add(bus.register_request_handler<hw::GetCapabilities>(
        ep, [this](const hw::GetCapabilities&) -> hw::DeviceCapabilities {
          return caps;
        }));
    add(bus.register_request_handler<hw::ValidateHardwareConfig>(
        ep,
        [this](const hw::ValidateHardwareConfig& req)
            -> hw::HardwareResult<hw::HardwareConfigOperationResult> {
          last_validate_called = true;
          if (req.expected_config_revision.has_value() &&
              *req.expected_config_revision != hw_status.config_revision) {
            return std::unexpected(
                ws::make_error(hw::HardwareErrorCode::ConfigRevisionMismatch,
                               "Revision mismatch", "hardware"));
          }
          return hw::HardwareConfigOperationResult{
              .config_revision = hw_status.config_revision,
              .applied = false,
              .dry_run = true,
              .config = req.config,
              .warnings = {"dry-run ok"},
          };
        }));
    add(bus.register_request_handler<hw::ApplyHardwareConfig>(
        ep,
        [this](const hw::ApplyHardwareConfig& req)
            -> hw::HardwareResult<hw::HardwareConfigOperationResult> {
          last_apply_called = true;
          if (force_apply_error.has_value()) {
            return std::unexpected(*force_apply_error);
          }
          if (req.expected_config_revision.has_value() &&
              *req.expected_config_revision != hw_status.config_revision) {
            return std::unexpected(
                ws::make_error(hw::HardwareErrorCode::ConfigRevisionMismatch,
                               "Revision mismatch", "hardware"));
          }
          ++hw_status.config_revision;
          hw_status.active_config = req.config;
          return hw::HardwareConfigOperationResult{
              .config_revision = hw_status.config_revision,
              .applied = true,
              .dry_run = false,
              .config = req.config,
              .warnings = {},
          };
        }));
    add(bus.register_request_handler<hw::AcquireLease>(
        ep,
        [this](const hw::AcquireLease& req)
            -> hw::HardwareResult<hw::LeaseOperationResult> {
          last_lock_action = req.renew_only ? "renew" : "acquire";
          hw_status.lease = hw::LeaseStatus{
              .mode = hw::ControlMode::Manual,
              .holder_id = req.holder_id,
              .ws_client_id = req.ws_client_id,
              .acquired_at_ns = 1000,
              .expires_at_ns = 301'000'000'000ULL,
              .remaining_s = 300.0,
          };
          return hw::LeaseOperationResult{
              .lease = hw_status.lease,
              .config_revision = hw_status.config_revision,
          };
        }));
    add(bus.register_request_handler<hw::ReleaseLease>(
        ep,
        [this](const hw::ReleaseLease& req)
            -> hw::HardwareResult<hw::LeaseOperationResult> {
          last_lock_action = "release";
          if (hw_status.lease.holder_id.has_value() &&
              *hw_status.lease.holder_id != req.holder_id) {
            return std::unexpected(
                ws::make_error(hw::HardwareErrorCode::LeaseNotOwned,
                               "Holder does not own lease", "hardware"));
          }
          hw_status.lease = hw::LeaseStatus{.mode = hw::ControlMode::Observe};
          return hw::LeaseOperationResult{
              .lease = hw_status.lease,
              .config_revision = hw_status.config_revision,
          };
        }));
    add(bus.register_request_handler<hw::ForceReleaseLease>(
        ep,
        [this](const hw::ForceReleaseLease& req)
            -> hw::HardwareResult<hw::LeaseOperationResult> {
          last_lock_action = "force-release:" + req.reason;
          hw_status.lease = hw::LeaseStatus{.mode = hw::ControlMode::Observe};
          return hw::LeaseOperationResult{
              .lease = hw_status.lease,
              .config_revision = hw_status.config_revision,
          };
        }));
    add(bus.register_request_handler<hw::ReleaseHardware>(
        ep,
        [this](const hw::ReleaseHardware& req)
            -> hw::HardwareResult<hw::HardwareLifecycleResult> {
          last_lifecycle_reason = req.reason;
          last_lifecycle_holder = req.holder_id;
          hw_status.state = hw::HardwareState::Released;
          return hw::HardwareLifecycleResult{
              .hardware_state = hw::HardwareState::Released,
              .released = true,
              .message = "Hardware released",
          };
        }));
    add(bus.register_request_handler<hw::AcquireHardware>(
        ep,
        [this](const hw::AcquireHardware& req)
            -> hw::HardwareResult<hw::HardwareLifecycleResult> {
          last_lifecycle_reason = req.reason;
          last_lifecycle_holder = req.holder_id;
          hw_status.state = hw::HardwareState::Idle;
          return hw::HardwareLifecycleResult{
              .hardware_state = hw::HardwareState::Idle,
              .released = false,
              .message = "Hardware acquired",
          };
        }));
  }

  void register_acquisition_and_other_handlers() {
    auto add = [this](auto reg) {
      REQUIRE(reg.has_value());
      handles.push_back(std::move(*reg));
    };

    add(bus.register_request_handler<acq::GetAcquisitionLimits>(
        ep, [this](const acq::GetAcquisitionLimits&) -> acq::AcquisitionLimits {
          return limits;
        }));
    add(bus.register_request_handler<acq::RequestCapture>(
        ep,
        [this](const acq::RequestCapture& req)
            -> acq::AcquisitionResult<acq::CaptureSubmission> {
          std::promise<acq::CaptureResult> prom;
          if (force_capture_error.has_value()) {
            prom.set_value(std::unexpected(*force_capture_error));
          } else {
            prom.set_value(make_sample_capture_summary("cap-20261223-0001",
                                                       req.request_id, false));
          }
          return acq::CaptureSubmission{
              .future = prom.get_future().share(),
              .deduplicated = false,
          };
        }));
    add(bus.register_request_handler<acq::ListCaptures>(
        ep,
        [](const acq::ListCaptures&)
            -> acq::AcquisitionResult<acq::CaptureListResult> {
          acq::CaptureListItem item{
              .capture_id = "cap-20261223-0001",
              .captured_at_ns = 1'734'950'000'000'000'000ULL,
              .config_revision = 3,
              .sample_rate_hz = 10'000'000.0,
              .num_samples = 4096,
              .analog_channels = {acq::kChannelA},
              .digital_ports = {acq::kDigitalPort0},
              .persisted = true,
              .in_ram = true,
          };
          acq::CaptureListResult list;
          list.captures.reserve(3U);
          for (const char* id : {"cap-3", "cap-2", "cap-1"}) {
            item.capture_id = id;
            list.captures.push_back(item);
          }
          return list;
        }));
    add(bus.register_request_handler<acq::GetCaptureMetadata>(
        ep,
        [this](const acq::GetCaptureMetadata& req)
            -> acq::AcquisitionResult<acq::CaptureSummary> {
          if (force_metadata_error.has_value()) {
            return std::unexpected(*force_metadata_error);
          }
          return make_sample_capture_summary(req.capture_id);
        }));
    add(bus.register_request_handler<acq::GetCaptureEnvelope>(
        ep,
        [this](const acq::GetCaptureEnvelope& req)
            -> acq::AcquisitionResult<acq::EnvelopePayload> {
          last_envelope_called = true;
          return acq::EnvelopePayload{
              .capture_id = req.capture_id,
              .t_start_ns = req.t_start_ns.value_or(-10'000),
              .t_end_ns = req.t_end_ns.value_or(30'000),
              .bin_count = req.bins.value_or(2),
              .sample_rate_hz = 10'000'000.0,
              .analog =
                  {
                      acq::AnalogEnvelopeSeries{
                          .channel = acq::kChannelA,
                          .scale = acq::ChannelScale{.channel = acq::kChannelA,
                                                     .volts_per_count = 0.001,
                                                     .offset_volts = 0.0,
                                                     .range_mv = 2000,
                                                     .probe_attenuation = 1},
                          .min_v = {-1.0, -0.5},
                          .max_v = {1.0, 0.5},
                          .min_raw = {},
                          .max_raw = {},
                          .clipped = false,
                      },
                  },
              .digital_envelope = std::nullopt,
              .digital_rle = req.include_transitions
                                 ? std::vector{acq::DigitalTransition{
                                       .timestamp_ns = 0, .bitmask = 0x01U}}
                                 : std::vector<acq::DigitalTransition>{},
              .digital_rle_truncated = req.include_transitions,
          };
        }));
    add(bus.register_request_handler<acq::GetCaptureSlice>(
        ep,
        [this](const acq::GetCaptureSlice& req)
            -> acq::AcquisitionResult<acq::SliceResult> {
          last_slice_called = true;
          last_slice_source_tool = req.request.source_tool;
          return acq::SliceResult{
              .envelope =
                  acq::EnvelopePayload{
                      .capture_id = req.request.capture_id,
                      .t_start_ns = req.request.t_start_ns.value_or(-5000),
                      .t_end_ns = req.request.t_end_ns.value_or(5000),
                      .bin_count = req.request.bins.value_or(2),
                      .sample_rate_hz = 10'000'000.0,
                      .analog = {},
                      .digital_envelope = std::nullopt,
                      .digital_rle = {},
                  },
              .analog_stats = {},
              .digital_summary = {},
          };
        }));
    add(bus.register_request_handler<acq::OpenCaptureRawStream>(
        ep,
        [this](const acq::OpenCaptureRawStream& req)
            -> acq::AcquisitionResult<acq::RawCaptureStreamInfo> {
          last_raw_part = req.part;
          const bool is_json = (req.part == acq::RawCapturePart::Json);
          return acq::RawCaptureStreamInfo{
              .capture_id = req.capture_id,
              .part = req.part,
              .content_type =
                  is_json ? "application/json" : "application/octet-stream",
              .total_bytes = is_json ? 18U : 4U,
              .read_chunk = [is_json](std::uint64_t offset,
                                      std::size_t max_bytes)
                  -> acq::AcquisitionResult<acq::RawCaptureChunk> {
                const std::string payload =
                    is_json ? R"({"ok":true,"n":1})" : std::string("BIN!");
                if (offset >= payload.size()) {
                  return acq::RawCaptureChunk{
                      .offset_bytes = offset, .data = {}, .eof = true};
                }
                const std::size_t n = std::min<std::size_t>(
                    max_bytes,
                    payload.size() - static_cast<std::size_t>(offset));
                std::vector<std::uint8_t> chunk(
                    payload.begin() + static_cast<std::ptrdiff_t>(offset),
                    payload.begin() + static_cast<std::ptrdiff_t>(offset + n));
                return acq::RawCaptureChunk{
                    .offset_bytes = offset,
                    .data = std::move(chunk),
                    .eof = (offset + n >= payload.size()),
                };
              },
          };
        }));

    add(bus.register_request_handler<an::ListPlugins>(
        ep, [this](const an::ListPlugins&) -> an::ListPlugins::Response {
          return plugins;
        }));
    add(bus.register_request_handler<an::RunAnalysis>(
        ep, [this](const an::RunAnalysis& req) -> an::RunAnalysis::Response {
          if (force_analyze_error.has_value()) {
            return std::unexpected(*force_analyze_error);
          }
          return an::AnalyzeResult{
              .capture_id = req.request.capture_id,
              .plugin = req.request.plugin,
              .kind = an::PluginKind::Measurement,
              .duration_us = 123.5,
              .measurements_json = R"({"vpp":2.0,"vrms":0.707})",
              .packets = {},
              .math_output = std::nullopt,
              .warnings = {},
          };
        }));

    add(bus.register_request_handler<cfg::GetUiConfig>(
        ep, [this](const cfg::GetUiConfig&) -> cfg::UiConfigSnapshot {
          return ui_cfg;
        }));
  }

  ~MockBusHarness() {
    for (auto& h : handles) {
      h.unsubscribe();
    }
    const auto drain_res = bus.stop_and_drain();
    (void)drain_res;
  }
};

}  // namespace

TEST_CASE("AuthMiddleware fail-closed startup config validation",
          "[transport][auth]") {
  tx::TransportSettings settings;

  SECTION("rejects relay_client with UnsupportedTransportMode") {
    settings.mode = tx::TransportMode::RelayClient;
    auto res = dt::validate_transport_security_config(settings, "secret");
    REQUIRE_FALSE(res.has_value());
    CHECK(res.error().code == tx::TransportErrorCode::UnsupportedTransportMode);
  }

  SECTION("local mode rejects non-loopback bind_host") {
    settings.mode = tx::TransportMode::Local;
    settings.bind_host = "0.0.0.0";
    auto res = dt::validate_transport_security_config(settings, "");
    REQUIRE_FALSE(res.has_value());
    CHECK(res.error().code == tx::TransportErrorCode::InvalidTransportConfig);

    settings.bind_host = "::1";
    CHECK(dt::validate_transport_security_config(settings, "").has_value());
    settings.bind_host = "localhost";
    CHECK(dt::validate_transport_security_config(settings, "").has_value());
  }

  SECTION("lan mode requires token AND (TLS cert+key OR behind_tls_proxy)") {
    settings.mode = tx::TransportMode::Lan;
    settings.bind_host = "0.0.0.0";
    settings.tls_enabled = true;
    settings.tls_cert_path = "/etc/scoped/cert.pem";
    settings.tls_key_path = "/etc/scoped/key.pem";

    // Missing token -> fail closed
    auto no_tok = dt::validate_transport_security_config(settings, "");
    REQUIRE_FALSE(no_tok.has_value());
    CHECK(no_tok.error().code ==
          tx::TransportErrorCode::InvalidTransportConfig);

    // Token + TLS -> pass
    CHECK(dt::validate_transport_security_config(settings, "tok-123456")
              .has_value());

    // Token without TLS and without behind_tls_proxy -> fail closed
    settings.tls_enabled = false;
    settings.behind_tls_proxy = false;
    auto no_tls =
        dt::validate_transport_security_config(settings, "tok-123456");
    REQUIRE_FALSE(no_tls.has_value());
    CHECK(no_tls.error().code ==
          tx::TransportErrorCode::InvalidTransportConfig);

    // Token + behind_tls_proxy -> pass
    settings.behind_tls_proxy = true;
    CHECK(dt::validate_transport_security_config(settings, "tok-123456")
              .has_value());
  }

  SECTION("malformed CIDR and bad numeric bounds fail startup") {
    settings.allowed_cidrs = {"192.168.1.0/33"};
    CHECK_FALSE(
        dt::validate_transport_security_config(settings, "").has_value());

    settings.allowed_cidrs = {"not-a-cidr"};
    CHECK_FALSE(
        dt::validate_transport_security_config(settings, "").has_value());

    settings.allowed_cidrs = {"192.168.1.0/24", "fe80::/10"};
    CHECK(dt::validate_transport_security_config(settings, "").has_value());

    settings.ws_ticket_ttl_s = 4;
    CHECK_FALSE(
        dt::validate_transport_security_config(settings, "").has_value());
    settings.ws_ticket_ttl_s = 30;
    settings.ws_heartbeat_timeout_s = settings.ws_heartbeat_interval_s;
    CHECK_FALSE(
        dt::validate_transport_security_config(settings, "").has_value());
    settings.ws_heartbeat_timeout_s = 30;
    settings.max_request_body_bytes = 512;
    CHECK_FALSE(
        dt::validate_transport_security_config(settings, "").has_value());
  }
}

TEST_CASE("AuthMiddleware Bearer, CIDR, Host/Origin, UDS & single-use tickets",
          "[transport][auth]") {
  FakeClock clock(5000);
  tx::TransportSettings settings;
  settings.mode = tx::TransportMode::Lan;
  settings.bind_host = "192.168.1.10";
  settings.behind_tls_proxy = true;
  settings.ws_ticket_ttl_s = 30;
  settings.allowed_cidrs = {"192.168.1.0/24", "fd00:1234::/32"};
  settings.allowed_origins = {"https://scope.lab.local:20700"};

  auto auth_res = dt::AuthMiddleware::create(settings, "super-secret-token",
                                             20700, clock.fn());
  REQUIRE(auth_res.has_value());
  auto auth = std::move(*auth_res);
  REQUIRE(auth.auth_required());

  dt::AuthRequestMeta base{
      .channel = dt::RequestChannel::Https,
      .method = "GET",
      .path = "/api/v1/status",
      .remote_ip = "192.168.1.42",
      .host_header = "scope.lab.local:20700",
      .origin_header = "https://SCOPE.LAB.LOCAL:20700",
      .authorization_header = "Bearer super-secret-token",
      .is_public_boot_route = false,
  };
  CHECK(auth.authorize_http(base).has_value());

  SECTION("IPv4, IPv4-mapped IPv6, and IPv6 CIDR matching") {
    auto mapped_ok = base;
    mapped_ok.remote_ip = "::ffff:192.168.1.99";
    CHECK(auth.authorize_http(mapped_ok).has_value());

    auto v6_ok = base;
    v6_ok.remote_ip = "fd00:1234:abcd::5";
    CHECK(auth.authorize_http(v6_ok).has_value());

    auto outside = base;
    outside.remote_ip = "10.0.0.5";
    auto r = auth.authorize_http(outside);
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == tx::TransportErrorCode::ForbiddenCidr);

    auto mapped_outside = base;
    mapped_outside.remote_ip = "::ffff:10.0.0.5";
    auto r2 = auth.authorize_http(mapped_outside);
    REQUIRE_FALSE(r2.has_value());
    CHECK(r2.error().code == tx::TransportErrorCode::ForbiddenCidr);

    // Non-mapped IPv6 CIDRs (::/64, ::/80, ::/0) must NEVER match plain IPv4
    // or IPv4-mapped IPv6 peers, while explicit ::ffff:<v4>/prefix (>= 96)
    // must still match both representations.
    for (const std::string& non_mapped_v6 :
         std::vector<std::string>{"::/64", "::/80", "::/0"}) {
      tx::TransportSettings v6_cfg = settings;
      v6_cfg.allowed_cidrs = {non_mapped_v6};
      auto v6_auth_res = dt::AuthMiddleware::create(
          v6_cfg, "super-secret-token", 20700, clock.fn());
      REQUIRE(v6_auth_res.has_value());
      for (const std::string_view v4_ip :
           {"127.0.0.1", "192.168.1.10", "::ffff:127.0.0.1",
            "::ffff:192.168.1.10"}) {
        auto v4_req = base;
        v4_req.remote_ip = v4_ip;
        auto deny = v6_auth_res->authorize_http(v4_req);
        REQUIRE_FALSE(deny.has_value());
        CHECK(deny.error().code == tx::TransportErrorCode::ForbiddenCidr);
      }
    }

    tx::TransportSettings mapped_v6_cfg = settings;
    mapped_v6_cfg.allowed_cidrs = {"::ffff:192.168.1.0/120"};
    auto mapped_auth_res = dt::AuthMiddleware::create(
        mapped_v6_cfg, "super-secret-token", 20700, clock.fn());
    REQUIRE(mapped_auth_res.has_value());
    for (const std::string_view in_ip :
         {"192.168.1.10", "::ffff:192.168.1.10"}) {
      auto v4_in_mapped = base;
      v4_in_mapped.remote_ip = in_ip;
      CHECK(mapped_auth_res->authorize_http(v4_in_mapped).has_value());
    }
    for (const std::string_view out_ip : {"127.0.0.1", "::ffff:127.0.0.1"}) {
      auto v4_out_mapped = base;
      v4_out_mapped.remote_ip = out_ip;
      auto deny_mapped = mapped_auth_res->authorize_http(v4_out_mapped);
      REQUIRE_FALSE(deny_mapped.has_value());
      CHECK(deny_mapped.error().code == tx::TransportErrorCode::ForbiddenCidr);
    }
  }

  SECTION(
      "Host and Origin allowlist reject DNS rebinding and foreign origins") {
    auto evil_host = base;
    evil_host.host_header = "evil.com:20700";
    auto rh = auth.authorize_http(evil_host);
    REQUIRE_FALSE(rh.has_value());
    CHECK(rh.error().code == tx::TransportErrorCode::ForbiddenOrigin);

    auto bad_origin_port = base;
    bad_origin_port.origin_header = "https://scope.lab.local:20701";
    auto ro = auth.authorize_http(bad_origin_port);
    REQUIRE_FALSE(ro.has_value());
    CHECK(ro.error().code == tx::TransportErrorCode::ForbiddenOrigin);

    // Absent Origin (e.g. CLI over HTTPS) is allowed when Host & Bearer match.
    auto no_origin = base;
    no_origin.origin_header = "";
    CHECK(auth.authorize_http(no_origin).has_value());
  }

  SECTION(
      "Bearer token enforcement, public boot route bypass, and UDS bypass") {
    auto bad_tok = base;
    bad_tok.authorization_header = "Bearer wrong-token";
    auto r = auth.authorize_http(bad_tok);
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == tx::TransportErrorCode::Unauthorized);

    auto padded_tok = base;
    padded_tok.authorization_header = "Bearer super-secret-token ";
    CHECK_FALSE(auth.authorize_http(padded_tok).has_value());

    auto public_boot = base;
    public_boot.path = "/api/v1/ui-config";
    public_boot.authorization_header = "";
    public_boot.is_public_boot_route = true;
    CHECK(auth.authorize_http(public_boot).has_value());

    // UDS bypasses CIDR, Host, Origin, and Bearer.
    dt::AuthRequestMeta uds_req{
        .channel = dt::RequestChannel::Uds,
        .method = "POST",
        .path = "/api/v1/lock/force-release",
        .remote_ip = "",
        .host_header = "",
        .origin_header = "",
        .authorization_header = "",
        .is_public_boot_route = false,
    };
    CHECK(auth.authorize_http(uds_req).has_value());
  }

  SECTION(
      "single-use CSPRNG ws-ticket issue, consume, replay 401 & expiry 401") {
    auto t1 = auth.issue_ws_ticket();
    REQUIRE(t1.has_value());
    CHECK(t1->ticket.size() == 64U);
    CHECK(t1->expires_in_s == 30U);
    CHECK(t1->single_use);

    // First upgrade consumes ticket cleanly.
    CHECK(auth.authorize_ws_upgrade(base, t1->ticket).has_value());

    // Replay MUST fail with InvalidWsTicket (401).
    auto replay = auth.authorize_ws_upgrade(base, t1->ticket);
    REQUIRE_FALSE(replay.has_value());
    CHECK(replay.error().code == tx::TransportErrorCode::InvalidWsTicket);

    // Expired ticket MUST fail with InvalidWsTicket (401).
    auto t2 = auth.issue_ws_ticket();
    REQUIRE(t2.has_value());
    clock.advance(std::chrono::seconds(30));
    auto expired = auth.authorize_ws_upgrade(base, t2->ticket);
    REQUIRE_FALSE(expired.has_value());
    CHECK(expired.error().code == tx::TransportErrorCode::InvalidWsTicket);

    // Missing ticket fails with InvalidWsTicket.
    auto missing = auth.authorize_ws_upgrade(base, "");
    REQUIRE_FALSE(missing.has_value());
    CHECK(missing.error().code == tx::TransportErrorCode::InvalidWsTicket);
  }

  SECTION("local mode ephemeral bound port origin handling") {
    tx::TransportSettings local_cfg;
    local_cfg.mode = tx::TransportMode::Local;
    local_cfg.bind_host = "127.0.0.1";
    local_cfg.http_port = 0;
    auto local_auth = dt::AuthMiddleware::create(local_cfg, "", 0, clock.fn());
    REQUIRE(local_auth.has_value());
    local_auth->set_bound_http_port(43210);

    dt::AuthRequestMeta req;
    req.channel = dt::RequestChannel::Http;
    req.method = "GET";
    req.path = "/api/v1/status";
    req.remote_ip = "127.0.0.1";
    req.host_header = "127.0.0.1:43210";
    req.origin_header = "http://localhost:43210";
    CHECK(local_auth->authorize_http(req).has_value());
    req.origin_header = "http://localhost:43211";
    CHECK_FALSE(local_auth->authorize_http(req).has_value());
  }
}

TEST_CASE("AuthMiddleware accepts a page's own origin, but no other",
          "[transport][auth]") {
  struct Case {
    std::string_view host;
    std::string_view origin;
    bool allowed;
  };
  const auto check_all = [](const tx::TransportSettings& settings,
                            const std::vector<Case>& cases) {
    auto auth = dt::AuthMiddleware::create(settings, "token", 20700);
    REQUIRE(auth.has_value());
    for (const auto& c : cases) {
      CAPTURE(c.host, c.origin);
      const dt::AuthRequestMeta req{
          .channel = dt::RequestChannel::Http,
          .method = "GET",
          .path = "/",
          .remote_ip = "127.0.0.1",
          .host_header = c.host,
          .origin_header = c.origin,
          .authorization_header = "Bearer token",
      };
      const auto ticket = auth->issue_ws_ticket();
      REQUIRE(ticket.has_value());
      const auto http = auth->authorize_http(req);
      const auto ws = auth->authorize_ws_upgrade(req, ticket->ticket);
      CHECK(http.has_value() == c.allowed);
      CHECK(ws.has_value() == c.allowed);
      if (!http.has_value()) {
        CHECK(http.error().code == tx::TransportErrorCode::ForbiddenOrigin);
      }
      if (!ws.has_value()) {
        CHECK(ws.error().code == tx::TransportErrorCode::ForbiddenOrigin);
      }
    }
  };

  tx::TransportSettings local;
  local.mode = tx::TransportMode::Local;
  local.bind_host = "127.0.0.1";
  local.http_port = 20700;

  SECTION("local mode without TLS") {
    check_all(
        local,
        {
            // A forwarded port, a default port, IPv6 and letter case.
            {"127.0.0.1:8080", "http://127.0.0.1:8080", true},
            {"LocalHost:8080", "HTTP://localhost:8080", true},
            {"[::1]:8080", "http://[::1]:8080", true},
            {"localhost", "http://localhost", true},
            {"localhost:80", "http://localhost", true},
            {"localhost", "http://localhost:80", true},
            // Another name, port or scheme is another origin.
            {"127.0.0.1:8080", "http://localhost:8080", false},
            {"[::1]:8080", "http://127.0.0.1:8080", false},
            {"127.0.0.1:8080", "http://127.0.0.1:3000", false},
            {"127.0.0.1:8080", "http://127.0.0.1", false},
            {"127.0.0.1", "http://127.0.0.1:8080", false},
            {"127.0.0.1:8080", "https://127.0.0.1:8080", false},
            {"127.0.0.1:443", "https://127.0.0.1", false},
            // Foreign websites, also with DNS pointing at this machine.
            {"127.0.0.1:20700", "https://evil.example", false},
            {"127.0.0.1:8080", "http://evil.example:8080", false},
            {"127.0.0.1:8080", "http://127.0.0.1.evil.example:8080", false},
            {"127.0.0.1:8080", "http://127.0.0.1:8080@evil.example", false},
            {"evil.example:8080", "http://evil.example:8080", false},
            {"evil.example:20700", "http://127.0.0.1:20700", false},
            // Sandboxed frames and broken headers.
            {"127.0.0.1:8080", "null", false},
            {"null", "null", false},
            {"", "http://127.0.0.1:8080", false},
            {"127.0.0.1:", "http://127.0.0.1", false},
            {"::1:8080", "http://[::1]:8080", false},
        });
  }

  SECTION("HTTPS, from scoped itself or from a proxy") {
    tx::TransportSettings lan;
    lan.mode = tx::TransportMode::Lan;
    lan.bind_host = "0.0.0.0";
    lan.http_port = 20700;
    lan.allowed_origins = {"https://bench.lan:20700"};
    auto native_tls = lan;
    native_tls.tls_enabled = true;
    native_tls.tls_cert_path = "cert.pem";
    native_tls.tls_key_path = "key.pem";
    auto proxy = lan;
    proxy.behind_tls_proxy = true;
    for (const auto& settings : {native_tls, proxy}) {
      CAPTURE(settings.behind_tls_proxy);
      check_all(settings,
                {
                    {"bench.lan:20700", "https://bench.lan:20700", true},
                    {"bench.lan:8443", "https://bench.lan:8443", true},
                    {"bench.lan", "https://bench.lan", true},
                    {"bench.lan:443", "https://bench.lan", true},
                    {"bench.lan", "http://bench.lan", false},
                    {"bench.lan:8443", "http://bench.lan:8443", false},
                    {"bench.lan:80", "https://bench.lan", false},
                    {"bench.lan:20700", "https://evil.example", false},
                    // The name is not in allowed_origins.
                    {"other.lan:20700", "https://other.lan:20700", false},
                    {"192.168.1.5:20700", "https://192.168.1.5:20700", false},
                });
    }
  }
}

TEST_CASE("Binary SCPF WS codec layout, round-trip, validation & golden bin",
          "[transport][codec]") {
  SECTION(
      "exact header offsets, round-trip & golden envelope_frame.bin match") {
    const std::vector<std::byte> encoded = encode_golden_scpf_frame();
    REQUIRE(encoded.size() == 128U);

    // Verify exact ASCII magic "SCPF" at offsets 0..3.
    CHECK(std::to_integer<char>(encoded[0]) == 'S');
    CHECK(std::to_integer<char>(encoded[1]) == 'C');
    CHECK(std::to_integer<char>(encoded[2]) == 'P');
    CHECK(std::to_integer<char>(encoded[3]) == 'F');

    auto decoded = dt::decode_binary_envelope_frame(encoded);
    REQUIRE(decoded.has_value());
    CHECK(decoded->frame_kind == dt::BinaryFrameKind::CaptureEnvelope);
    CHECK(decoded->analog_mask == 0x05U);
    CHECK(decoded->digital_mask == 0x0103U);
    CHECK(decoded->flags == 0x0003U);
    CHECK(decoded->bin_count == 4U);
    CHECK(decoded->capture_id_hash == dt::fnv1a_64("cap-fixture-0001"));
    CHECK(decoded->t_start_ns == -10'000);
    CHECK(decoded->t_end_ns == 30'000);
    REQUIRE(decoded->analog_channels.size() == 2U);
    CHECK(decoded->analog_channels[0].scale.channel_index == 0U);
    CHECK(decoded->analog_channels[0].scale.volts_per_count ==
          0.0001220703125F);
    CHECK(decoded->analog_channels[0].scale.channel_flags ==
          dt::kChannelFlagClipped);
    CHECK(decoded->analog_channels[0].min_raw[3] == -32512);
    CHECK(decoded->analog_channels[0].max_raw[2] == 32512);
    CHECK(decoded->analog_channels[1].scale.channel_index == 2U);
    CHECK(decoded->analog_channels[1].scale.probe_attenuation == 10U);
    CHECK(decoded->analog_channels[1].scale.offset_volts == -0.25F);
    CHECK(decoded->analog_channels[1].scale.channel_flags ==
          dt::kChannelFlagAcCoupled);
    CHECK(decoded->digital_low_mask ==
          std::vector<std::uint16_t>{0x0103U, 0x0101U, 0x0002U, 0x0000U});
    CHECK(decoded->digital_high_mask ==
          std::vector<std::uint16_t>{0x0001U, 0x0002U, 0x0103U, 0x0103U});
    CHECK(decoded->digital_toggle_mask ==
          std::vector<std::uint16_t>{0x0001U, 0x0000U, 0x0103U, 0x0000U});

    // Byte-for-byte golden fixture verification.
    const auto fixture_bytes =
        read_binary_file("tests/fixtures/wire/envelope_frame.bin");
    CHECK(encoded == fixture_bytes);
  }

  SECTION("analog-only, digital-only, and PreviewEnvelopeReady overload") {
    static constexpr std::array<std::int16_t, 2> kMin = {-100, -200};
    static constexpr std::array<std::int16_t, 2> kMax = {100, 200};
    const std::array<dt::BinaryAnalogChannelInput, 1> chs = {
        dt::BinaryAnalogChannelInput{
            .scale =
                dt::BinaryChannelScaleRecord{
                    .volts_per_count = 0.001F,
                    .offset_volts = 0.0F,
                    .channel_index = 1,
                    .probe_attenuation = 1,
                },
            .min_raw = kMin,
            .max_raw = kMax,
        },
    };
    std::vector<std::byte> buf;
    auto sz = dt::encode_binary_envelope_frame(
        dt::BinaryEnvelopeFrameInput{
            .frame_kind = dt::BinaryFrameKind::PreviewEnvelope,
            .digital_mask = 0U,
            .flags = 0U,
            .bin_count = 2U,
            .capture_id_hash = 0ULL,
            .t_start_ns = 0,
            .t_end_ns = 1000,
            .analog_channels = chs,
        },
        buf);
    REQUIRE(sz.has_value());
    CHECK(*sz == 40U + 16U + 8U);
    auto dec = dt::decode_binary_envelope_frame(buf);
    REQUIRE(dec.has_value());
    CHECK(dec->digital_low_mask.empty());

    // Digital-only (analog_mask == 0)
    static constexpr std::array<std::uint16_t, 2> kDL = {1U, 2U};
    static constexpr std::array<std::uint16_t, 2> kDH = {3U, 4U};
    static constexpr std::array<std::uint16_t, 2> kDT = {1U, 0U};
    auto sz_dig = dt::encode_binary_envelope_frame(
        dt::BinaryEnvelopeFrameInput{
            .frame_kind = dt::BinaryFrameKind::PreviewEnvelope,
            .digital_mask = 0x00FFU,
            .flags = dt::kFrameFlagTriggerFired,
            .bin_count = 2U,
            .t_start_ns = -500,
            .t_end_ns = 500,
            .analog_channels = {},
            .digital =
                dt::BinaryDigitalEnvelopeInput{
                    .low_mask = kDL, .high_mask = kDH, .toggle_mask = kDT},
        },
        buf);
    REQUIRE(sz_dig.has_value());
    CHECK(*sz_dig == 40U + 12U);
    auto dec_dig = dt::decode_binary_envelope_frame(buf);
    REQUIRE(dec_dig.has_value());
    CHECK(dec_dig->analog_channels.empty());
    CHECK(dec_dig->digital_toggle_mask == std::vector<std::uint16_t>{1U, 0U});

    // PreviewEnvelopeReady direct overload
    acq::PreviewEnvelopeReady preview;
    preview.trigger_fired = true;
    preview.metadata.enabled_digital_ports = {acq::kDigitalPort0};
    preview.envelope.bin_count = 2U;
    preview.envelope.t_start_ns = -100;
    preview.envelope.t_end_ns = 100;
    preview.envelope.analog.push_back(acq::AnalogEnvelopeSeries{
        .channel = acq::kChannelA,
        .scale = acq::ChannelScale{.channel = acq::kChannelA,
                                   .volts_per_count = 0.001,
                                   .offset_volts = 0.0,
                                   .probe_attenuation = 1},
        .min_v = {},
        .max_v = {},
        .min_raw = {-50, -25},
        .max_raw = {50, 25},
        .clipped = true,
    });
    preview.envelope.digital_envelope = acq::DigitalEnvelopeSeries{
        .low_mask = {0x00FFU, 0x0000U},
        .high_mask = {0x0000U, 0x00FFU},
        .toggle_mask = {0x0001U, 0x0001U},
    };
    auto sz_prev = dt::encode_binary_envelope_frame(preview, buf);
    REQUIRE(sz_prev.has_value());
    auto dec_prev = dt::decode_binary_envelope_frame(buf);
    REQUIRE(dec_prev.has_value());
    CHECK(dec_prev->capture_id_hash == 0ULL);
    CHECK(dec_prev->flags ==
          (dt::kFrameFlagClippedAny | dt::kFrameFlagTriggerFired));
    CHECK(dec_prev->digital_mask == 0x00FFU);

    // More than 4 analog channels in PreviewEnvelopeReady must be rejected
    // cleanly without indexing past fixed stack arrays.
    acq::PreviewEnvelopeReady too_many_analog = preview;
    too_many_analog.envelope.analog.clear();
    const std::array kFiveChannels = {acq::kChannelA, acq::kChannelB,
                                      acq::kChannelC, acq::kChannelD,
                                      acq::kChannelA};
    for (const auto ch : kFiveChannels) {
      too_many_analog.envelope.analog.push_back(acq::AnalogEnvelopeSeries{
          .channel = ch,
          .scale = acq::ChannelScale{.channel = ch,
                                     .volts_per_count = 0.001,
                                     .offset_volts = 0.0,
                                     .probe_attenuation = 1},
          .min_v = {},
          .max_v = {},
          .min_raw = {-10, -5},
          .max_raw = {10, 5},
          .clipped = false,
      });
    }
    auto oob_res = dt::encode_binary_envelope_frame(too_many_analog, buf);
    REQUIRE_FALSE(oob_res.has_value());
    CHECK(oob_res.error().code == tx::TransportErrorCode::BadRequest);
  }

  SECTION("strict rejection of corrupt/malformed untrusted binary frames") {
    const std::vector<std::byte> valid = encode_golden_scpf_frame();

    // Truncated
    CHECK_FALSE(dt::decode_binary_envelope_frame(std::span(valid).first(39))
                    .has_value());
    CHECK_FALSE(dt::decode_binary_envelope_frame(std::span(valid).first(127))
                    .has_value());

    // Oversized
    auto oversized = valid;
    oversized.push_back(std::byte{0});
    CHECK_FALSE(dt::decode_binary_envelope_frame(oversized).has_value());

    // Bad magic
    auto bad_magic = valid;
    bad_magic[0] = std::byte{'X'};
    CHECK_FALSE(dt::decode_binary_envelope_frame(bad_magic).has_value());

    // Bad version
    auto bad_ver = valid;
    bad_ver[4] = std::byte{2};
    CHECK_FALSE(dt::decode_binary_envelope_frame(bad_ver).has_value());

    // Reserved analog_mask high bits
    auto bad_mask = valid;
    bad_mask[7] = std::byte{0x15};
    CHECK_FALSE(dt::decode_binary_envelope_frame(bad_mask).has_value());

    // Reserved flags bits
    auto bad_flags = valid;
    bad_flags[10] = std::byte{0x04};
    CHECK_FALSE(dt::decode_binary_envelope_frame(bad_flags).has_value());

    // NaN volts_per_count in scale table (offset 40..43)
    auto nan_scale = valid;
    const float nan_val = std::numeric_limits<float>::quiet_NaN();
    std::memcpy(nan_scale.data() + 40, &nan_val, sizeof(nan_val));
    CHECK_FALSE(dt::decode_binary_envelope_frame(nan_scale).has_value());
  }
}

TEST_CASE("ApiDispatcher routes all 18 endpoints, errors & golden fixtures",
          "[transport][dispatcher]") {
  FakeClock clock(2000);
  tx::TransportSettings settings;
  settings.mode = tx::TransportMode::Local;
  settings.bind_host = "127.0.0.1";
  settings.http_port = 20700;
  auto auth_res = dt::AuthMiddleware::create(settings, "", 20700, clock.fn());
  REQUIRE(auth_res.has_value());
  auto auth = std::move(*auth_res);

  MockBusHarness harness;
  dt::ApiDispatcherConfig disp_cfg;
  disp_cfg.node_id = "lab-bench-01";
  disp_cfg.version = "0.1.0";
  disp_cfg.max_request_body_bytes = 4096;
  disp_cfg.clock_now = clock.fn();
  disp_cfg.active_ws_clients_provider = []() noexcept {
    return std::size_t{2};
  };
  dt::ApiDispatcher dispatcher(harness.bus, auth, std::move(disp_cfg));

  auto make_req = [](std::string method, std::string target,
                     std::string body = "", std::string corr = "corr-test-01") {
    dt::HttpRequest req;
    req.channel = dt::RequestChannel::Http;
    req.method = std::move(method);
    req.target = std::move(target);
    req.remote_ip = "127.0.0.1";
    req.host_header = "127.0.0.1:20700";
    req.origin_header = "http://127.0.0.1:20700";
    req.correlation_id_header = std::move(corr);
    req.body = std::move(body);
    return req;
  };

  SECTION("1. GET /api/v1/status & golden status.json match") {
    clock.advance(std::chrono::seconds(42));
    const auto resp = dispatcher.dispatch(make_req("GET", "/api/v1/status"));
    REQUIRE(resp.status == 200);
    CHECK(resp.correlation_id == "corr-test-01");
    const auto parsed = nlohmann::json::parse(resp.body);
    CHECK(parsed["node_id"] == "lab-bench-01");
    CHECK(parsed["hardware_state"] == "previewing");
    CHECK(parsed["active_ws_clients"] == 2);
    CHECK(parsed["uptime_s"] == 42.0);

    const auto golden = nlohmann::json::parse(
        read_text_file("tests/fixtures/wire/status.json"));
    CHECK(parsed == golden);
  }

  SECTION("2. GET /api/v1/capabilities & golden capabilities.json match") {
    const auto resp =
        dispatcher.dispatch(make_req("GET", "/api/v1/capabilities"));
    REQUIRE(resp.status == 200);
    const auto parsed = nlohmann::json::parse(resp.body);
    CHECK(parsed["node_id"] == "lab-bench-01");
    CHECK(parsed["max_samples_per_capture"] == 4'000'000);
    CHECK(parsed["plugins"].size() == 3U);

    const auto golden = nlohmann::json::parse(
        read_text_file("tests/fixtures/wire/capabilities.json"));
    CHECK(parsed == golden);
  }

  SECTION(
      "3 & 4. GET / PUT /api/v1/config (dry_run & apply + revision conflict)") {
    const auto get_r = dispatcher.dispatch(make_req("GET", "/api/v1/config"));
    REQUIRE(get_r.status == 200);
    const auto cfg_resp = nlohmann::json::parse(get_r.body);
    CHECK(cfg_resp["config_revision"] == 3);

    const nlohmann::json put_body{
        {"config", cfg_resp["config"]},
        {"expected_config_revision", 3},
        {"holder_id", "agent-1"},
    };
    const auto dry_r = dispatcher.dispatch(
        make_req("PUT", "/api/v1/config?dry_run=true", put_body.dump()));
    REQUIRE(dry_r.status == 200);
    CHECK(harness.last_validate_called);
    CHECK(nlohmann::json::parse(dry_r.body)["dry_run"] == true);

    const auto apply_r =
        dispatcher.dispatch(make_req("PUT", "/api/v1/config", put_body.dump()));
    REQUIRE(apply_r.status == 200);
    CHECK(harness.last_apply_called);
    CHECK(nlohmann::json::parse(apply_r.body)["config_revision"] == 4);

    // ManualLockActive -> golden error_lock.json verification
    harness.force_apply_error = ws::make_error(
        hw::HardwareErrorCode::ManualLockActive,
        "Browser holds exclusive Manual write lease (holder: browser-1)",
        "hardware");
    const auto lock_err_r = dispatcher.dispatch(make_req(
        "PUT", "/api/v1/config", put_body.dump(), "corr-fixture-lock"));
    REQUIRE(lock_err_r.status == 409);
    const auto err_json = nlohmann::json::parse(lock_err_r.body);
    CHECK(err_json["code"] == "ManualLockActive");
    CHECK(err_json["severity"] == "recoverable");
    CHECK_FALSE(err_json.contains("recoverable"));

    const auto golden_err = nlohmann::json::parse(
        read_text_file("tests/fixtures/wire/error_lock.json"));
    CHECK(err_json == golden_err);
  }

  SECTION("5–9. Capture, Captures list, Metadata, Envelope (ui & agent), Raw") {
    const auto cap_r = dispatcher.dispatch(
        make_req("POST", "/api/v1/capture",
                 R"({"timeout_ms":1000,"request_id":"req-1","persist":true})"));
    REQUIRE(cap_r.status == 200);
    CHECK(nlohmann::json::parse(cap_r.body)["capture_id"] ==
          "cap-20261223-0001");

    // Upstream CaptureError preservation (no message scraping!).
    harness.force_capture_error = acq::CaptureError{
        .error =
            ws::make_error(acq::AcquisitionErrorCode::CaptureNotFound,
                           "Opaque detail text without error name", "hardware"),
        .upstream_domain = "hardware",
        .upstream_code = "CaptureTimeout",
    };
    const auto cap_timeout_r =
        dispatcher.dispatch(make_req("POST", "/api/v1/capture", "{}"));
    REQUIRE(cap_timeout_r.status == 504);
    const auto cap_timeout_json = nlohmann::json::parse(cap_timeout_r.body);
    CHECK(cap_timeout_json["code"] == "CaptureTimeout");
    CHECK(cap_timeout_json["source"] == "hardware");
    CHECK(cap_timeout_json["severity"] == "recoverable");

    // List captures
    const auto list_r =
        dispatcher.dispatch(make_req("GET", "/api/v1/captures"));
    REQUIRE(list_r.status == 200);
    CHECK(nlohmann::json::parse(list_r.body)["captures"].size() == 3U);

    for (const auto& [limit, expected] :
         {std::pair{"1", 1U}, {"2", 2U}, {"3", 3U}, {"10000", 3U}}) {
      CAPTURE(limit);
      const auto limited = dispatcher.dispatch(
          make_req("GET", "/api/v1/captures?limit=" + std::string(limit)));
      REQUIRE(limited.status == 200);
      const auto items = nlohmann::json::parse(limited.body)["captures"];
      REQUIRE(items.size() == expected);
      CHECK(items[0]["capture_id"] == "cap-3");
    }
    for (const std::string bad : {"0", "10001", "-1", "abc", "2x", ""}) {
      CAPTURE(bad);
      const auto refused =
          dispatcher.dispatch(make_req("GET", "/api/v1/captures?limit=" + bad));
      REQUIRE(refused.status == 400);
      CHECK(nlohmann::json::parse(refused.body)["code"] == "BadRequest");
    }

    // Get metadata
    const auto meta_r = dispatcher.dispatch(
        make_req("GET", "/api/v1/captures/cap-20261223-0001"));
    REQUIRE(meta_r.status == 200);
    CHECK(nlohmann::json::parse(meta_r.body)["in_ram"] == true);

    // Envelope (ui)
    const auto env_ui_r =
        dispatcher.dispatch(make_req("GET",
                                     "/api/v1/captures/cap-20261223-0001/"
                                     "envelope?t_start_ns=-5000&t_end_ns=5000&"
                                     "bins=2&channels=A,PORT0&source=ui"));
    REQUIRE(env_ui_r.status == 200);
    CHECK(harness.last_envelope_called);
    CHECK(nlohmann::json::parse(env_ui_r.body)["bin_count"] == 2);
    CHECK(!nlohmann::json::parse(env_ui_r.body).contains("digital_rle"));

    // Transitions are opt-in and carry the truncation flag.
    const std::string env_url = "/api/v1/captures/cap-20261223-0001/envelope";
    const auto env_rle_r =
        dispatcher.dispatch(make_req("GET", env_url + "?transitions=true"));
    REQUIRE(env_rle_r.status == 200);
    const auto env_rle = nlohmann::json::parse(env_rle_r.body);
    CHECK(env_rle.at("digital_rle").size() == 1U);
    CHECK(env_rle.at("digital_rle_truncated") == true);
    CHECK(dispatcher.dispatch(make_req("GET", env_url + "?transitions=1"))
              .status == 400);

    // Envelope (agent -> dispatches GetCaptureSlice)
    const auto env_ag_r = dispatcher.dispatch(
        make_req("GET",
                 "/api/v1/captures/cap-20261223-0001/"
                 "envelope?source=agent&source_tool=scope-cli+slice"));
    REQUIRE(env_ag_r.status == 200);
    CHECK(harness.last_slice_called);
    CHECK(harness.last_slice_source_tool == "scope-cli slice");

    // Raw stream (bin & json)
    const auto raw_bin_r = dispatcher.dispatch(
        make_req("GET", "/api/v1/captures/cap-20261223-0001/raw?part=bin"));
    REQUIRE(raw_bin_r.status == 200);
    CHECK(raw_bin_r.content_type == "application/octet-stream");
    REQUIRE(raw_bin_r.raw_stream.has_value());
    if (raw_bin_r.raw_stream.has_value()) {
      CHECK(raw_bin_r.raw_stream->total_bytes == 4U);
      auto chunk = raw_bin_r.raw_stream->read_chunk(0, 64);
      REQUIRE(chunk.has_value());
      CHECK(chunk->data.size() == 4U);
    }

    const auto raw_json_r = dispatcher.dispatch(
        make_req("GET", "/api/v1/captures/cap-20261223-0001/raw?part=json"));
    REQUIRE(raw_json_r.status == 200);
    CHECK(raw_json_r.content_type == "application/json");
    CHECK(harness.last_raw_part == acq::RawCapturePart::Json);
  }

  SECTION(
      "10–17. Analyze, Lock, Force-Release, Hardware Lifecycle, UI-Config, "
      "WS-Ticket") {
    const auto an_r = dispatcher.dispatch(make_req(
        "POST", "/api/v1/analyze",
        R"({"capture_id":"cap-20261223-0001","plugin":"basic_voltage","params":{"channel":"A"}})"));
    REQUIRE(an_r.status == 200);
    CHECK(nlohmann::json::parse(an_r.body)["measurements"]["vpp"] == 2.0);

    // Upstream AnalyzeError preservation (no message scraping!).
    harness.force_analyze_error = an::AnalyzeError{
        .error = ws::make_error(an::AnalysisErrorCode::PluginExecutionFailed,
                                "Opaque text", "acquisition"),
        .upstream_domain = "acquisition",
        .upstream_code = "CaptureNotFound",
    };
    const auto an_err = dispatcher.dispatch(
        make_req("POST", "/api/v1/analyze",
                 R"({"capture_id":"cap-missing","plugin":"basic_voltage"})"));
    REQUIRE(an_err.status == 404);
    CHECK(nlohmann::json::parse(an_err.body)["code"] == "CaptureNotFound");

    // GET / POST /api/v1/lock + force-release
    CHECK(dispatcher.dispatch(make_req("GET", "/api/v1/lock")).status == 200);

    const auto acq_lock = dispatcher.dispatch(make_req(
        "POST", "/api/v1/lock",
        R"({"action":"acquire","holder_id":"browser-1","ws_client_id":"ws-7"})"));
    REQUIRE(acq_lock.status == 200);
    CHECK(harness.last_lock_action == "acquire");
    CHECK(nlohmann::json::parse(acq_lock.body)["lease"]["mode"] == "manual");

    const auto renew_lock = dispatcher.dispatch(
        make_req("POST", "/api/v1/lock",
                 R"({"action":"renew","holder_id":"browser-1"})"));
    REQUIRE(renew_lock.status == 200);
    CHECK(harness.last_lock_action == "renew");

    const auto rel_lock = dispatcher.dispatch(
        make_req("POST", "/api/v1/lock",
                 R"({"action":"release","holder_id":"browser-1"})"));
    REQUIRE(rel_lock.status == 200);
    CHECK(harness.last_lock_action == "release");

    // Every request accepts the same holder_id lengths.
    const auto active = nlohmann::json::parse(
        dispatcher.dispatch(make_req("GET", "/api/v1/config")).body)["config"];
    for (const std::size_t length : {0U, 1024U, 1025U}) {
      CAPTURE(length);
      const std::string holder(length, 'h');
      const bool valid = length == 1024U;
      const auto status_of = [&](const char* method, const char* path,
                                 nlohmann::json body) {
        body["holder_id"] = holder;
        return dispatcher.dispatch(make_req(method, path, body.dump())).status;
      };
      CHECK((status_of("POST", "/api/v1/lock", {{"action", "acquire"}}) ==
             400) != valid);
      CHECK((status_of("PUT", "/api/v1/config", {{"config", active}}) == 400) !=
            valid);
      CHECK((status_of("POST", "/api/v1/capture", nlohmann::json::object()) ==
             400) != valid);
      CHECK((status_of("POST", "/api/v1/capture/cancel",
                       {{"request_id", "r"}}) == 400) != valid);
    }

    // Unauthenticated HTTP POST /api/v1/lock/force-release must fail with 401
    // Unauthorized even in local mode (spec: UDS or Bearer token only).
    const auto force_rel_http_unauth =
        dispatcher.dispatch(make_req("POST", "/api/v1/lock/force-release",
                                     R"({"reason":"unauth attempt"})"));
    REQUIRE(force_rel_http_unauth.status == 401);
    const auto unauth_json = nlohmann::json::parse(force_rel_http_unauth.body);
    CHECK(unauth_json["code"] == "Unauthorized");
    CHECK(unauth_json["severity"] == "recoverable");

    // UDS POST /api/v1/lock/force-release succeeds via 0660 socket auth.
    auto force_rel_uds_req = make_req("POST", "/api/v1/lock/force-release",
                                      R"({"reason":"admin recovery"})");
    force_rel_uds_req.channel = dt::RequestChannel::Uds;
    const auto force_rel = dispatcher.dispatch(force_rel_uds_req);
    REQUIRE(force_rel.status == 200);
    CHECK(harness.last_lock_action == "force-release:admin recovery");

    // Bearer-authenticated HTTP POST /api/v1/lock/force-release in local mode
    // also succeeds when SCOPED_API_TOKEN is configured.
    {
      auto tok_auth_res = dt::AuthMiddleware::create(
          settings, "local-admin-token", 20700, clock.fn());
      REQUIRE(tok_auth_res.has_value());
      dt::ApiDispatcherConfig tok_cfg;
      tok_cfg.node_id = "lab-node-01";
      tok_cfg.clock_now = clock.fn();
      dt::ApiDispatcher tok_disp(harness.bus, *tok_auth_res,
                                 std::move(tok_cfg));
      auto bearer_req = make_req("POST", "/api/v1/lock/force-release",
                                 R"({"reason":"bearer recovery"})");
      bearer_req.authorization_header = "Bearer local-admin-token";
      const auto bearer_res = tok_disp.dispatch(bearer_req);
      REQUIRE(bearer_res.status == 200);
      CHECK(harness.last_lock_action == "force-release:bearer recovery");
    }

    // Hardware release & acquire
    const auto hw_rel = dispatcher.dispatch(make_req(
        "POST", "/api/v1/hardware/release", R"({"reason":"PicoScope 7"})"));
    REQUIRE(hw_rel.status == 200);
    CHECK(nlohmann::json::parse(hw_rel.body)["released"] == true);

    const auto hw_acq =
        dispatcher.dispatch(make_req("POST", "/api/v1/hardware/acquire", "{}"));
    REQUIRE(hw_acq.status == 200);
    CHECK(nlohmann::json::parse(hw_acq.body)["released"] == false);
    CHECK_FALSE(harness.last_lifecycle_holder.has_value());

    for (const std::string action : {"release", "acquire"}) {
      const std::string path = "/api/v1/hardware/" + action;
      CHECK(dispatcher
                .dispatch(make_req("POST", path, R"({"holder_id":"tab-1"})"))
                .status == 200);
      CHECK(harness.last_lifecycle_holder == "tab-1");
      for (const char* bad : {R"({"holder_id":""})", R"({"holder_id":1})",
                              R"({"holder":"tab-1"})"}) {
        CHECK(dispatcher.dispatch(make_req("POST", path, bad)).status == 400);
      }
    }

    // UI config
    const auto ui_r = dispatcher.dispatch(make_req("GET", "/api/v1/ui-config"));
    REQUIRE(ui_r.status == 200);
    CHECK(nlohmann::json::parse(ui_r.body)["theme"] == "dark");
    CHECK(nlohmann::json::parse(ui_r.body)["unknown_keys"] ==
          nlohmann::json::array());
    harness.ui_cfg.unknown_keys = {"colour", "them"};
    const auto ui_typo =
        dispatcher.dispatch(make_req("GET", "/api/v1/ui-config"));
    CHECK(nlohmann::json::parse(ui_typo.body)["unknown_keys"] ==
          nlohmann::json::array({"colour", "them"}));

    // WS ticket
    const auto t_r =
        dispatcher.dispatch(make_req("POST", "/api/v1/auth/ws-ticket", "{}"));
    REQUIRE(t_r.status == 200);
    const auto t_json = nlohmann::json::parse(t_r.body);
    CHECK(t_json["single_use"] == true);
    CHECK(t_json["ticket"].get<std::string>().size() >= 16U);
  }

  SECTION(
      "security guardrails: traversal capture_id, oversized body, 404/405, "
      "corr-id") {
    for (const std::string bad_target : {
             "/api/v1/captures/../secret",
             "/api/v1/captures/..%2Fsecret",
             "/api/v1/captures/cap%5Cbad",
             "/api/v1/captures/cap%00bad",
             "/api/v1/captures/a/b/envelope",
             "/api/v1/captures/..%2fetc/raw?part=bin",
         }) {
      const auto r = dispatcher.dispatch(make_req("GET", bad_target));
      CHECK(r.status == 400);
      CHECK(nlohmann::json::parse(r.body)["code"] == "InvalidCaptureId");
    }

    // Oversized body (> 4096 B configured above)
    auto big_req = make_req("POST", "/api/v1/capture", std::string(5000, ' '));
    const auto big_r = dispatcher.dispatch(big_req);
    REQUIRE(big_r.status == 400);
    CHECK(nlohmann::json::parse(big_r.body)["code"] == "BadRequest");

    // Unknown route -> 404 NotFound; wrong method -> 405
    const auto not_found =
        dispatcher.dispatch(make_req("GET", "/api/v1/does-not-exist", "", ""));
    REQUIRE(not_found.status == 404);
    CHECK(not_found.correlation_id.starts_with("corr-"));
    CHECK(nlohmann::json::parse(not_found.body)["code"] == "NotFound");

    const auto wrong_method =
        dispatcher.dispatch(make_req("DELETE", "/api/v1/status"));
    REQUIRE(wrong_method.status == 405);
    CHECK(nlohmann::json::parse(wrong_method.body)["code"] == "BadRequest");
  }
}

TEST_CASE("ApiDispatcher maps ws::Bus request timeout to HTTP 504",
          "[transport][dispatcher][timeout]") {
  FakeClock clock(3000);
  tx::TransportSettings settings;
  settings.mode = tx::TransportMode::Local;
  settings.bind_host = "127.0.0.1";
  settings.http_port = 20700;
  auto auth_res = dt::AuthMiddleware::create(settings, "", 20700, clock.fn());
  REQUIRE(auth_res.has_value());

  ws::Bus bus;
  auto ep_res = bus.create_endpoint(
      ws::EndpointConfig{.name = "slow.hw", .queue_capacity = 8});
  REQUIRE(ep_res.has_value());
  auto ep = std::move(*ep_res);

  std::mutex gate_mu;
  std::condition_variable gate_cv;
  bool release_handler = false;

  auto reg = bus.register_request_handler<hw::GetHardwareStatus>(
      ep, [&](const hw::GetHardwareStatus&) -> hw::HardwareStatusSnapshot {
        std::unique_lock lk(gate_mu);
        gate_cv.wait_for(lk, std::chrono::milliseconds(500),
                         [&]() { return release_handler; });
        return hw::HardwareStatusSnapshot{};
      });
  REQUIRE(reg.has_value());
  REQUIRE(ep->start_worker().has_value());

  dt::ApiDispatcherConfig disp_cfg;
  disp_cfg.node_id = "timeout-node";
  disp_cfg.metadata_timeout = std::chrono::milliseconds{25};
  disp_cfg.clock_now = clock.fn();
  dt::ApiDispatcher dispatcher(bus, *auth_res, disp_cfg);

  dt::HttpRequest req;
  req.channel = dt::RequestChannel::Http;
  req.method = "GET";
  req.target = "/api/v1/status";
  req.remote_ip = "127.0.0.1";
  req.host_header = "127.0.0.1:20700";
  req.correlation_id_header = "corr-timeout-504";
  const auto res = dispatcher.dispatch(req);

  {
    std::scoped_lock lk(gate_mu);
    release_handler = true;
  }
  gate_cv.notify_all();
  reg->unsubscribe();
  REQUIRE(ep->stop_and_drain().has_value());

  REQUIRE(res.status == 504);
  CHECK(res.correlation_id == "corr-timeout-504");
  const auto j = nlohmann::json::parse(res.body);
  CHECK(j.at("code") == "RequestTimeout");
  CHECK(j.at("severity") == "recoverable");
  CHECK(j.at("correlation_id") == "corr-timeout-504");
  CHECK_FALSE(j.at("message").get<std::string>().empty());
  CHECK_FALSE(j.at("source").get<std::string>().empty());
}

TEST_CASE("A settings change that the hardware drops as too late is a timeout",
          "[transport][dispatcher][timeout]") {
  tx::TransportSettings settings;
  settings.http_port = 20700;
  auto auth = dt::AuthMiddleware::create(settings, "", 20700);
  REQUIRE(auth.has_value());
  ws::Bus bus;
  auto endpoint = bus.create_endpoint({.name = "late.hardware"});
  REQUIRE(endpoint.has_value());
  // A full queue looks the same, but is known at once.
  bool queue_full = false;
  const auto handle = bus.register_request_handler<hw::ApplyHardwareConfig>(
      *endpoint,
      [&queue_full](const hw::ApplyHardwareConfig& req)
          -> hw::HardwareResult<hw::HardwareConfigOperationResult> {
        if (!queue_full) {
          std::this_thread::sleep_until(*req.not_after);
        }
        return std::unexpected(ws::make_error(hw::HardwareErrorCode::QueueFull,
                                              std::string("no"),
                                              std::string("hardware")));
      });
  REQUIRE(handle.has_value());
  REQUIRE((*endpoint)->start_worker().has_value());

  const auto put = [&](std::chrono::milliseconds timeout) {
    dt::ApiDispatcherConfig config;
    config.metadata_timeout = timeout;
    dt::ApiDispatcher dispatcher(bus, *auth, config);
    dt::HttpRequest req;
    req.method = "PUT";
    req.target = "/api/v1/config";
    req.remote_ip = "127.0.0.1";
    req.host_header = "127.0.0.1:20700";
    req.body = nlohmann::json{{"config",
                               ws::details::common::acquisition_config_to_json(
                                   hw::default_acquisition_config())}}
                   .dump();
    const auto reply = dispatcher.dispatch(req);
    return std::pair(
        reply.status,
        nlohmann::json::parse(reply.body).at("code").get<std::string>());
  };
  // The bus giving up gives the same answer, but only after the whole time: the
  // late change has to be here before that.
  const std::chrono::milliseconds timeout{3000};
  const auto asked = std::chrono::steady_clock::now();
  CHECK(put(timeout) ==
        std::pair(std::uint16_t{504}, std::string("RequestTimeout")));
  CHECK(std::chrono::steady_clock::now() - asked < timeout);
  queue_full = true;
  CHECK(put(std::chrono::seconds(20)) ==
        std::pair(std::uint16_t{503}, std::string("QueueFull")));
  REQUIRE((*endpoint)->stop_and_drain().has_value());
}
