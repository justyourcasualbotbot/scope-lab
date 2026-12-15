#include "details/systems/hardware/device_profile.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <nlohmann/json.hpp>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace ws::systems::hardware::detail {
namespace {

constexpr std::string_view kProfileSource = "hardware.profile";
constexpr std::string_view kValidateSource = "hardware.config";

[[nodiscard]] HardwareError make_profile_error(std::string message) {
  return ws::make_error(HardwareErrorCode::ProfileLoadFailed,
                        std::move(message), std::string(kProfileSource));
}

[[nodiscard]] HardwareError make_config_error(std::string message) {
  return ws::make_error(HardwareErrorCode::ConfigInvalid, std::move(message),
                        std::string(kValidateSource));
}

[[nodiscard]] bool iequals_ascii(std::string_view a,
                                 std::string_view b) noexcept {
  if (a.size() != b.size()) {
    return false;
  }
  for (std::size_t i = 0; i < a.size(); ++i) {
    const auto ca = std::tolower(static_cast<unsigned char>(a[i]));
    const auto cb = std::tolower(static_cast<unsigned char>(b[i]));
    if (ca != cb) {
      return false;
    }
  }
  return true;
}

template <typename T>
[[nodiscard]] bool contains_value(const std::vector<T>& vec,
                                  const T& value) noexcept {
  return std::ranges::find(vec, value) != vec.end();
}

template <typename T>
[[nodiscard]] std::vector<T> intersect_vectors(const std::vector<T>& a,
                                               const std::vector<T>& b) {
  std::vector<T> out;
  for (const auto& item : a) {
    if (contains_value(b, item) && !contains_value(out, item)) {
      out.push_back(item);
    }
  }
  return out;
}

[[nodiscard]] std::optional<AnalogChannelId> parse_analog_channel(
    std::string_view text) noexcept {
  if (text == "A") {
    return AnalogChannelId::A;
  }
  if (text == "B") {
    return AnalogChannelId::B;
  }
  if (text == "C") {
    return AnalogChannelId::C;
  }
  if (text == "D") {
    return AnalogChannelId::D;
  }
  return std::nullopt;
}

[[nodiscard]] std::optional<DigitalPortId> parse_digital_port(
    std::string_view text) noexcept {
  if (text == "PORT0") {
    return DigitalPortId::Port0;
  }
  if (text == "PORT1") {
    return DigitalPortId::Port1;
  }
  return std::nullopt;
}

[[nodiscard]] std::optional<Coupling> parse_coupling(
    std::string_view text) noexcept {
  if (text == "DC") {
    return Coupling::Dc;
  }
  if (text == "AC") {
    return Coupling::Ac;
  }
  return std::nullopt;
}

[[nodiscard]] std::optional<ProbeAttenuation> parse_probe_attenuation(
    std::int64_t val) noexcept {
  switch (val) {
    case 1:
      return ProbeAttenuation::X1;
    case 10:
      return ProbeAttenuation::X10;
    case 100:
      return ProbeAttenuation::X100;
    default:
      return std::nullopt;
  }
}

[[nodiscard]] std::optional<FlexResBits> parse_flexres_bits(
    std::int64_t val) noexcept {
  switch (val) {
    case 8:
      return FlexResBits::Bits8;
    case 12:
      return FlexResBits::Bits12;
    case 14:
      return FlexResBits::Bits14;
    case 15:
      return FlexResBits::Bits15;
    case 16:
      return FlexResBits::Bits16;
    default:
      return std::nullopt;
  }
}

[[nodiscard]] std::optional<FlexResBits> parse_flexres_key(
    std::string_view key) noexcept {
  if (key == "8") {
    return FlexResBits::Bits8;
  }
  if (key == "12") {
    return FlexResBits::Bits12;
  }
  if (key == "14") {
    return FlexResBits::Bits14;
  }
  if (key == "15") {
    return FlexResBits::Bits15;
  }
  if (key == "16") {
    return FlexResBits::Bits16;
  }
  return std::nullopt;
}

[[nodiscard]] std::optional<TriggerSource> parse_trigger_source(
    std::string_view text) noexcept {
  if (text == "A") {
    return TriggerSource::A;
  }
  if (text == "B") {
    return TriggerSource::B;
  }
  if (text == "C") {
    return TriggerSource::C;
  }
  if (text == "D") {
    return TriggerSource::D;
  }
  if (text == "EXT") {
    return TriggerSource::Ext;
  }
  if (text == "PORT0") {
    return TriggerSource::Port0;
  }
  if (text == "PORT1") {
    return TriggerSource::Port1;
  }
  return std::nullopt;
}

[[nodiscard]] std::optional<TriggerMode> parse_trigger_mode(
    std::string_view text) noexcept {
  if (text == "auto") {
    return TriggerMode::Auto;
  }
  if (text == "normal") {
    return TriggerMode::Normal;
  }
  if (text == "single") {
    return TriggerMode::Single;
  }
  if (text == "none") {
    return TriggerMode::None;
  }
  return std::nullopt;
}

[[nodiscard]] std::optional<TriggerDirection> parse_trigger_direction(
    std::string_view text) noexcept {
  if (text == "rising") {
    return TriggerDirection::Rising;
  }
  if (text == "falling") {
    return TriggerDirection::Falling;
  }
  if (text == "either") {
    return TriggerDirection::Either;
  }
  return std::nullopt;
}

[[nodiscard]] HardwareResult<std::string> require_non_empty_string(
    const nlohmann::json& obj, std::string_view key) {
  const auto it = obj.find(std::string(key));
  if (it == obj.end() || !it->is_string()) {
    return std::unexpected(make_profile_error("Missing or non-string field '" +
                                              std::string(key) + "'"));
  }
  std::string val = it->get<std::string>();
  if (val.empty()) {
    return std::unexpected(make_profile_error("Field '" + std::string(key) +
                                              "' must not be empty"));
  }
  return val;
}

[[nodiscard]] HardwareResult<double> require_finite_number(
    const nlohmann::json& obj, std::string_view key) {
  const auto it = obj.find(std::string(key));
  if (it == obj.end() || !it->is_number()) {
    return std::unexpected(make_profile_error("Missing or non-numeric field '" +
                                              std::string(key) + "'"));
  }
  const double val = it->get<double>();
  if (!std::isfinite(val)) {
    return std::unexpected(
        make_profile_error("Field '" + std::string(key) + "' must be finite"));
  }
  return val;
}

[[nodiscard]] HardwareResult<std::int64_t> require_int64(
    const nlohmann::json& obj, std::string_view key) {
  const auto it = obj.find(std::string(key));
  if (it == obj.end() || !it->is_number_integer()) {
    return std::unexpected(make_profile_error("Missing or non-integer field '" +
                                              std::string(key) + "'"));
  }
  return it->get<std::int64_t>();
}

[[nodiscard]] HardwareResult<bool> require_bool(const nlohmann::json& obj,
                                                std::string_view key) {
  const auto it = obj.find(std::string(key));
  if (it == obj.end() || !it->is_boolean()) {
    return std::unexpected(make_profile_error("Missing or non-boolean field '" +
                                              std::string(key) + "'"));
  }
  return it->get<bool>();
}

[[nodiscard]] HardwareResult<const nlohmann::json*> require_object(
    const nlohmann::json& obj, std::string_view key) {
  const auto it = obj.find(std::string(key));
  if (it == obj.end() || !it->is_object()) {
    return std::unexpected(make_profile_error(
        "Missing or non-object section '" + std::string(key) + "'"));
  }
  return &(*it);
}

[[nodiscard]] HardwareResult<const nlohmann::json*> require_array(
    const nlohmann::json& obj, std::string_view key) {
  const auto it = obj.find(std::string(key));
  if (it == obj.end() || !it->is_array()) {
    return std::unexpected(make_profile_error("Missing or non-array field '" +
                                              std::string(key) + "'"));
  }
  return &(*it);
}

[[nodiscard]] HardwareResult<ResolutionModeCapabilities> parse_resolution_mode(
    FlexResBits bits, const nlohmann::json& mode_obj) {
  if (!mode_obj.is_object()) {
    return std::unexpected(make_profile_error("Resolution mode '" +
                                              std::string(to_string(bits)) +
                                              "' must be a JSON object"));
  }

  ResolutionModeCapabilities mode;
  mode.resolution_bits = bits;

  const auto max_ch = require_int64(mode_obj, "max_analog_channels");
  if (!max_ch.has_value()) {
    return std::unexpected(max_ch.error());
  }
  if (*max_ch < 1 || std::cmp_greater(*max_ch, kAnalogChannelCount)) {
    return std::unexpected(
        make_profile_error("max_analog_channels out of range [1, 4]"));
  }
  mode.max_analog_channels = static_cast<std::uint8_t>(*max_ch);

  const auto dig_allowed = require_bool(mode_obj, "digital_ports_allowed");
  if (!dig_allowed.has_value()) {
    return std::unexpected(dig_allowed.error());
  }
  mode.digital_ports_allowed = *dig_allowed;

  const auto rates_obj =
      require_object(mode_obj, "max_sample_rate_hz_by_channels");
  if (!rates_obj.has_value()) {
    return std::unexpected(rates_obj.error());
  }
  for (const auto& [ch_key, rate_val] : (*rates_obj)->items()) {
    if (ch_key.size() != 1 || ch_key[0] < '1' || ch_key[0] > '4') {
      return std::unexpected(
          make_profile_error("Invalid channel-count key '" + ch_key +
                             "' in max_sample_rate_hz_by_channels"));
    }
    if (!rate_val.is_number()) {
      return std::unexpected(make_profile_error(
          "Non-numeric sample rate in max_sample_rate_hz_by_channels"));
    }
    const double hz = rate_val.get<double>();
    if (!std::isfinite(hz) || hz <= 0.0) {
      return std::unexpected(make_profile_error(
          "Sample rate in max_sample_rate_hz_by_channels must be positive"));
    }
    const auto idx = static_cast<std::size_t>(ch_key[0] - '1');
    mode.max_sample_rate_hz_by_channels[idx] = hz;
  }

  const auto max_buf = require_int64(mode_obj, "max_buffer_samples");
  if (!max_buf.has_value()) {
    return std::unexpected(max_buf.error());
  }
  if (*max_buf <= 0) {
    return std::unexpected(
        make_profile_error("max_buffer_samples must be positive"));
  }
  mode.max_buffer_samples = static_cast<std::uint64_t>(*max_buf);

  const auto adc_min = require_int64(mode_obj, "adc_count_min");
  if (!adc_min.has_value()) {
    return std::unexpected(adc_min.error());
  }
  const auto adc_max = require_int64(mode_obj, "adc_count_max");
  if (!adc_max.has_value()) {
    return std::unexpected(adc_max.error());
  }
  if (*adc_min < std::numeric_limits<std::int16_t>::min() ||
      *adc_max > std::numeric_limits<std::int16_t>::max() ||
      *adc_min >= *adc_max || *adc_max <= 0) {
    return std::unexpected(
        make_profile_error("Invalid adc_count_min/adc_count_max bounds"));
  }
  mode.adc_count_min = static_cast<std::int16_t>(*adc_min);
  mode.adc_count_max = static_cast<std::int16_t>(*adc_max);

  return mode;
}

[[nodiscard]] HardwareResult<void> parse_analog_channels_and_couplings(
    const nlohmann::json& analog, DeviceProfileData& out) {
  const auto ch_arr = require_array(analog, "channels");
  if (!ch_arr.has_value()) {
    return std::unexpected(ch_arr.error());
  }
  for (const auto& item : **ch_arr) {
    if (!item.is_string()) {
      return std::unexpected(
          make_profile_error("analog.channels must contain strings"));
    }
    const auto parsed = parse_analog_channel(item.get<std::string_view>());
    if (!parsed.has_value()) {
      return std::unexpected(make_profile_error("Unknown analog channel '" +
                                                item.get<std::string>() + "'"));
    }
    out.analog_channels.push_back(*parsed);
  }

  const auto coup_arr = require_array(analog, "couplings");
  if (!coup_arr.has_value()) {
    return std::unexpected(coup_arr.error());
  }
  for (const auto& item : **coup_arr) {
    if (!item.is_string()) {
      return std::unexpected(
          make_profile_error("analog.couplings must contain strings"));
    }
    const auto parsed = parse_coupling(item.get<std::string_view>());
    if (!parsed.has_value()) {
      return std::unexpected(make_profile_error("Unknown coupling '" +
                                                item.get<std::string>() + "'"));
    }
    out.couplings.push_back(*parsed);
  }
  return {};
}

[[nodiscard]] HardwareResult<void> parse_analog_ranges_and_probes(
    const nlohmann::json& analog, DeviceProfileData& out) {
  const auto ranges_arr = require_array(analog, "voltage_ranges_mv");
  if (!ranges_arr.has_value()) {
    return std::unexpected(ranges_arr.error());
  }
  for (const auto& item : **ranges_arr) {
    if (!item.is_number_integer() || item.get<std::int64_t>() <= 0) {
      return std::unexpected(make_profile_error(
          "analog.voltage_ranges_mv must contain positive integers"));
    }
    out.voltage_ranges_mv.push_back(
        static_cast<std::uint32_t>(item.get<std::int64_t>()));
  }
  if (out.voltage_ranges_mv.empty()) {
    return std::unexpected(
        make_profile_error("analog.voltage_ranges_mv must not be empty"));
  }

  const auto probes_arr = require_array(analog, "probe_attenuations");
  if (!probes_arr.has_value()) {
    return std::unexpected(probes_arr.error());
  }
  for (const auto& item : **probes_arr) {
    if (!item.is_number_integer()) {
      return std::unexpected(make_profile_error(
          "analog.probe_attenuations must contain integers"));
    }
    const auto parsed = parse_probe_attenuation(item.get<std::int64_t>());
    if (!parsed.has_value()) {
      return std::unexpected(
          make_profile_error("Unsupported probe attenuation value"));
    }
    out.probe_attenuations.push_back(*parsed);
  }
  if (out.probe_attenuations.empty()) {
    return std::unexpected(
        make_profile_error("analog.probe_attenuations must not be empty"));
  }

  if (const auto bw_it = analog.find("bandwidth_limiters_mhz");
      bw_it != analog.end()) {
    if (!bw_it->is_array()) {
      return std::unexpected(
          make_profile_error("analog.bandwidth_limiters_mhz must be an array"));
    }
    for (const auto& item : *bw_it) {
      if (!item.is_number_integer() || item.get<std::int64_t>() <= 0) {
        return std::unexpected(make_profile_error(
            "analog.bandwidth_limiters_mhz must contain positive integers"));
      }
      out.bandwidth_limiters_mhz.push_back(
          static_cast<std::uint32_t>(item.get<std::int64_t>()));
    }
  }
  return {};
}

[[nodiscard]] HardwareResult<void> parse_analog_resolution_modes(
    const nlohmann::json& analog, DeviceProfileData& out) {
  const auto modes_obj = require_object(analog, "resolution_modes");
  if (!modes_obj.has_value()) {
    return std::unexpected(modes_obj.error());
  }
  for (const auto& [bits_key, mode_val] : (*modes_obj)->items()) {
    const auto bits = parse_flexres_key(bits_key);
    if (!bits.has_value()) {
      return std::unexpected(make_profile_error(
          "Unsupported FlexRes resolution key '" + bits_key + "'"));
    }
    const auto parsed_mode = parse_resolution_mode(*bits, mode_val);
    if (!parsed_mode.has_value()) {
      return std::unexpected(parsed_mode.error());
    }
    out.resolution_modes.push_back(*parsed_mode);
  }
  if (out.resolution_modes.empty()) {
    return std::unexpected(
        make_profile_error("analog.resolution_modes must not be empty"));
  }

  std::ranges::sort(
      out.resolution_modes, [](const ResolutionModeCapabilities& lhs,
                               const ResolutionModeCapabilities& rhs) {
        return to_bits(lhs.resolution_bits) < to_bits(rhs.resolution_bits);
      });

  if (const auto flex_it = analog.find("flexres_resolutions_bits");
      flex_it != analog.end()) {
    if (!flex_it->is_array()) {
      return std::unexpected(make_profile_error(
          "analog.flexres_resolutions_bits must be an array"));
    }
    for (const auto& item : *flex_it) {
      if (!item.is_number_integer() ||
          !parse_flexres_bits(item.get<std::int64_t>()).has_value()) {
        return std::unexpected(make_profile_error(
            "Invalid resolution value in analog.flexres_resolutions_bits"));
      }
    }
  }
  return {};
}

[[nodiscard]] HardwareResult<void> parse_analog_section(
    const nlohmann::json& analog, DeviceProfileData& out) {
  const auto ch_count = require_int64(analog, "channel_count");
  if (!ch_count.has_value()) {
    return std::unexpected(ch_count.error());
  }
  if (*ch_count < 1 || std::cmp_greater(*ch_count, kAnalogChannelCount)) {
    return std::unexpected(
        make_profile_error("analog.channel_count out of range [1, 4]"));
  }
  out.analog_channel_count = static_cast<std::uint8_t>(*ch_count);

  if (const auto res = parse_analog_channels_and_couplings(analog, out);
      !res.has_value()) {
    return std::unexpected(res.error());
  }
  if (const auto res = parse_analog_ranges_and_probes(analog, out);
      !res.has_value()) {
    return std::unexpected(res.error());
  }
  return parse_analog_resolution_modes(analog, out);
}

[[nodiscard]] HardwareResult<DigitalPortDescriptor> parse_digital_port_entry(
    const nlohmann::json& port_obj) {
  if (!port_obj.is_object()) {
    return std::unexpected(
        make_profile_error("digital_mso.ports entries must be objects"));
  }
  const auto id_str = require_non_empty_string(port_obj, "id");
  if (!id_str.has_value()) {
    return std::unexpected(id_str.error());
  }
  const auto port_id = parse_digital_port(*id_str);
  if (!port_id.has_value()) {
    return std::unexpected(
        make_profile_error("Unknown digital port id '" + *id_str + "'"));
  }
  const auto bit_offset = require_int64(port_obj, "bit_offset");
  if (!bit_offset.has_value()) {
    return std::unexpected(bit_offset.error());
  }
  if (*bit_offset != 0 && *bit_offset != 8) {
    return std::unexpected(
        make_profile_error("digital_mso.ports bit_offset must be 0 or 8"));
  }
  const auto pins_arr = require_array(port_obj, "pins");
  if (!pins_arr.has_value()) {
    return std::unexpected(pins_arr.error());
  }
  DigitalPortDescriptor desc{
      .id = *port_id,
      .bit_offset = static_cast<std::uint8_t>(*bit_offset),
      .pins = {},
  };
  for (const auto& pin : **pins_arr) {
    if (!pin.is_string() || pin.get<std::string_view>().empty()) {
      return std::unexpected(make_profile_error(
          "digital_mso.ports pins must contain non-empty strings"));
    }
    desc.pins.push_back(pin.get<std::string>());
  }
  return desc;
}

[[nodiscard]] HardwareResult<void> parse_digital_section(
    const nlohmann::json& digital, DeviceProfileData& out) {
  const auto supported = require_bool(digital, "supported");
  if (!supported.has_value()) {
    return std::unexpected(supported.error());
  }
  out.digital_mso_supported = *supported;

  const auto ch_count = require_int64(digital, "channel_count");
  if (!ch_count.has_value()) {
    return std::unexpected(ch_count.error());
  }
  if (*ch_count < 0 || std::cmp_greater(*ch_count, kDigitalChannelCount)) {
    return std::unexpected(
        make_profile_error("digital_mso.channel_count out of range [0, 16]"));
  }
  out.digital_channel_count = static_cast<std::uint8_t>(*ch_count);

  const auto ports_arr = require_array(digital, "ports");
  if (!ports_arr.has_value()) {
    return std::unexpected(ports_arr.error());
  }
  for (const auto& port_obj : **ports_arr) {
    auto desc = parse_digital_port_entry(port_obj);
    if (!desc.has_value()) {
      return std::unexpected(desc.error());
    }
    out.digital_ports.push_back(std::move(*desc));
  }

  const auto min_v = require_finite_number(digital, "logic_threshold_min_v");
  if (!min_v.has_value()) {
    return std::unexpected(min_v.error());
  }
  const auto max_v = require_finite_number(digital, "logic_threshold_max_v");
  if (!max_v.has_value()) {
    return std::unexpected(max_v.error());
  }
  const auto def_v =
      require_finite_number(digital, "logic_threshold_default_v");
  if (!def_v.has_value()) {
    return std::unexpected(def_v.error());
  }
  if (*min_v >= *max_v || *def_v < *min_v || *def_v > *max_v) {
    return std::unexpected(
        make_profile_error("Invalid digital_mso logic threshold bounds"));
  }
  out.logic_threshold_min_v = *min_v;
  out.logic_threshold_max_v = *max_v;
  out.logic_threshold_default_v = *def_v;

  const auto dig_rate = require_finite_number(digital, "max_sample_rate_hz");
  if (!dig_rate.has_value()) {
    return std::unexpected(dig_rate.error());
  }
  if (*dig_rate < 0.0 || (out.digital_mso_supported && *dig_rate <= 0.0)) {
    return std::unexpected(
        make_profile_error("Invalid digital_mso.max_sample_rate_hz"));
  }
  out.digital_max_sample_rate_hz = *dig_rate;

  return {};
}

[[nodiscard]] HardwareResult<void> parse_trigger_section(
    const nlohmann::json& trigger, DeviceProfileData& out) {
  const auto src_arr = require_array(trigger, "sources");
  if (!src_arr.has_value()) {
    return std::unexpected(src_arr.error());
  }
  for (const auto& item : **src_arr) {
    if (!item.is_string()) {
      return std::unexpected(
          make_profile_error("trigger.sources must contain strings"));
    }
    const auto parsed = parse_trigger_source(item.get<std::string_view>());
    if (!parsed.has_value()) {
      return std::unexpected(make_profile_error("Unknown trigger source '" +
                                                item.get<std::string>() + "'"));
    }
    out.trigger_sources.push_back(*parsed);
  }

  const auto mode_arr = require_array(trigger, "modes");
  if (!mode_arr.has_value()) {
    return std::unexpected(mode_arr.error());
  }
  for (const auto& item : **mode_arr) {
    if (!item.is_string()) {
      return std::unexpected(
          make_profile_error("trigger.modes must contain strings"));
    }
    const auto parsed = parse_trigger_mode(item.get<std::string_view>());
    if (!parsed.has_value()) {
      return std::unexpected(make_profile_error("Unknown trigger mode '" +
                                                item.get<std::string>() + "'"));
    }
    out.trigger_modes.push_back(*parsed);
  }

  const auto dir_arr = require_array(trigger, "directions");
  if (!dir_arr.has_value()) {
    return std::unexpected(dir_arr.error());
  }
  for (const auto& item : **dir_arr) {
    if (!item.is_string()) {
      return std::unexpected(
          make_profile_error("trigger.directions must contain strings"));
    }
    const auto parsed = parse_trigger_direction(item.get<std::string_view>());
    if (!parsed.has_value()) {
      return std::unexpected(make_profile_error("Unknown trigger direction '" +
                                                item.get<std::string>() + "'"));
    }
    out.trigger_directions.push_back(*parsed);
  }

  const auto auto_max = require_int64(trigger, "auto_trigger_ms_max");
  if (!auto_max.has_value()) {
    return std::unexpected(auto_max.error());
  }
  if (*auto_max < 0 ||
      std::cmp_greater(*auto_max, std::numeric_limits<std::uint32_t>::max())) {
    return std::unexpected(
        make_profile_error("trigger.auto_trigger_ms_max out of range"));
  }
  out.auto_trigger_ms_max = static_cast<std::uint32_t>(*auto_max);

  return {};
}

[[nodiscard]] std::vector<ResolutionModeCapabilities>
intersect_resolution_modes(
    const std::vector<ResolutionModeCapabilities>& live_modes,
    const std::vector<ResolutionModeCapabilities>& prof_modes,
    std::uint8_t max_device_channels) {
  std::vector<ResolutionModeCapabilities> result;
  for (const auto& live_m : live_modes) {
    const auto it = std::ranges::find_if(
        prof_modes, [&](const ResolutionModeCapabilities& pm) {
          return pm.resolution_bits == live_m.resolution_bits;
        });
    if (it == prof_modes.end()) {
      continue;
    }
    const auto& prof_m = *it;
    ResolutionModeCapabilities merged;
    merged.resolution_bits = live_m.resolution_bits;
    merged.max_analog_channels =
        std::min({live_m.max_analog_channels, prof_m.max_analog_channels,
                  max_device_channels});
    merged.digital_ports_allowed =
        live_m.digital_ports_allowed && prof_m.digital_ports_allowed;
    for (std::size_t c = 0; c < kAnalogChannelCount; ++c) {
      if (c + 1 <= merged.max_analog_channels &&
          live_m.max_sample_rate_hz_by_channels[c] > 0.0 &&
          prof_m.max_sample_rate_hz_by_channels[c] > 0.0) {
        merged.max_sample_rate_hz_by_channels[c] =
            std::min(live_m.max_sample_rate_hz_by_channels[c],
                     prof_m.max_sample_rate_hz_by_channels[c]);
      } else {
        merged.max_sample_rate_hz_by_channels[c] = 0.0;
      }
    }
    merged.max_buffer_samples =
        std::min(live_m.max_buffer_samples, prof_m.max_buffer_samples);
    merged.adc_count_min = std::max(live_m.adc_count_min, prof_m.adc_count_min);
    merged.adc_count_max = std::min(live_m.adc_count_max, prof_m.adc_count_max);
    if (merged.max_analog_channels > 0 && merged.max_buffer_samples > 0 &&
        merged.adc_count_min < merged.adc_count_max) {
      result.push_back(merged);
    }
  }
  std::ranges::sort(result, [](const ResolutionModeCapabilities& lhs,
                               const ResolutionModeCapabilities& rhs) {
    return to_bits(lhs.resolution_bits) < to_bits(rhs.resolution_bits);
  });
  return result;
}

[[nodiscard]] std::vector<DigitalPortDescriptor> intersect_digital_ports(
    const std::vector<DigitalPortDescriptor>& live_ports,
    const std::vector<DigitalPortDescriptor>& prof_ports) {
  std::vector<DigitalPortDescriptor> out;
  for (const auto& lp : live_ports) {
    const auto it = std::ranges::find_if(
        prof_ports,
        [&](const DigitalPortDescriptor& pp) { return pp.id == lp.id; });
    if (it == prof_ports.end()) {
      continue;
    }
    DigitalPortDescriptor merged = *it;
    if (merged.pins.empty()) {
      merged.pins = lp.pins;
    }
    out.push_back(std::move(merged));
  }
  return out;
}

struct ChannelValidationSummary {
  std::size_t enabled_analog_count = 0;
  std::array<bool, kAnalogChannelCount> analog_enabled{};
  std::size_t enabled_digital_count = 0;
  std::array<bool, kDigitalPortCount> digital_enabled{};
};

[[nodiscard]] HardwareResult<void> validate_analog_channels(
    const AcquisitionConfig& config, const DeviceCapabilities& capabilities,
    const ResolutionModeCapabilities& mode, ChannelValidationSummary& summary) {
  std::array<bool, kAnalogChannelCount> seen{};
  for (const auto& ch : config.channels) {
    const std::size_t idx = analog_channel_index(ch.channel);
    if (idx >= kAnalogChannelCount ||
        idx >= capabilities.analog_channel_count) {
      return std::unexpected(make_config_error(
          "Analog channel '" + std::string(to_string(ch.channel)) +
          "' is not supported by this device"));
    }
    if (seen[idx]) {
      return std::unexpected(make_config_error(
          "Duplicate configuration entry for analog channel '" +
          std::string(to_string(ch.channel)) + "'"));
    }
    seen[idx] = true;

    if (!contains_value(capabilities.couplings, ch.coupling)) {
      return std::unexpected(make_config_error(
          "Unsupported coupling '" + std::string(to_string(ch.coupling)) +
          "' on channel " + std::string(to_string(ch.channel))));
    }
    if (!contains_value(capabilities.voltage_ranges_mv, ch.range_mv)) {
      return std::unexpected(make_config_error(
          "Unsupported voltage range " + std::to_string(ch.range_mv) +
          " mV on channel " + std::string(to_string(ch.channel))));
    }
    if (!contains_value(capabilities.probe_attenuations,
                        ch.probe_attenuation)) {
      return std::unexpected(
          make_config_error("Unsupported probe attenuation on channel " +
                            std::string(to_string(ch.channel))));
    }
    if (ch.bandwidth_limit_mhz != 0 &&
        !contains_value(capabilities.bandwidth_limiters_mhz,
                        ch.bandwidth_limit_mhz)) {
      return std::unexpected(make_config_error(
          "Unsupported bandwidth limiter " +
          std::to_string(ch.bandwidth_limit_mhz) + " MHz on channel " +
          std::string(to_string(ch.channel))));
    }
    if (!std::isfinite(ch.offset_v)) {
      return std::unexpected(
          make_config_error("Non-finite analog offset_v on channel " +
                            std::string(to_string(ch.channel))));
    }
    if (ch.enabled) {
      summary.analog_enabled[idx] = true;
      ++summary.enabled_analog_count;
    }
  }

  if (summary.enabled_analog_count > mode.max_analog_channels) {
    return std::unexpected(make_config_error(
        "FlexRes " + std::string(to_string(config.resolution_bits)) +
        "-bit mode allows at most " + std::to_string(mode.max_analog_channels) +
        " enabled analog channel(s), got " +
        std::to_string(summary.enabled_analog_count)));
  }

  return {};
}

[[nodiscard]] HardwareResult<void> validate_digital_ports(
    const AcquisitionConfig& config, const DeviceCapabilities& capabilities,
    const ResolutionModeCapabilities& mode, ChannelValidationSummary& summary) {
  std::array<bool, kDigitalPortCount> seen{};
  for (const auto& dp : config.digital_ports) {
    const std::size_t idx = digital_port_index(dp.port);
    if (idx >= kDigitalPortCount) {
      return std::unexpected(make_config_error("Invalid digital port id"));
    }
    if (seen[idx]) {
      return std::unexpected(
          make_config_error("Duplicate configuration entry for digital port '" +
                            std::string(to_string(dp.port)) + "'"));
    }
    seen[idx] = true;

    if (!std::isfinite(dp.threshold_v) ||
        dp.threshold_v < capabilities.logic_threshold_min_v ||
        dp.threshold_v > capabilities.logic_threshold_max_v) {
      return std::unexpected(make_config_error("Digital threshold on " +
                                               std::string(to_string(dp.port)) +
                                               " is out of bounds"));
    }

    if (!dp.enabled) {
      continue;
    }
    if (!capabilities.digital_mso_supported) {
      return std::unexpected(
          make_config_error("Digital MSO ports are not supported by device"));
    }
    if (!mode.digital_ports_allowed) {
      return std::unexpected(make_config_error(
          "FlexRes " + std::string(to_string(config.resolution_bits)) +
          "-bit mode does not permit enabled digital MSO ports"));
    }
    const bool port_supported = std::ranges::any_of(
        capabilities.digital_ports,
        [&](const DigitalPortDescriptor& desc) { return desc.id == dp.port; });
    if (!port_supported) {
      return std::unexpected(
          make_config_error("Digital port '" + std::string(to_string(dp.port)) +
                            "' is not supported by this device"));
    }
    summary.digital_enabled[idx] = true;
    ++summary.enabled_digital_count;
  }

  return {};
}

[[nodiscard]] HardwareResult<void> validate_trigger(
    const TriggerConfig& trigger, const DeviceCapabilities& capabilities,
    const ChannelValidationSummary& summary) {
  if (!contains_value(capabilities.trigger_modes, trigger.mode)) {
    return std::unexpected(
        make_config_error("Unsupported trigger mode '" +
                          std::string(to_string(trigger.mode)) + "'"));
  }
  if (!contains_value(capabilities.trigger_sources, trigger.source)) {
    return std::unexpected(
        make_config_error("Unsupported trigger source '" +
                          std::string(to_string(trigger.source)) + "'"));
  }
  if (!contains_value(capabilities.trigger_directions, trigger.direction)) {
    return std::unexpected(
        make_config_error("Unsupported trigger direction '" +
                          std::string(to_string(trigger.direction)) + "'"));
  }
  if (!std::isfinite(trigger.threshold_v)) {
    return std::unexpected(
        make_config_error("Trigger threshold_v must be finite"));
  }
  if (trigger.auto_trigger_ms > capabilities.auto_trigger_ms_max) {
    return std::unexpected(make_config_error(
        "Trigger auto_trigger_ms exceeds device maximum (" +
        std::to_string(capabilities.auto_trigger_ms_max) + " ms)"));
  }

  const bool is_port0 = trigger.source == TriggerSource::Port0;
  const bool is_port1 = trigger.source == TriggerSource::Port1;
  if (trigger.digital_pin.has_value()) {
    const std::uint8_t pin = *trigger.digital_pin;
    if (is_port0) {
      if (pin > 7) {
        return std::unexpected(
            make_config_error("PORT0 trigger digital_pin must be in [0, 7]"));
      }
    } else if (is_port1) {
      if (pin < 8 || pin > 15) {
        return std::unexpected(
            make_config_error("PORT1 trigger digital_pin must be in [8, 15]"));
      }
    } else {
      return std::unexpected(make_config_error(
          "trigger.digital_pin is only valid when trigger.source is PORT0 or "
          "PORT1"));
    }
  }

  if (trigger.mode == TriggerMode::None) {
    return {};
  }

  switch (trigger.source) {
    case TriggerSource::A:
    case TriggerSource::B:
    case TriggerSource::C:
    case TriggerSource::D: {
      const auto ch_idx = static_cast<std::size_t>(trigger.source);
      if (!summary.analog_enabled[ch_idx]) {
        return std::unexpected(make_config_error(
            "Analog trigger source '" + std::string(to_string(trigger.source)) +
            "' must be enabled"));
      }
      break;
    }
    case TriggerSource::Port0:
      if (!summary.digital_enabled[0]) {
        return std::unexpected(
            make_config_error("Digital trigger source PORT0 must be enabled"));
      }
      break;
    case TriggerSource::Port1:
      if (!summary.digital_enabled[1]) {
        return std::unexpected(
            make_config_error("Digital trigger source PORT1 must be enabled"));
      }
      break;
    case TriggerSource::Ext:
      break;
  }

  return {};
}

}  // namespace

