#ifndef SCOPE_LAB_DETAILS_SYSTEMS_HARDWARE_DEVICE_PROFILE_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_HARDWARE_DEVICE_PROFILE_H_

#include <systems/hardware/hardware_types.h>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ws::systems::hardware::detail {

// Parsed static hardware capability profile loaded from config/profiles/*.json.
struct DeviceProfileData {
  std::string schema_version;
  std::string profile_id;
  std::string variant;
  std::string display_name;
  std::string vendor;
  std::string driver_family;
  std::string usb_vid;
  double bandwidth_mhz = 0.0;
  std::uint8_t analog_channel_count = 0;
  std::vector<AnalogChannelId> analog_channels;
  std::vector<Coupling> couplings;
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
  std::uint32_t auto_trigger_ms_max = 60000;
  bool awg_present = false;

  [[nodiscard]] DeviceCapabilities to_capabilities(
      DriverKind driver_kind, bool profile_matched = true) const;

  [[nodiscard]] bool operator==(const DeviceProfileData&) const = default;
};

// Loads and validates a single static device profile JSON file.
// Returns HardwareErrorCode::ProfileLoadFailed on unreadable/malformed/invalid
// JSON.
[[nodiscard]] HardwareResult<DeviceProfileData> load_device_profile_file(
    const std::filesystem::path& profile_path);

// Loads all *.json device profiles from profiles_dir in deterministic filename
// order. Returns HardwareErrorCode::ProfileLoadFailed if profiles_dir is
// unreadable or any *.json file fails parsing/validation.
[[nodiscard]] HardwareResult<std::vector<DeviceProfileData>>
load_device_profiles_dir(const std::filesystem::path& profiles_dir);

// Searches profiles_dir for a profile matching variant (ASCII
// case-insensitive). Returns std::nullopt when no profile matches, or
// HardwareErrorCode::ProfileLoadFailed if profiles_dir/JSON is invalid.
[[nodiscard]] HardwareResult<std::optional<DeviceProfileData>>
find_device_profile_for_variant(const std::filesystem::path& profiles_dir,
                                std::string_view variant);

// Intersects live driver capabilities with an optional matching static profile.
// - When profile matches live.variant, intersects ranges, FlexRes modes,
//   digital MSO capabilities, and trigger capabilities; sets
//   profile_matched = true.
// - When no matching profile is provided (or variant mismatches), returns
//   conservative live capabilities untouched with profile_matched = false.
[[nodiscard]] DeviceCapabilities intersect_capabilities(
    const DeviceCapabilities& live,
    const std::optional<DeviceProfileData>& profile);

// Validates an AcquisitionConfig against intersected DeviceCapabilities,
// enforcing FlexRes channel/digital-port ceilings, sample rate ceilings,
// voltage/probe/bandwidth ranges, trigger validity, and threshold bounds.
// Returns HardwareErrorCode::ConfigInvalid on any violation.
[[nodiscard]] HardwareResult<AcquisitionConfig>
validate_config_against_capabilities(const AcquisitionConfig& config,
                                     const DeviceCapabilities& capabilities);

}  // namespace ws::systems::hardware::detail

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_HARDWARE_DEVICE_PROFILE_H_
