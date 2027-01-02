#ifndef SCOPE_LAB_SYSTEM_SYSTEMS_HARDWARE_HARDWARE_TYPES_H_
#define SCOPE_LAB_SYSTEM_SYSTEMS_HARDWARE_HARDWARE_TYPES_H_

#include <ws/error/error.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ws::systems::hardware {

inline constexpr std::size_t kAnalogChannelCount = 4;
inline constexpr std::size_t kDigitalPortCount = 2;
inline constexpr std::size_t kDigitalPinsPerPort = 8;
inline constexpr std::size_t kDigitalChannelCount =
    kDigitalPortCount * kDigitalPinsPerPort;
// No device offers a longer automatic trigger time, whatever its profile says.
// Callers need the limit to know how long a preview can take.
inline constexpr std::uint32_t kMaxAutoTriggerMs = 60'000;

// Hardware domain error codes (1:1 with schemas/common.schema.json).
enum class HardwareErrorCode : std::uint8_t {
  DeviceNotFound,
  DeviceBusy,
  HardwareReleased,
  DriverError,
  ManualLockActive,
  LeaseNotOwned,
  ConfigInvalid,
  ConfigRevisionMismatch,
  CaptureTimeout,
  CaptureAborted,
  ProfileLoadFailed,
  QueueFull,
};

using HardwareError = ws::Error<HardwareErrorCode>;

template <typename T>
using HardwareResult = std::expected<T, HardwareError>;

[[nodiscard]] constexpr std::string_view to_string(
    HardwareErrorCode code) noexcept {
  switch (code) {
    case HardwareErrorCode::DeviceNotFound:
      return "DeviceNotFound";
    case HardwareErrorCode::DeviceBusy:
      return "DeviceBusy";
    case HardwareErrorCode::HardwareReleased:
      return "HardwareReleased";
    case HardwareErrorCode::DriverError:
      return "DriverError";
    case HardwareErrorCode::ManualLockActive:
      return "ManualLockActive";
    case HardwareErrorCode::LeaseNotOwned:
      return "LeaseNotOwned";
    case HardwareErrorCode::ConfigInvalid:
      return "ConfigInvalid";
    case HardwareErrorCode::ConfigRevisionMismatch:
      return "ConfigRevisionMismatch";
    case HardwareErrorCode::CaptureTimeout:
      return "CaptureTimeout";
    case HardwareErrorCode::CaptureAborted:
      return "CaptureAborted";
    case HardwareErrorCode::ProfileLoadFailed:
      return "ProfileLoadFailed";
    case HardwareErrorCode::QueueFull:
      return "QueueFull";
  }
  return "UnknownHardwareErrorCode";
}

[[nodiscard]] inline std::string format_hardware_error(
    const HardwareError& error) {
  return ws::format_error(
      error, [](HardwareErrorCode code) { return to_string(code); });
}

enum class HardwareState : std::uint8_t {
  Disconnected,
  Released,
  Idle,
  Previewing,
  Capturing,
  Error,
};

[[nodiscard]] constexpr std::string_view to_string(
    HardwareState state) noexcept {
  switch (state) {
    case HardwareState::Disconnected:
      return "disconnected";
    case HardwareState::Released:
      return "released";
    case HardwareState::Idle:
      return "idle";
    case HardwareState::Previewing:
      return "previewing";
    case HardwareState::Capturing:
      return "capturing";
    case HardwareState::Error:
      return "error";
  }
  return "unknown";
}

enum class ControlMode : std::uint8_t {
  Observe,
  Manual,
};

[[nodiscard]] constexpr std::string_view to_string(ControlMode mode) noexcept {
  switch (mode) {
    case ControlMode::Observe:
      return "observe";
    case ControlMode::Manual:
      return "manual";
  }
  return "unknown";
}

enum class DriverKind : std::uint8_t {
  Mock,
  Pico,
};

[[nodiscard]] constexpr std::string_view to_string(DriverKind kind) noexcept {
  switch (kind) {
    case DriverKind::Mock:
      return "mock";
    case DriverKind::Pico:
      return "pico";
  }
  return "unknown";
}

enum class AnalogChannelId : std::uint8_t {
  A = 0,
  B = 1,
  C = 2,
  D = 3,
};

[[nodiscard]] constexpr std::size_t analog_channel_index(
    AnalogChannelId channel) noexcept {
  return static_cast<std::size_t>(channel);
}