DeviceCapabilities DeviceProfileData::to_capabilities(
    DriverKind driver_kind, bool profile_matched) const {
  return DeviceCapabilities{
      .profile_id = profile_id,
      .variant = variant,
      .display_name = display_name,
      .driver_family = driver_family,
      .driver_kind = driver_kind,
      .profile_matched = profile_matched,
      .bandwidth_mhz = bandwidth_mhz,
      .analog_channel_count = analog_channel_count,
      .couplings = couplings,
      .voltage_ranges_mv = voltage_ranges_mv,
      .probe_attenuations = probe_attenuations,
      .bandwidth_limiters_mhz = bandwidth_limiters_mhz,
      .resolution_modes = resolution_modes,
      .digital_mso_supported = digital_mso_supported,
      .digital_channel_count = digital_channel_count,
      .digital_ports = digital_ports,
      .logic_threshold_min_v = logic_threshold_min_v,
      .logic_threshold_max_v = logic_threshold_max_v,
      .logic_threshold_default_v = logic_threshold_default_v,
      .digital_max_sample_rate_hz = digital_max_sample_rate_hz,
      .trigger_sources = trigger_sources,
      .trigger_modes = trigger_modes,
      .trigger_directions = trigger_directions,
      .auto_trigger_ms_max = auto_trigger_ms_max,
      .awg_present = awg_present,
  };
}

