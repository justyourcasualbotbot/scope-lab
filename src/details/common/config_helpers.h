#ifndef SCOPE_LAB_DETAILS_COMMON_CONFIG_HELPERS_H_
#define SCOPE_LAB_DETAILS_COMMON_CONFIG_HELPERS_H_

#include <ws/config/config_error.h>
#include <ws/config/config_loader.h>

#include <expected>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "details/common/string_helpers.h"

namespace ws::details::common {

// Project root for <root>/config/systems/<name>.json; empty for other layouts.
[[nodiscard]] inline std::filesystem::path project_root_of(
    const std::filesystem::path& system_config_path) {
  const auto systems_dir = system_config_path.parent_path();
  const auto config_dir = systems_dir.parent_path();
  if (systems_dir.filename() == "systems" &&
      config_dir.filename() == "config") {
    return config_dir.parent_path();
  }
  return {};
}

// Resolves a relative path from a system config against the project root, so it
// does not depend on the directory the daemon was started from.
[[nodiscard]] inline std::filesystem::path resolve_from_project_root(
    const std::filesystem::path& system_config_path,
    const std::filesystem::path& target) {
  if (target.empty() || target.is_absolute()) {
    return target.lexically_normal();
  }
  return (project_root_of(system_config_path) / target).lexically_normal();
}

[[nodiscard]] inline ws::ConfigResult<nlohmann::json> parse_json_object_string(
    std::string_view text, std::string_view source) {
  const std::string_view trimmed = trim_ascii(text);
  if (trimmed.empty()) {
    return nlohmann::json::object();
  }
  try {
    nlohmann::json parsed = nlohmann::json::parse(trimmed);
    if (!parsed.is_object()) {
      return ws::unexpected_error(
          ws::ConfigErrorCode::TypeMismatch,
          "Configuration override payload must be a JSON object",
          std::string(source));
    }
    return parsed;
  } catch (const nlohmann::json::exception& ex) {
    return ws::unexpected_error(
        ws::ConfigErrorCode::ParseError,
        std::string("Failed to parse JSON: ") + ex.what(), std::string(source));
  }
}

[[nodiscard]] inline ws::ConfigResult<nlohmann::json> extract_tier1_values(
    const nlohmann::json& doc, std::string_view source) {
  if (!doc.is_object()) {
    return ws::unexpected_error(ws::ConfigErrorCode::TypeMismatch,
                                "System config root must be a JSON object",
                                std::string(source));
  }
  if (const auto it = doc.find("values"); it != doc.end()) {
    if (!it->is_object()) {
      return ws::unexpected_error(
          ws::ConfigErrorCode::TypeMismatch,
          "System config 'values' section must be a JSON object",
          std::string(source));
    }
    return *it;
  }
  return doc;
}

[[nodiscard]] inline ws::ConfigResult<ws::Config> load_merged_system_config(
    const ws::ConfigSchema& schema, const std::filesystem::path& config_path,
    std::string_view system_name, std::string_view tier1_overrides_json,
    std::string_view user_overrides_json) {
  auto doc_res = ws::load_json(config_path);
  if (!doc_res.has_value()) {
    return std::unexpected(std::move(doc_res.error()));
  }
  auto values_res = extract_tier1_values(*doc_res, config_path.string());
  if (!values_res.has_value()) {
    return std::unexpected(std::move(values_res.error()));
  }
  auto tier1_obj_res = parse_json_object_string(
      tier1_overrides_json, "tier1:overrides:" + std::string(system_name));
  if (!tier1_obj_res.has_value()) {
    return std::unexpected(std::move(tier1_obj_res.error()));
  }
  const nlohmann::json merged_tier1 =
      tier1_obj_res->empty() ? *values_res
                             : ws::deep_merge(*values_res, *tier1_obj_res);

  auto user_obj_res = parse_json_object_string(
      user_overrides_json, "tier3:user:" + std::string(system_name));
  if (!user_obj_res.has_value()) {
    return std::unexpected(std::move(user_obj_res.error()));
  }
  std::optional<nlohmann::json> user_opt = std::nullopt;
  if (!user_obj_res->empty()) {
    user_opt = std::optional<nlohmann::json>{std::in_place, *user_obj_res};
  }
  return ws::load_from_json(
      schema, std::optional<nlohmann::json>{std::in_place, merged_tier1},
      user_opt);
}

[[nodiscard]] inline std::string extract_error_field_path(
    std::string_view system_name, const ws::ConfigError& error) {
  if (error.message.has_value()) {
    constexpr std::string_view kKeyPrefix = "key '";
    const auto pos = error.message->find(kKeyPrefix);
    if (pos != std::string::npos) {
      const auto start = pos + kKeyPrefix.size();
      const auto end = error.message->find('\'', start);
      if (end != std::string::npos && end > start) {
        std::string path(system_name);
        path.push_back('.');
        path.append(error.message->substr(start, end - start));
        return path;
      }
    }
  }
  return std::string(system_name);
}

}  // namespace ws::details::common

#endif  // SCOPE_LAB_DETAILS_COMMON_CONFIG_HELPERS_H_
