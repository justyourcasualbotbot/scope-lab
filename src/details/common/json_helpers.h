#ifndef SCOPE_LAB_DETAILS_COMMON_JSON_HELPERS_H_
#define SCOPE_LAB_DETAILS_COMMON_JSON_HELPERS_H_

#include <cmath>
#include <cstdint>
#include <limits>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "details/common/string_helpers.h"

namespace ws::details::common {

// Serializes JSON that may contain untrusted bytes (request targets, headers,
// query values). nlohmann::json::dump() throws on invalid UTF-8 by default;
// this replaces each invalid sequence with U+FFFD instead.
[[nodiscard]] inline std::string dump_json_utf8_safe(
    const nlohmann::json& value) {
  return value.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

[[nodiscard]] inline bool is_non_negative_int(const nlohmann::json& val) {
  if (val.is_boolean()) {
    return false;
  }
  if (val.is_number_unsigned()) {
    return true;
  }
  return val.is_number_integer() && val.get<std::int64_t>() >= 0;
}

[[nodiscard]] inline std::optional<std::uint64_t> read_u64(
    const nlohmann::json& val) {
  if (!is_non_negative_int(val)) {
    return std::nullopt;
  }
  if (val.is_number_unsigned()) {
    return val.get<std::uint64_t>();
  }
  return static_cast<std::uint64_t>(val.get<std::int64_t>());
}

[[nodiscard]] inline std::optional<std::int64_t> read_i64(
    const nlohmann::json& val) {
  if (val.is_boolean()) {
    return std::nullopt;
  }
  if (val.is_number_unsigned()) {
    const auto u = val.get<std::uint64_t>();
    if (u >
        static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
      return std::nullopt;
    }
    return static_cast<std::int64_t>(u);
  }
  if (val.is_number_integer()) {
    return val.get<std::int64_t>();
  }
  return std::nullopt;
}

[[nodiscard]] inline std::optional<double> read_finite_double(
    const nlohmann::json& val) {
  if (val.is_boolean() || !val.is_number()) {
    return std::nullopt;
  }
  const double d = val.get<double>();
  if (!std::isfinite(d)) {
    return std::nullopt;
  }
  return d;
}

[[nodiscard]] inline std::optional<std::int64_t> parse_json_int(
    std::string_view raw_json) {
  const nlohmann::json parsed =
      nlohmann::json::parse(raw_json.begin(), raw_json.end(), nullptr, false);
  if (parsed.is_discarded()) {
    return std::nullopt;
  }
  if (parsed.is_number_unsigned()) {
    const auto val = parsed.get<std::uint64_t>();
    if (val >
        static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
      return std::nullopt;
    }
    return static_cast<std::int64_t>(val);
  }
  if (parsed.is_number_integer()) {
    return parsed.get<std::int64_t>();
  }
  return std::nullopt;
}

[[nodiscard]] inline std::optional<bool> parse_json_bool(
    std::string_view raw_json) {
  const nlohmann::json parsed =
      nlohmann::json::parse(raw_json.begin(), raw_json.end(), nullptr, false);
  if (parsed.is_discarded() || !parsed.is_boolean()) {
    return std::nullopt;
  }
  return parsed.get<bool>();
}

[[nodiscard]] inline std::optional<std::vector<std::string>>
parse_json_non_empty_string_array(std::string_view raw_json) {
  const nlohmann::json parsed =
      nlohmann::json::parse(raw_json.begin(), raw_json.end(), nullptr, false);
  if (parsed.is_discarded() || !parsed.is_array()) {
    return std::nullopt;
  }
  std::vector<std::string> out;
  out.reserve(parsed.size());
  for (const auto& item : parsed) {
    if (!item.is_string()) {
      return std::nullopt;
    }
    const auto& str = item.get_ref<const std::string&>();
    if (trim_ascii(str).empty()) {
      return std::nullopt;
    }
    out.push_back(str);
  }
  return out;
}

}  // namespace ws::details::common

#endif  // SCOPE_LAB_DETAILS_COMMON_JSON_HELPERS_H_