HardwareResult<DeviceProfileData> load_device_profile_file(
    const std::filesystem::path& profile_path) {
  std::ifstream input(profile_path, std::ios::in | std::ios::binary);
  if (!input.is_open()) {
    return std::unexpected(make_profile_error(
        "Failed to open device profile file: " + profile_path.string()));
  }

  std::ostringstream buffer;
  buffer << input.rdbuf();
  if (input.bad()) {
    return std::unexpected(make_profile_error(
        "Failed to read device profile file: " + profile_path.string()));
  }

  nlohmann::json doc;
  try {
    doc = nlohmann::json::parse(buffer.str());
  } catch (const nlohmann::json::exception& ex) {
    return std::unexpected(
        make_profile_error("Failed to parse device profile JSON '" +
                           profile_path.string() + "': " + ex.what()));
  }

  if (!doc.is_object()) {
    return std::unexpected(
        make_profile_error("Device profile root must be a JSON object"));
  }

  DeviceProfileData data;

  const auto schema_ver = require_non_empty_string(doc, "schema_version");
  if (!schema_ver.has_value()) {
    return std::unexpected(schema_ver.error());
  }
  data.schema_version = *schema_ver;

  const auto profile_id = require_non_empty_string(doc, "profile_id");
  if (!profile_id.has_value()) {
    return std::unexpected(profile_id.error());
  }
  data.profile_id = *profile_id;

  const auto variant = require_non_empty_string(doc, "variant");
  if (!variant.has_value()) {
    return std::unexpected(variant.error());
  }
  data.variant = *variant;

  const auto display_name = require_non_empty_string(doc, "display_name");
  if (!display_name.has_value()) {
    return std::unexpected(display_name.error());
  }
  data.display_name = *display_name;

  if (const auto it = doc.find("vendor"); it != doc.end() && it->is_string()) {
    data.vendor = it->get<std::string>();
  }

  const auto driver_family = require_non_empty_string(doc, "driver_family");
  if (!driver_family.has_value()) {
    return std::unexpected(driver_family.error());
  }
  data.driver_family = *driver_family;

  if (const auto it = doc.find("usb_vid"); it != doc.end() && it->is_string()) {
    data.usb_vid = it->get<std::string>();
  }

  const auto bw = require_finite_number(doc, "bandwidth_mhz");
  if (!bw.has_value()) {
    return std::unexpected(bw.error());
  }
  if (*bw <= 0.0) {
    return std::unexpected(
        make_profile_error("bandwidth_mhz must be positive"));
  }
  data.bandwidth_mhz = *bw;

  const auto analog = require_object(doc, "analog");
  if (!analog.has_value()) {
    return std::unexpected(analog.error());
  }
  if (const auto res = parse_analog_section(**analog, data); !res.has_value()) {
    return std::unexpected(res.error());
  }

  const auto digital = require_object(doc, "digital_mso");
  if (!digital.has_value()) {
    return std::unexpected(digital.error());
  }
  if (const auto res = parse_digital_section(**digital, data);
      !res.has_value()) {
    return std::unexpected(res.error());
  }

  const auto trigger = require_object(doc, "trigger");
  if (!trigger.has_value()) {
    return std::unexpected(trigger.error());
  }
  if (const auto res = parse_trigger_section(**trigger, data);
      !res.has_value()) {
    return std::unexpected(res.error());
  }

  const auto awg = require_object(doc, "awg");
  if (!awg.has_value()) {
    return std::unexpected(awg.error());
  }
  const auto awg_present = require_bool(**awg, "present");
  if (!awg_present.has_value()) {
    return std::unexpected(awg_present.error());
  }
  data.awg_present = *awg_present;

  return data;
}

