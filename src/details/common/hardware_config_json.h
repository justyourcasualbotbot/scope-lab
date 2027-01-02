#ifndef SCOPE_LAB_DETAILS_COMMON_HARDWARE_CONFIG_JSON_H_
#define SCOPE_LAB_DETAILS_COMMON_HARDWARE_CONFIG_JSON_H_

// AcquisitionConfig as JSON, shared by the REST layer and the settings profiles
// (complete configs) and AcquisitionSystem (partial per-capture overrides).

#include <systems/hardware/hardware_types.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <expected>
#include <initializer_list>
#include <limits>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "details/common/json_helpers.h"

namespace ws::details::common {

// Finds the enumerator whose to_string() equals text.
template <typename Enum>
[[nodiscard]] constexpr std::optional<Enum> enum_from_string(
    std::string_view text, std::initializer_list<Enum> values) noexcept {
  for (const Enum value : values) {
    if (to_string(value) == text) {
      return value;
    }
  }
  return std::nullopt;
}

[[nodiscard]] constexpr auto parse_hw_analog_channel(
    std::string_view text) noexcept {
  using enum ws::systems::hardware::AnalogChannelId;
  return enum_from_string(text, {A, B, C, D});
}

[[nodiscard]] constexpr auto parse_hw_digital_port(
    std::string_view text) noexcept {
  using enum ws::systems::hardware::DigitalPortId;
  return enum_from_string(text, {Port0, Port1});
}

[[nodiscard]] constexpr auto parse_coupling(std::string_view text) noexcept {
  using enum ws::systems::hardware::Coupling;
  return enum_from_string(text, {Dc, Ac});
}

[[nodiscard]] constexpr auto parse_trigger_source(
    std::string_view text) noexcept {
  using enum ws::systems::hardware::TriggerSource;
  return enum_from_string(text, {A, B, C, D, Ext, Port0, Port1});
}

[[nodiscard]] constexpr auto parse_trigger_mode(
    std::string_view text) noexcept {
  using enum ws::systems::hardware::TriggerMode;
  return enum_from_string(text, {Auto, Normal, Single, None});
}

[[nodiscard]] constexpr auto parse_trigger_direction(
    std::string_view text) noexcept {
  using enum ws::systems::hardware::TriggerDirection;
  return enum_from_string(text, {Rising, Falling, Either});
}

[[nodiscard]] constexpr auto parse_flexres_key(std::string_view text) noexcept {
  using enum ws::systems::hardware::FlexResBits;
  return enum_from_string(text, {Bits8, Bits12, Bits14, Bits15, Bits16});
}

[[nodiscard]] constexpr std::optional<ws::systems::hardware::FlexResBits>
parse_flexres_bits(std::int64_t value) noexcept {
  using enum ws::systems::hardware::FlexResBits;
  for (const auto bits : {Bits8, Bits12, Bits14, Bits15, Bits16}) {
    if (std::cmp_equal(ws::systems::hardware::to_bits(bits), value)) {
      return bits;
    }
  }
  return std::nullopt;
}

[[nodiscard]] constexpr std::optional<ws::systems::hardware::ProbeAttenuation>
parse_probe_attenuation(std::int64_t value) noexcept {
  using enum ws::systems::hardware::ProbeAttenuation;
  for (const auto factor : {X1, X10, X100}) {
    if (std::cmp_equal(ws::systems::hardware::to_factor(factor), value)) {
      return factor;
    }
  }
  return std::nullopt;
}

struct ConfigJsonError {
  std::string message;
  // The value names a channel, port, or pin that does not exist.
  bool invalid_channel = false;
  // Below the config, for example "channels[1].range_mv"; empty for the config
  // itself and for an unknown field.
  std::string field_path;
  // The name is the client's own and could look like the path of another field.
  bool unknown_field = false;
};

template <typename T>
using ConfigJsonResult = std::expected<T, ConfigJsonError>;

enum class ConfigJsonMode : std::uint8_t {
  Complete,  // Every schema-required field must be present.
  Merge,     // Absent fields keep the value they already have.
};

namespace config_json {

using FieldNames = std::initializer_list<std::string_view>;

// Puts the name of the surrounding field or list entry in front.
[[nodiscard]] inline ConfigJsonError inside(std::string outer,
                                            ConfigJsonError error) {
  if (error.unknown_field) {
    return error;
  }
  if (!error.field_path.empty() && !error.field_path.starts_with('[')) {
    outer += '.';
  }
  error.field_path.insert(0, outer);
  return error;
}

// Reads the fields of one JSON object and remembers the first problem found.
class ObjectReader {
 public:
  ObjectReader(const nlohmann::json& obj, std::string_view type,
               FieldNames required, FieldNames optional)
      : obj_(obj), type_(type) {
    if (!obj.is_object()) {
      error_ = {.message = std::string(type) + " must be a JSON object",
                .field_path = {}};
      return;
    }
    for (const auto& [key, _] : obj.items()) {
      if (std::ranges::find(required, key) == required.end() &&
          std::ranges::find(optional, key) == optional.end()) {
        error_ = {.message = "Unknown field '" + key + "' in " + type_,
                  .field_path = {},
                  .unknown_field = true};
        return;
      }
    }
    for (const std::string_view key : required) {
      if (!obj.contains(key)) {
        error_ = {
            .message = type_ + " requires field '" + std::string(key) + "'",
            .field_path = std::string(key)};
        return;
      }
    }
  }