[[nodiscard]] constexpr std::optional<AnalogChannelId>
analog_channel_from_index(std::size_t index) noexcept {
  switch (index) {
    case 0:
      return AnalogChannelId::A;
    case 1:
      return AnalogChannelId::B;
    case 2:
      return AnalogChannelId::C;
    case 3:
      return AnalogChannelId::D;
    default:
      return std::nullopt;
  }
}

[[nodiscard]] constexpr std::string_view to_string(
    AnalogChannelId channel) noexcept {
  switch (channel) {
    case AnalogChannelId::A:
      return "A";
    case AnalogChannelId::B:
      return "B";
    case AnalogChannelId::C:
      return "C";
    case AnalogChannelId::D:
      return "D";
  }
  return "UNKNOWN";
}

enum class DigitalPortId : std::uint8_t {
  Port0 = 0,
  Port1 = 1,
};

[[nodiscard]] constexpr std::size_t digital_port_index(
    DigitalPortId port) noexcept {
  return static_cast<std::size_t>(port);
}

[[nodiscard]] constexpr std::optional<DigitalPortId> digital_port_from_index(
    std::size_t index) noexcept {
  switch (index) {
    case 0:
      return DigitalPortId::Port0;
    case 1:
      return DigitalPortId::Port1;
    default:
      return std::nullopt;
  }
}

[[nodiscard]] constexpr std::string_view to_string(
    DigitalPortId port) noexcept {
  switch (port) {
    case DigitalPortId::Port0:
      return "PORT0";
    case DigitalPortId::Port1:
      return "PORT1";
  }
  return "UNKNOWN";
}

enum class Coupling : std::uint8_t {
  Dc,
  Ac,
};

[[nodiscard]] constexpr std::string_view to_string(Coupling coupling) noexcept {
  switch (coupling) {
    case Coupling::Dc:
      return "DC";
    case Coupling::Ac:
      return "AC";
  }
  return "UNKNOWN";
}

// Underlying type uint16_t matches API spec and leaves room for >255x probes.
// NOLINTNEXTLINE(performance-enum-size)
enum class ProbeAttenuation : std::uint16_t {
  X1 = 1,
  X10 = 10,
  X100 = 100,
};

[[nodiscard]] constexpr std::uint16_t to_factor(
    ProbeAttenuation attenuation) noexcept {
  return static_cast<std::uint16_t>(attenuation);
}

[[nodiscard]] constexpr std::string_view to_string(
    ProbeAttenuation attenuation) noexcept {
  switch (attenuation) {
    case ProbeAttenuation::X1:
      return "1";
    case ProbeAttenuation::X10:
      return "10";
    case ProbeAttenuation::X100:
      return "100";
  }
  return "unknown";
}

enum class FlexResBits : std::uint8_t {
  Bits8 = 8,
  Bits12 = 12,
  Bits14 = 14,
  Bits15 = 15,
  Bits16 = 16,
};

[[nodiscard]] constexpr std::uint8_t to_bits(FlexResBits bits) noexcept {
  return static_cast<std::uint8_t>(bits);
}

[[nodiscard]] constexpr std::string_view to_string(FlexResBits bits) noexcept {
  switch (bits) {
    case FlexResBits::Bits8:
      return "8";
    case FlexResBits::Bits12:
      return "12";
    case FlexResBits::Bits14:
      return "14";
    case FlexResBits::Bits15:
      return "15";
    case FlexResBits::Bits16:
      return "16";
  }
  return "unknown";
}

enum class TriggerSource : std::uint8_t {
  A,
  B,
  C,
  D,
  Ext,
  Port0,
  Port1,
};

[[nodiscard]] constexpr std::string_view to_string(
    TriggerSource source) noexcept {
  switch (source) {
    case TriggerSource::A:
      return "A";
    case TriggerSource::B:
      return "B";
    case TriggerSource::C:
      return "C";
    case TriggerSource::D:
      return "D";
    case TriggerSource::Ext:
      return "EXT";
    case TriggerSource::Port0:
      return "PORT0";
    case TriggerSource::Port1:
      return "PORT1";
  }
  return "UNKNOWN";
}

enum class TriggerMode : std::uint8_t {
  Auto,
  Normal,
  Single,
  None,
};

[[nodiscard]] constexpr std::string_view to_string(TriggerMode mode) noexcept {
  switch (mode) {
    case TriggerMode::Auto:
      return "auto";
    case TriggerMode::Normal:
      return "normal";
    case TriggerMode::Single:
      return "single";
    case TriggerMode::None:
      return "none";
  }
  return "unknown";
}