HardwareResult<std::vector<DeviceProfileData>> load_device_profiles_dir(
    const std::filesystem::path& profiles_dir) {
  std::error_code ec;
  if (!std::filesystem::exists(profiles_dir, ec) || ec ||
      !std::filesystem::is_directory(profiles_dir, ec) || ec) {
    return std::unexpected(make_profile_error(
        "Device profiles directory does not exist or is unreadable: " +
        profiles_dir.string()));
  }

  std::vector<std::filesystem::path> json_files;
  for (const auto& entry :
       std::filesystem::directory_iterator(profiles_dir, ec)) {
    if (ec) {
      return std::unexpected(
          make_profile_error("Failed to iterate device profiles directory: " +
                             profiles_dir.string()));
    }
    if (entry.is_regular_file(ec) && !ec &&
        entry.path().extension() == ".json") {
      json_files.push_back(entry.path());
    }
  }
  std::ranges::sort(json_files);

  std::vector<DeviceProfileData> profiles;
  profiles.reserve(json_files.size());
  for (const auto& file_path : json_files) {
    auto loaded = load_device_profile_file(file_path);
    if (!loaded.has_value()) {
      return std::unexpected(loaded.error());
    }
    profiles.push_back(std::move(*loaded));
  }
  return profiles;
}

HardwareResult<std::optional<DeviceProfileData>>
find_device_profile_for_variant(const std::filesystem::path& profiles_dir,
                                std::string_view variant) {
  if (profiles_dir.empty()) {
    return std::optional<DeviceProfileData>{std::nullopt};
  }
  auto profiles = load_device_profiles_dir(profiles_dir);
  if (!profiles.has_value()) {
    return std::unexpected(profiles.error());
  }
  for (auto& profile : *profiles) {
    if (iequals_ascii(profile.variant, variant)) {
      return std::optional<DeviceProfileData>{std::move(profile)};
    }
  }
  return std::optional<DeviceProfileData>{std::nullopt};
}