  // Stores read(value) in dst when the field is present. read returns an empty
  // optional for values that are not `expected`.
  template <typename T, typename ReadFn>
  void field(std::string_view key, T& dst, std::string_view expected,
             ReadFn&& read, bool names_channel = false) {
    if (error_.has_value() || !obj_.contains(key)) {
      return;
    }
    auto value = std::forward<ReadFn>(read)(obj_.at(key));
    if (!value.has_value()) {
      error_ = {.message = type_ + "." + std::string(key) + " must be " +
                           std::string(expected),
                .invalid_channel = names_channel,
                .field_path = std::string(key)};
      return;
    }
    dst = static_cast<T>(*std::move(value));
  }

  // Stores parse(value), which reports its own error, in dst.
  template <typename T, typename ParseFn>
  void nested(std::string_view key, T& dst, ParseFn&& parse) {
    if (error_.has_value() || !obj_.contains(key)) {
      return;
    }
    ConfigJsonResult<T> value = std::forward<ParseFn>(parse)(obj_.at(key));
    if (!value.has_value()) {
      error_ = inside(std::string(key), std::move(value.error()));
      return;
    }
    dst = *std::move(value);
  }

  template <typename T>
  [[nodiscard]] ConfigJsonResult<T> finish(T value) {
    if (error_.has_value()) {
      return std::unexpected(*std::move(error_));
    }
    return value;
  }