enum class TriggerDirection : std::uint8_t {
  Rising,
  Falling,
  Either,
};

[[nodiscard]] constexpr std::string_view to_string(
    TriggerDirection direction) noexcept {
  switch (direction) {
    case TriggerDirection::Rising:
      return "rising";
    case TriggerDirection::Falling:
      return "falling";
    case TriggerDirection::Either:
      return "either";
  }
  return "unknown";
}

struct ChannelConfig {
  AnalogChannelId channel = AnalogChannelId::A;
  bool enabled = false;
  Coupling coupling = Coupling::Dc;
  std::uint32_t range_mv = 10'000;
  double offset_v = 0.0;
  ProbeAttenuation probe_attenuation = ProbeAttenuation::X1;
  std::uint32_t bandwidth_limit_mhz = 0;

  [[nodiscard]] bool operator==(const ChannelConfig&) const = default;
};

struct DigitalPortConfig {
  DigitalPortId port = DigitalPortId::Port0;
  bool enabled = false;
  double threshold_v = 1.5;

  [[nodiscard]] bool operator==(const DigitalPortConfig&) const = default;
};

struct TriggerConfig {
  TriggerMode mode = TriggerMode::Auto;
  TriggerSource source = TriggerSource::A;
  TriggerDirection direction = TriggerDirection::Rising;
  double threshold_v = 0.0;
  std::uint32_t auto_trigger_ms = 1000;
  std::optional<std::uint8_t> digital_pin = std::nullopt;

  [[nodiscard]] bool operator==(const TriggerConfig&) const = default;
};

struct AcquisitionConfig {
  FlexResBits resolution_bits = FlexResBits::Bits12;
  double sample_rate_hz = 10'000'000.0;
  std::uint64_t num_samples = 4096;
  double pre_trigger_ratio = 0.25;
  std::vector<ChannelConfig> channels;
  std::vector<DigitalPortConfig> digital_ports;
  TriggerConfig trigger;

  [[nodiscard]] bool operator==(const AcquisitionConfig&) const = default;
};

[[nodiscard]] inline AcquisitionConfig default_acquisition_config() {
  return AcquisitionConfig{
      .resolution_bits = FlexResBits::Bits12,
      .sample_rate_hz = 10'000'000.0,
      .num_samples = 4096,
      .pre_trigger_ratio = 0.25,
      .channels =
          {
              ChannelConfig{
                  .channel = AnalogChannelId::A,
                  .enabled = true,
                  .coupling = Coupling::Dc,
                  .range_mv = 10000,
                  .offset_v = 0.0,
                  .probe_attenuation = ProbeAttenuation::X1,
                  .bandwidth_limit_mhz = 0,
              },
              ChannelConfig{
                  .channel = AnalogChannelId::B,
                  .enabled = false,
                  .coupling = Coupling::Dc,
                  .range_mv = 10000,
                  .offset_v = 0.0,
                  .probe_attenuation = ProbeAttenuation::X1,
                  .bandwidth_limit_mhz = 0,
              },
              ChannelConfig{
                  .channel = AnalogChannelId::C,
                  .enabled = false,
                  .coupling = Coupling::Dc,
                  .range_mv = 10000,
                  .offset_v = 0.0,
                  .probe_attenuation = ProbeAttenuation::X1,
                  .bandwidth_limit_mhz = 0,
              },
              ChannelConfig{
                  .channel = AnalogChannelId::D,
                  .enabled = false,
                  .coupling = Coupling::Dc,
                  .range_mv = 10000,
                  .offset_v = 0.0,
                  .probe_attenuation = ProbeAttenuation::X1,
                  .bandwidth_limit_mhz = 0,
              },
          },
      .digital_ports =
          {
              DigitalPortConfig{
                  .port = DigitalPortId::Port0,
                  .enabled = false,
                  .threshold_v = 1.5,
              },
              DigitalPortConfig{
                  .port = DigitalPortId::Port1,
                  .enabled = false,
                  .threshold_v = 1.5,
              },
          },
      .trigger =
          TriggerConfig{
              .mode = TriggerMode::Auto,
              .source = TriggerSource::A,
              .direction = TriggerDirection::Rising,
              .threshold_v = 0.0,
              .auto_trigger_ms = 1000,
              .digital_pin = std::nullopt,
          },
  };
}