DeviceCapabilities intersect_capabilities(
    const DeviceCapabilities& live,
    const std::optional<DeviceProfileData>& profile) {
  DeviceCapabilities result = live;
  if (!profile.has_value() || !iequals_ascii(live.variant, profile->variant)) {
    result.profile_matched = false;
    return result;
  }

  result.profile_matched = true;
  result.profile_id = profile->profile_id;
  if (!profile->display_name.empty()) {
    result.display_name = profile->display_name;
  }
  if (!profile->driver_family.empty()) {
    result.driver_family = profile->driver_family;
  }

  if (live.bandwidth_mhz > 0.0 && profile->bandwidth_mhz > 0.0) {
    result.bandwidth_mhz = std::min(live.bandwidth_mhz, profile->bandwidth_mhz);
  } else if (profile->bandwidth_mhz > 0.0) {
    result.bandwidth_mhz = profile->bandwidth_mhz;
  }

  result.analog_channel_count =
      std::min(live.analog_channel_count, profile->analog_channel_count);
  result.couplings = intersect_vectors(live.couplings, profile->couplings);
  result.voltage_ranges_mv =
      intersect_vectors(live.voltage_ranges_mv, profile->voltage_ranges_mv);
  result.probe_attenuations =
      intersect_vectors(live.probe_attenuations, profile->probe_attenuations);
  result.bandwidth_limiters_mhz = intersect_vectors(
      live.bandwidth_limiters_mhz, profile->bandwidth_limiters_mhz);
  result.resolution_modes = intersect_resolution_modes(
      live.resolution_modes, profile->resolution_modes,
      result.analog_channel_count);

  result.digital_mso_supported =
      live.digital_mso_supported && profile->digital_mso_supported;
  if (!result.digital_mso_supported) {
    result.digital_channel_count = 0;
    result.digital_ports.clear();
    result.digital_max_sample_rate_hz = 0.0;
  } else {
    result.digital_channel_count =
        std::min(live.digital_channel_count, profile->digital_channel_count);
    result.digital_ports =
        intersect_digital_ports(live.digital_ports, profile->digital_ports);
    result.logic_threshold_min_v =
        std::max(live.logic_threshold_min_v, profile->logic_threshold_min_v);
    result.logic_threshold_max_v =
        std::min(live.logic_threshold_max_v, profile->logic_threshold_max_v);
    if (result.logic_threshold_min_v <= result.logic_threshold_max_v) {
      result.logic_threshold_default_v = std::clamp(
          profile->logic_threshold_default_v, result.logic_threshold_min_v,
          result.logic_threshold_max_v);
    }
    result.digital_max_sample_rate_hz = std::min(
        live.digital_max_sample_rate_hz, profile->digital_max_sample_rate_hz);
  }

  result.trigger_sources =
      intersect_vectors(live.trigger_sources, profile->trigger_sources);
  if (!result.digital_mso_supported) {
    std::erase_if(result.trigger_sources, [](TriggerSource src) {
      return src == TriggerSource::Port0 || src == TriggerSource::Port1;
    });
  }
  result.trigger_modes =
      intersect_vectors(live.trigger_modes, profile->trigger_modes);
  result.trigger_directions =
      intersect_vectors(live.trigger_directions, profile->trigger_directions);
  result.auto_trigger_ms_max =
      std::min(live.auto_trigger_ms_max, profile->auto_trigger_ms_max);
  result.awg_present = live.awg_present && profile->awg_present;

  return result;
}