 private:
  const nlohmann::json& obj_;
  std::string type_;
  std::optional<ConfigJsonError> error_;
};

[[nodiscard]] inline std::optional<bool> read_bool(const nlohmann::json& val) {
  return val.is_boolean() ? std::optional(val.get<bool>()) : std::nullopt;
}

[[nodiscard]] inline auto int_in(std::uint64_t min, std::uint64_t max) {
  return [min, max](const nlohmann::json& val) {
    const auto parsed = read_u64(val);
    return (parsed.has_value() && *parsed >= min && *parsed <= max)
               ? parsed
               : std::nullopt;
  };
}

[[nodiscard]] inline auto number_in(double min, double max) {
  return [min, max](const nlohmann::json& val) {
    const auto parsed = read_finite_double(val);
    return (parsed.has_value() && *parsed >= min && *parsed <= max)
               ? parsed
               : std::nullopt;
  };
}

// Adapts an enum parser taking text or an integer to a JSON value.
template <typename ParseFn>
[[nodiscard]] auto text_as(ParseFn parse) {
  return [parse](const nlohmann::json& val) {
    return val.is_string() ? parse(val.get_ref<const std::string&>())
                           : std::nullopt;
  };
}

template <typename ParseFn>
[[nodiscard]] auto int_as(ParseFn parse) {
  return [parse](const nlohmann::json& val) {
    const auto parsed = read_i64(val);
    return parsed.has_value() ? parse(*parsed) : std::nullopt;
  };
}

template <typename T, typename ParseFn>
[[nodiscard]] ConfigJsonResult<std::vector<T>> parse_array(
    const nlohmann::json& val, std::string_view name, ParseFn&& parse) {
  if (!val.is_array()) {
    return std::unexpected(ConfigJsonError{
        .message = std::string(name) + " must be an array", .field_path = {}});
  }
  std::vector<T> out;
  out.reserve(val.size());
  for (const auto& item : val) {
    ConfigJsonResult<T> parsed = parse(item);
    if (!parsed.has_value()) {
      return std::unexpected(inside("[" + std::to_string(out.size()) + "]",
                                    std::move(parsed.error())));
    }
    out.push_back(*std::move(parsed));
  }
  return out;
}

inline constexpr double kAnyNumber = std::numeric_limits<double>::max();
inline constexpr std::uint64_t kMaxU32 =
    std::numeric_limits<std::uint32_t>::max();

[[nodiscard]] inline ConfigJsonResult<ws::systems::hardware::ChannelConfig>
parse_channel(const nlohmann::json& obj, ConfigJsonMode mode) {
  ObjectReader reader =
      (mode == ConfigJsonMode::Complete)
          ? ObjectReader(obj, "channels",
                         {"channel", "enabled", "coupling", "range_mv",
                          "offset_v", "probe_attenuation"},
                         {"bandwidth_limit_mhz"})
          : ObjectReader(obj, "channels", {"channel", "enabled"},
                         {"coupling", "range_mv", "offset_v",
                          "probe_attenuation", "bandwidth_limit_mhz"});
  ws::systems::hardware::ChannelConfig out;
  reader.field("channel", out.channel, "one of A, B, C, D",
               text_as(parse_hw_analog_channel), true);
  reader.field("enabled", out.enabled, "a boolean", read_bool);
  reader.field("coupling", out.coupling, "DC or AC", text_as(parse_coupling));
  reader.field("range_mv", out.range_mv, "an integer in [10, 20000]",
               int_in(10U, 20000U));
  reader.field("offset_v", out.offset_v, "a finite number", read_finite_double);
  reader.field("probe_attenuation", out.probe_attenuation, "1, 10, or 100",
               int_as(parse_probe_attenuation));
  reader.field("bandwidth_limit_mhz", out.bandwidth_limit_mhz,
               "a non-negative integer", int_in(0U, kMaxU32));
  return reader.finish(out);
}

[[nodiscard]] inline ConfigJsonResult<ws::systems::hardware::DigitalPortConfig>
parse_digital_port(const nlohmann::json& obj, ConfigJsonMode mode) {
  ObjectReader reader =
      (mode == ConfigJsonMode::Complete)
          ? ObjectReader(obj, "digital_ports",
                         {"port", "enabled", "threshold_v"}, {})
          : ObjectReader(obj, "digital_ports", {"port", "enabled"},
                         {"threshold_v"});
  ws::systems::hardware::DigitalPortConfig out;
  reader.field("port", out.port, "PORT0 or PORT1",
               text_as(parse_hw_digital_port), true);
  reader.field("enabled", out.enabled, "a boolean", read_bool);
  reader.field("threshold_v", out.threshold_v, "a number in [-5, 5]",
               number_in(-5.0, 5.0));
  return reader.finish(out);
}

[[nodiscard]] inline ConfigJsonResult<ws::systems::hardware::TriggerConfig>
parse_trigger(const nlohmann::json& obj, ConfigJsonMode mode,
              const ws::systems::hardware::TriggerConfig& base) {
  const bool complete = mode == ConfigJsonMode::Complete;
  ObjectReader reader =
      complete ? ObjectReader(obj, "trigger",
                              {"mode", "source", "direction", "threshold_v",
                               "auto_trigger_ms"},
                              {"digital_pin"})
               : ObjectReader(obj, "trigger", {},
                              {"mode", "source", "direction", "threshold_v",
                               "auto_trigger_ms", "digital_pin"});
  ws::systems::hardware::TriggerConfig out = base;
  reader.field("mode", out.mode, "auto, normal, single, or none",
               text_as(parse_trigger_mode));
  reader.field("source", out.source, "A, B, C, D, EXT, PORT0, or PORT1",
               text_as(parse_trigger_source), true);
  reader.field("direction", out.direction, "rising, falling, or either",
               text_as(parse_trigger_direction));
  reader.field("threshold_v", out.threshold_v, "a finite number",
               read_finite_double);
  reader.field("auto_trigger_ms", out.auto_trigger_ms,
               "an integer in [0, 60000]",
               int_in(0U, ws::systems::hardware::kMaxAutoTriggerMs));
  if (!complete && obj.is_object() && obj.contains("digital_pin") &&
      obj.at("digital_pin").is_null()) {
    out.digital_pin.reset();
  } else {
    std::uint8_t pin = out.digital_pin.value_or(0U);
    reader.field("digital_pin", pin, "an integer in [0, 15]", int_in(0U, 15U),
                 true);
    if (obj.is_object() && obj.contains("digital_pin")) {
      out.digital_pin = pin;
    }
  }
  return reader.finish(out);
}

}  // namespace config_json

// Complete: parses a full config and ignores base. Merge: applies the fields
// that are present on top of base; channels and digital_ports replace the
// whole list, and trigger merges field by field.
[[nodiscard]] inline ConfigJsonResult<ws::systems::hardware::AcquisitionConfig>
parse_acquisition_config(
    const nlohmann::json& obj, ConfigJsonMode mode,
    const ws::systems::hardware::AcquisitionConfig& base = {}) {
  namespace cj = config_json;
  namespace hw = ws::systems::hardware;
  const bool complete = mode == ConfigJsonMode::Complete;
  const cj::FieldNames all = {
      "resolution_bits", "sample_rate_hz", "num_samples", "pre_trigger_ratio",
      "channels",        "digital_ports",  "trigger"};
  cj::ObjectReader reader(obj, "config", complete ? all : cj::FieldNames{},
                          complete ? cj::FieldNames{} : all);
  hw::AcquisitionConfig out = complete ? hw::AcquisitionConfig{} : base;
  reader.field("resolution_bits", out.resolution_bits, "8, 12, 14, 15, or 16",
               cj::int_as(parse_flexres_bits));
  reader.field(
      "sample_rate_hz", out.sample_rate_hz, "a finite number > 0",
      cj::number_in(std::numeric_limits<double>::min(), cj::kAnyNumber));
  reader.field("num_samples", out.num_samples, "an integer >= 1",
               cj::int_in(1U, std::numeric_limits<std::uint64_t>::max()));
  reader.field("pre_trigger_ratio", out.pre_trigger_ratio, "a number in [0, 1]",
               cj::number_in(0.0, 1.0));
  reader.nested("channels", out.channels, [mode](const nlohmann::json& val) {
    return cj::parse_array<hw::ChannelConfig>(
        val, "channels", [mode](const nlohmann::json& item) {
          return cj::parse_channel(item, mode);
        });
  });
  reader.nested("digital_ports", out.digital_ports,
                [mode](const nlohmann::json& val) {
                  return cj::parse_array<hw::DigitalPortConfig>(
                      val, "digital_ports", [mode](const nlohmann::json& item) {
                        return cj::parse_digital_port(item, mode);
                      });
                });
  reader.nested("trigger", out.trigger,
                [mode, &out](const nlohmann::json& val) {
                  return cj::parse_trigger(val, mode, out.trigger);
                });
  return reader.finish(std::move(out));
}

// The form that parse_acquisition_config() reads in Complete mode.
[[nodiscard]] inline nlohmann::json acquisition_config_to_json(
    const ws::systems::hardware::AcquisitionConfig& config) {
  namespace hw = ws::systems::hardware;
  nlohmann::json channels = nlohmann::json::array();
  for (const auto& ch : config.channels) {
    channels.push_back(nlohmann::json{
        {"channel", std::string(hw::to_string(ch.channel))},
        {"enabled", ch.enabled},
        {"coupling", std::string(hw::to_string(ch.coupling))},
        {"range_mv", ch.range_mv},
        {"offset_v", ch.offset_v},
        {"probe_attenuation", hw::to_factor(ch.probe_attenuation)},
        {"bandwidth_limit_mhz", ch.bandwidth_limit_mhz},
    });
  }

  nlohmann::json digital_ports = nlohmann::json::array();
  for (const auto& dp : config.digital_ports) {
    digital_ports.push_back(nlohmann::json{
        {"port", std::string(hw::to_string(dp.port))},
        {"enabled", dp.enabled},
        {"threshold_v", dp.threshold_v},
    });
  }

  nlohmann::json trigger = nlohmann::json{
      {"mode", std::string(hw::to_string(config.trigger.mode))},
      {"source", std::string(hw::to_string(config.trigger.source))},
      {"direction", std::string(hw::to_string(config.trigger.direction))},
      {"threshold_v", config.trigger.threshold_v},
      {"auto_trigger_ms", config.trigger.auto_trigger_ms},
  };
  if (config.trigger.digital_pin.has_value()) {
    trigger["digital_pin"] = *config.trigger.digital_pin;
  }

  return nlohmann::json{
      {"resolution_bits", hw::to_bits(config.resolution_bits)},
      {"sample_rate_hz", config.sample_rate_hz},
      {"num_samples", config.num_samples},
      {"pre_trigger_ratio", config.pre_trigger_ratio},
      {"channels", std::move(channels)},
      {"digital_ports", std::move(digital_ports)},
      {"trigger", std::move(trigger)},
  };
}

}  // namespace ws::details::common

#endif  // SCOPE_LAB_DETAILS_COMMON_HARDWARE_CONFIG_JSON_H_