struct ResolutionModeCapabilities {
  FlexResBits resolution_bits = FlexResBits::Bits8;
  std::uint8_t max_analog_channels = 4;
  bool digital_ports_allowed = true;
  // Indexed by (enabled_analog_channels - 1): [0]=1ch, [1]=2ch, [2]=3ch,
  // [3]=4ch. Zero indicates that channel count is unsupported in this mode.
  std::array<double, kAnalogChannelCount> max_sample_rate_hz_by_channels{
      0.0, 0.0, 0.0, 0.0};
  std::uint64_t max_buffer_samples = 0;
  std::int16_t adc_count_min = -32512;
  std::int16_t adc_count_max = 32512;

  [[nodiscard]] constexpr double max_sample_rate_for_channels(
      std::size_t enabled_analog_channels) const noexcept {
    if (enabled_analog_channels == 0) {
      return max_sample_rate_hz_by_channels[0];
    }
    if (enabled_analog_channels > kAnalogChannelCount ||
        enabled_analog_channels > max_analog_channels) {
      return 0.0;
    }
    return max_sample_rate_hz_by_channels[enabled_analog_channels - 1];
  }

  [[nodiscard]] bool operator==(const ResolutionModeCapabilities&) const =
      default;
};

struct DigitalPortDescriptor {
  DigitalPortId id = DigitalPortId::Port0;
  std::uint8_t bit_offset = 0;
  std::vector<std::string> pins;

  [[nodiscard]] bool operator==(const DigitalPortDescriptor&) const = default;
};

struct DeviceCapabilities {
  std::string profile_id;
  std::string variant;
  std::string display_name;
  std::string driver_family;
  DriverKind driver_kind = DriverKind::Mock;
  bool profile_matched = false;
  double bandwidth_mhz = 0.0;
  std::uint8_t analog_channel_count = 0;
  std::vector<Coupling> couplings{Coupling::Dc, Coupling::Ac};
  std::vector<std::uint32_t> voltage_ranges_mv;
  std::vector<ProbeAttenuation> probe_attenuations;
  std::vector<std::uint32_t> bandwidth_limiters_mhz;
  std::vector<ResolutionModeCapabilities> resolution_modes;
  bool digital_mso_supported = false;
  std::uint8_t digital_channel_count = 0;
  std::vector<DigitalPortDescriptor> digital_ports;
  double logic_threshold_min_v = -5.0;
  double logic_threshold_max_v = 5.0;
  double logic_threshold_default_v = 1.5;
  double digital_max_sample_rate_hz = 0.0;
  std::vector<TriggerSource> trigger_sources;
  std::vector<TriggerMode> trigger_modes;
  std::vector<TriggerDirection> trigger_directions;
  std::uint32_t auto_trigger_ms_max = kMaxAutoTriggerMs;
  bool awg_present = false;

  [[nodiscard]] const ResolutionModeCapabilities* find_resolution_mode(
      FlexResBits bits) const noexcept {
    for (const auto& mode : resolution_modes) {
      if (mode.resolution_bits == bits) {
        return &mode;
      }
    }
    return nullptr;
  }

  [[nodiscard]] bool operator==(const DeviceCapabilities&) const = default;
};

struct LeaseStatus {
  ControlMode mode = ControlMode::Observe;
  std::optional<std::string> holder_id = std::nullopt;
  std::optional<std::string> ws_client_id = std::nullopt;
  // Unix time in nanoseconds (0 in Observe mode).
  std::uint64_t acquired_at_ns = 0;
  std::uint64_t expires_at_ns = 0;
  double remaining_s = 0.0;

  [[nodiscard]] bool operator==(const LeaseStatus&) const = default;
};

// Linear ADC-to-volts scaling metadata. Conversion formula:
//   volts = static_cast<double>(raw_count) * volts_per_count + offset_volts
// where both volts_per_count and offset_volts already include
// probe_attenuation.
struct HardwareChannelScale {
  AnalogChannelId channel = AnalogChannelId::A;
  double volts_per_count = 0.0;
  double offset_volts = 0.0;
  std::uint32_t range_mv = 2000;
  ProbeAttenuation probe_attenuation = ProbeAttenuation::X1;
  Coupling coupling = Coupling::Dc;
  std::int16_t clip_low = -32512;
  std::int16_t clip_high = 32512;

  [[nodiscard]] bool operator==(const HardwareChannelScale&) const = default;
};

struct HardwareStatusSnapshot {
  HardwareState state = HardwareState::Disconnected;
  DriverKind driver_kind = DriverKind::Mock;
  std::string profile_id;
  std::string variant;
  bool profile_matched = false;
  std::uint64_t config_revision = 0;
  AcquisitionConfig active_config;
  LeaseStatus lease;
  std::optional<HardwareError> last_error = std::nullopt;