HardwareResult<AcquisitionConfig> validate_config_against_capabilities(
    const AcquisitionConfig& config, const DeviceCapabilities& capabilities) {
  const ResolutionModeCapabilities* mode =
      capabilities.find_resolution_mode(config.resolution_bits);
  if (mode == nullptr) {
    return std::unexpected(make_config_error(
        "Resolution " + std::string(to_string(config.resolution_bits)) +
        "-bit is not supported by this device"));
  }

  if (config.num_samples == 0 ||
      config.num_samples > mode->max_buffer_samples) {
    return std::unexpected(
        make_config_error("num_samples must be in [1, " +
                          std::to_string(mode->max_buffer_samples) + "]"));
  }

  if (!std::isfinite(config.sample_rate_hz) || config.sample_rate_hz <= 0.0) {
    return std::unexpected(
        make_config_error("sample_rate_hz must be finite and positive"));
  }

  if (!std::isfinite(config.pre_trigger_ratio) ||
      config.pre_trigger_ratio < 0.0 || config.pre_trigger_ratio > 1.0) {
    return std::unexpected(
        make_config_error("pre_trigger_ratio must be within [0.0, 1.0]"));
  }

  ChannelValidationSummary summary;
  if (const auto res =
          validate_analog_channels(config, capabilities, *mode, summary);
      !res.has_value()) {
    return std::unexpected(res.error());
  }

  if (const auto res =
          validate_digital_ports(config, capabilities, *mode, summary);
      !res.has_value()) {
    return std::unexpected(res.error());
  }

  if (summary.enabled_analog_count == 0 && summary.enabled_digital_count == 0) {
    return std::unexpected(make_config_error(
        "At least one analog channel or digital port must be enabled"));
  }

  if (summary.enabled_analog_count > 0) {
    const double max_rate =
        mode->max_sample_rate_for_channels(summary.enabled_analog_count);
    if (max_rate <= 0.0 || config.sample_rate_hz > max_rate) {
      return std::unexpected(make_config_error(
          "sample_rate_hz exceeds maximum supported rate for " +
          std::string(to_string(config.resolution_bits)) + "-bit mode with " +
          std::to_string(summary.enabled_analog_count) + " analog channel(s)"));
    }
  }

  if (summary.enabled_digital_count > 0) {
    if (capabilities.digital_max_sample_rate_hz <= 0.0 ||
        config.sample_rate_hz > capabilities.digital_max_sample_rate_hz) {
      return std::unexpected(make_config_error(
          "sample_rate_hz exceeds digital MSO maximum sample rate"));
    }
  }

  if (const auto res = validate_trigger(config.trigger, capabilities, summary);
      !res.has_value()) {
    return std::unexpected(res.error());
  }

  return config;
}

}  // namespace ws::systems::hardware::detail