  [[nodiscard]] bool operator==(const HardwareStatusSnapshot&) const = default;
};

// Pre-allocated sample buffers passed into ExecuteBlockCapture and
// IOscilloscope::arm_and_capture_into() for zero-copy capture.
struct CaptureBufferTarget {
  std::array<std::span<std::int16_t>, kAnalogChannelCount> analog{};
  std::array<std::span<std::int16_t>, kDigitalPortCount> digital{};
  // Keeps the buffers alive. The hardware holds it until the driver is done
  // with them, which can be long after the caller stopped waiting. Without an
  // owner the caller has to keep them that long.
  std::shared_ptr<const void> owner = nullptr;
};

// Metadata returned from IOscilloscope::arm_and_capture_into(). Uses fixed
// inline arrays so populating and returning it performs zero heap allocations.
struct CapturedBlockMetadata {
  // Active revision at capture time. A capture with its own config_override
  // does not change it.
  std::uint64_t config_revision = 0;
  std::uint64_t captured_at_ns = 0;
  double sample_rate_hz = 0.0;
  double sample_interval_ns = 0.0;
  std::uint64_t num_samples = 0;
  std::uint64_t trigger_index = 0;
  std::int64_t t_start_ns = 0;
  std::int64_t t_end_ns = 0;
  FlexResBits resolution_bits = FlexResBits::Bits12;
  bool trigger_fired = false;

  std::array<HardwareChannelScale, kAnalogChannelCount> analog_scales{};
  std::uint8_t analog_scale_count = 0;
  std::array<DigitalPortId, kDigitalPortCount> enabled_digital_ports{};
  std::uint8_t enabled_digital_port_count = 0;
  // Bit i corresponds to AnalogChannelId index i (bit 0 = A .. bit 3 = D).
  std::uint8_t clipped_channels_mask = 0;

  [[nodiscard]] constexpr std::span<const HardwareChannelScale>
  active_analog_scales() const noexcept {
    return {analog_scales.data(), analog_scale_count};
  }

  [[nodiscard]] constexpr std::span<const DigitalPortId> active_digital_ports()
      const noexcept {
    return {enabled_digital_ports.data(), enabled_digital_port_count};
  }

  [[nodiscard]] bool operator==(const CapturedBlockMetadata&) const = default;
};

// ---------------------------------------------------------------------------
// HardwareSystem bus commands, requests & response payloads
// ---------------------------------------------------------------------------

struct GetHardwareStatus {
  [[nodiscard]] bool operator==(const GetHardwareStatus&) const = default;
};

struct GetCapabilities {
  [[nodiscard]] bool operator==(const GetCapabilities&) const = default;
};

struct ValidateHardwareConfig {
  AcquisitionConfig config;
  std::optional<std::uint64_t> expected_config_revision = std::nullopt;

  [[nodiscard]] bool operator==(const ValidateHardwareConfig&) const = default;
};

struct ApplyHardwareConfig {
  AcquisitionConfig config;
  std::optional<std::uint64_t> expected_config_revision = std::nullopt;
  std::optional<std::string> holder_id = std::nullopt;
  // When set, a command still waiting behind a running capture at this time is
  // rejected with QueueFull instead of being applied after its caller gave up.
  std::optional<std::chrono::steady_clock::time_point> not_after = std::nullopt;

  [[nodiscard]] bool operator==(const ApplyHardwareConfig&) const = default;
};

struct HardwareConfigOperationResult {
  std::uint64_t config_revision = 0;
  bool applied = false;
  bool dry_run = false;
  AcquisitionConfig config;
  std::vector<std::string> warnings;

  [[nodiscard]] bool operator==(const HardwareConfigOperationResult&) const =
      default;
};

struct ExecuteBlockCapture {
  CaptureBufferTarget target;
  // Applies to this capture only; the active config stays as it is.
  std::optional<AcquisitionConfig> config_override = std::nullopt;
  std::optional<std::uint64_t> expected_config_revision = std::nullopt;
  std::optional<std::uint32_t> timeout_ms = std::nullopt;
  std::optional<std::string> holder_id = std::nullopt;
  std::string request_id;
};

struct ExecutePreviewCapture {
  using Response = HardwareResult<CapturedBlockMetadata>;

  CaptureBufferTarget target;
  std::optional<std::uint64_t> num_samples = std::nullopt;
  // At most capture_timeout_max_ms counts. With trigger mode auto the hardware
  // waits auto_trigger_ms of the active config on top.
  std::optional<std::uint32_t> timeout_ms = std::nullopt;
  // The live view this preview belongs to; 0 for a single preview.
  std::uint64_t stream_id = 0;
};

// Ends the previews of this and all earlier live views, also those that arrive
// later. Never touches block captures, single previews, or newer live views.
struct EndPreviewStream {
  // Must grow with every live view and never repeat.
  std::uint64_t stream_id = 0;

  [[nodiscard]] bool operator==(const EndPreviewStream&) const = default;
};

struct AbortCapture {
  std::optional<std::string> reason = std::nullopt;
  // When set, only the block capture with this request_id is aborted.
  std::optional<std::string> request_id = std::nullopt;

  [[nodiscard]] bool operator==(const AbortCapture&) const = default;
};

struct AcquireLease {
  std::string holder_id;
  std::optional<std::string> ws_client_id = std::nullopt;
  bool renew_only = false;

  [[nodiscard]] bool operator==(const AcquireLease&) const = default;
};

struct ReleaseLease {
  std::string holder_id;

  [[nodiscard]] bool operator==(const ReleaseLease&) const = default;
};

struct ForceReleaseLease {
  std::string reason;

  [[nodiscard]] bool operator==(const ForceReleaseLease&) const = default;
};

struct LeaseOperationResult {
  LeaseStatus lease;
  std::uint64_t config_revision = 0;

  [[nodiscard]] bool operator==(const LeaseOperationResult&) const = default;
};

struct ReleaseHardware {
  std::string reason;
  // Who is asking; needed while someone holds the manual lock.
  std::optional<std::string> holder_id = std::nullopt;

  [[nodiscard]] bool operator==(const ReleaseHardware&) const = default;
};

struct AcquireHardware {
  std::string reason;
  // Who is asking; needed while someone holds the manual lock.
  std::optional<std::string> holder_id = std::nullopt;

  [[nodiscard]] bool operator==(const AcquireHardware&) const = default;
};

struct HardwareLifecycleResult {
  HardwareState hardware_state = HardwareState::Disconnected;
  bool released = false;
  std::string message;

  [[nodiscard]] bool operator==(const HardwareLifecycleResult&) const = default;
};

struct NotifyWsClientDisconnected {
  std::string ws_client_id;

  [[nodiscard]] bool operator==(const NotifyWsClientDisconnected&) const =
      default;
};

// ---------------------------------------------------------------------------
// HardwareSystem bus events
// ---------------------------------------------------------------------------

struct HardwareConfigApplied {
  std::uint64_t config_revision = 0;
  AcquisitionConfig config;

  [[nodiscard]] bool operator==(const HardwareConfigApplied&) const = default;
};

struct HardwareStatusChanged {
  HardwareState state = HardwareState::Disconnected;
  DriverKind driver_kind = DriverKind::Mock;
  std::string profile_id;
  std::string variant;
  bool profile_matched = false;
  std::uint64_t config_revision = 0;
  std::optional<std::string> detail = std::nullopt;

  [[nodiscard]] bool operator==(const HardwareStatusChanged&) const = default;
};

struct CapabilitiesUpdated {
  DeviceCapabilities capabilities;

  [[nodiscard]] bool operator==(const CapabilitiesUpdated&) const = default;
};

struct LeaseChanged {
  LeaseStatus lease;
  std::string reason;

  [[nodiscard]] bool operator==(const LeaseChanged&) const = default;
};

struct HardwareReleasedEvent {
  std::string reason;

  [[nodiscard]] bool operator==(const HardwareReleasedEvent&) const = default;
};

struct HardwareAcquiredEvent {
  std::string variant;
  std::string profile_id;
  bool profile_matched = false;

  [[nodiscard]] bool operator==(const HardwareAcquiredEvent&) const = default;
};

struct BlockCaptureCompleted {
  std::string request_id;
  std::uint64_t config_revision = 0;
  CapturedBlockMetadata metadata;

  [[nodiscard]] bool operator==(const BlockCaptureCompleted&) const = default;
};

struct BlockCaptureFailed {
  std::string request_id;
  HardwareError error;

  [[nodiscard]] bool operator==(const BlockCaptureFailed&) const = default;
};

}  // namespace ws::systems::hardware

#endif  // SCOPE_LAB_SYSTEM_SYSTEMS_HARDWARE_HARDWARE_TYPES_H_
