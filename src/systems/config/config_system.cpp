#include <systems/config/config_system.h>
#include <ws/config/config_loader.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

#include "details/common/config_helpers.h"
#include "details/systems/config/file_watcher.h"
#include "details/systems/config/restart_list.h"
#include "details/systems/config/settings_profile_service.h"

namespace ws::systems::config {
namespace {

using ws::details::common::extract_error_field_path;
using ws::details::common::extract_tier1_values;
using ws::details::common::parse_json_object_string;

constexpr std::string_view kSystemName = "config";
constexpr std::string_view kSystemVersion = "0.1.0";
constexpr std::size_t kConfigEndpointCapacity = 32;
constexpr std::int64_t kMinWatchPollMs = 50;
constexpr std::int64_t kMaxWatchPollMs = 60000;
constexpr std::int64_t kMinActivityLogLimit = 100;
constexpr std::int64_t kMaxActivityLogLimit = 10000;
constexpr std::int64_t kMinStreamMaxFps = 1;
constexpr std::int64_t kMaxStreamMaxFps = 120;

using PendingEvent = std::variant<ConfigLoaded, ConfigChanged, ConfigRejected,
                                  ConfigRequiresRestart, UiConfigUpdated>;

struct ParsedUiConfig {
  ws::Config config;
  bool degraded = false;
  std::vector<std::string> unknown_keys;
};

struct WatcherUpdate {
  std::optional<bool> enabled;
  std::optional<std::int64_t> poll_ms;
};

struct ChangedTargets {
  bool user_changed = false;
  bool self_changed = false;
  bool ui_changed = false;
  std::set<std::string> systems;
};

[[nodiscard]] std::optional<std::string> validate_watch_poll_ms(
    const nlohmann::json& val) {
  const auto ms = val.get<std::int64_t>();
  if (ms >= kMinWatchPollMs && ms <= kMaxWatchPollMs) {
    return std::nullopt;
  }
  return std::string("watch_poll_ms must be between 50 and 60000");
}

[[nodiscard]] std::optional<std::string> validate_non_empty_string(
    const nlohmann::json& val) {
  if (!val.get_ref<const std::string&>().empty()) {
    return std::nullopt;
  }
  return std::string("value must not be empty");
}

[[nodiscard]] std::optional<std::string> validate_ui_theme(
    const nlohmann::json& val) {
  const auto& s = val.get_ref<const std::string&>();
  if (s == "dark" || s == "light") {
    return std::nullopt;
  }
  return std::string("theme must be 'dark' or 'light'");
}

[[nodiscard]] std::optional<std::string> validate_ui_view_mode(
    const nlohmann::json& val) {
  const auto& s = val.get_ref<const std::string&>();
  if (s == "full" || s == "agent") {
    return std::nullopt;
  }
  return std::string("default_view_mode must be 'full' or 'agent'");
}

[[nodiscard]] std::optional<std::string> validate_ui_activity_log_limit(
    const nlohmann::json& val) {
  const auto n = val.get<std::int64_t>();
  if (n >= kMinActivityLogLimit && n <= kMaxActivityLogLimit) {
    return std::nullopt;
  }
  return std::string("activity_log_limit must be between 100 and 10000");
}

[[nodiscard]] std::optional<std::string> validate_ui_stream_max_fps(
    const nlohmann::json& val) {
  const auto n = val.get<std::int64_t>();
  if (n >= kMinStreamMaxFps && n <= kMaxStreamMaxFps) {
    return std::nullopt;
  }
  return std::string("stream_max_fps must be between 1 and 120");
}

[[nodiscard]] std::optional<std::string> validate_ui_ruler_units(
    const nlohmann::json& val) {
  const auto& s = val.get_ref<const std::string&>();
  if (s == "auto" || s == "ns" || s == "us" || s == "ms" || s == "s") {
    return std::nullopt;
  }
  return std::string(
      "ruler_units must be one of 'auto', 'ns', 'us', 'ms', 's'");
}

[[nodiscard]] bool is_valid_ui_pref_key(std::string_view key) noexcept {
  return key == "theme" || key == "default_view_mode" || key == "ruler_units" ||
         key == "activity_log_collapsed";
}

[[nodiscard]] std::optional<std::string> validate_ui_pref_whitelist(
    const nlohmann::json& val) {
  const bool all_valid =
      std::ranges::all_of(val, [](const nlohmann::json& entry) {
        return entry.is_string() &&
               is_valid_ui_pref_key(entry.get_ref<const std::string&>());
      });
  if (all_valid) {
    return std::nullopt;
  }
  return std::string(
      "user_preference_whitelist contains unsupported preference key");
}

[[nodiscard]] ws::ConfigSchema make_self_schema() {
  ws::ConfigSchema schema;
  schema.add_field(ws::FieldSpec{
      .key = "watch_enabled",
      .type = ws::ValueType::Bool,
      .default_value = true,
      .user_whitelisted = false,
      .requires_restart = false,
  });
  schema.add_field(ws::FieldSpec{
      .key = "watch_poll_ms",
      .type = ws::ValueType::Int,
      .default_value = 500,
      .user_whitelisted = false,
      .requires_restart = false,
      .validator = &validate_watch_poll_ms,
  });
  schema.add_field(ws::FieldSpec{
      .key = "ui_config_path",
      .type = ws::ValueType::String,
      .default_value = "config/ui.json",
      .user_whitelisted = false,
      .requires_restart = true,
      .validator = &validate_non_empty_string,
  });
  schema.add_field(ws::FieldSpec{
      .key = "settings_profiles_path",
      .type = ws::ValueType::String,
      .default_value = "var/settings_profiles.json",
      .user_whitelisted = true,
      .requires_restart = true,
      .validator = &validate_non_empty_string,
  });
  return schema;
}

[[nodiscard]] ws::ConfigSchema make_ui_schema() {
  ws::ConfigSchema schema;
  schema.add_field(ws::FieldSpec{
      .key = "schema_version",
      .type = ws::ValueType::String,
      .default_value = "0.1.0",
      .user_whitelisted = false,
      .requires_restart = false,
      .validator = &validate_non_empty_string,
  });
  schema.add_field(ws::FieldSpec{
      .key = "theme",
      .type = ws::ValueType::String,
      .default_value = "dark",
      .user_whitelisted = false,
      .requires_restart = false,
      .validator = &validate_ui_theme,
  });
  schema.add_field(ws::FieldSpec{
      .key = "default_view_mode",
      .type = ws::ValueType::String,
      .default_value = "full",
      .user_whitelisted = false,
      .requires_restart = false,
      .validator = &validate_ui_view_mode,
  });
  schema.add_field(ws::FieldSpec{
      .key = "activity_log_limit",
      .type = ws::ValueType::Int,
      .default_value = 1000,
      .user_whitelisted = false,
      .requires_restart = false,
      .validator = &validate_ui_activity_log_limit,
  });
  schema.add_field(ws::FieldSpec{
      .key = "stream_max_fps",
      .type = ws::ValueType::Int,
      .default_value = 60,
      .user_whitelisted = false,
      .requires_restart = false,
      .validator = &validate_ui_stream_max_fps,
  });
  schema.add_field(ws::FieldSpec{
      .key = "ruler_units",
      .type = ws::ValueType::String,
      .default_value = "auto",
      .user_whitelisted = false,
      .requires_restart = false,
      .validator = &validate_ui_ruler_units,
  });
  schema.add_field(ws::FieldSpec{
      .key = "activity_log_collapsed",
      .type = ws::ValueType::Bool,
      .default_value = false,
      .user_whitelisted = false,
      .requires_restart = false,
  });
  const nlohmann::json default_whitelist = {
      "theme",
      "default_view_mode",
      "ruler_units",
      "activity_log_collapsed",
  };
  schema.add_field(ws::FieldSpec{
      .key = "user_preference_whitelist",
      .type = ws::ValueType::Array,
      .default_value = default_whitelist,
      .user_whitelisted = false,
      .requires_restart = false,
      .validator = &validate_ui_pref_whitelist,
  });
  return schema;
}

[[nodiscard]] ConfigResult<ParsedUiConfig> parse_ui_config_doc(
    const ws::ConfigSchema& ui_schema, const nlohmann::json& doc) {
  if (!doc.is_object()) {
    return ws::unexpected_error(ConfigErrorCode::TypeMismatch,
                                "UI config root must be a JSON object", "ui");
  }

  nlohmann::json known = nlohmann::json::object();
  std::vector<std::string> unknown_keys;
  for (const auto& [key, value] : doc.items()) {
    if (ui_schema.contains(key)) {
      known[key] = value;
    } else {
      unknown_keys.push_back(key);
    }
  }
  std::ranges::sort(unknown_keys);

  auto loaded = ws::load_from_json(
      ui_schema, std::optional<nlohmann::json>{std::move(known)}, std::nullopt);
  if (!loaded.has_value()) {
    return std::unexpected(std::move(loaded.error()));
  }

  const bool degraded = !unknown_keys.empty();
  return ParsedUiConfig{
      .config = std::move(*loaded),
      .degraded = degraded,
      .unknown_keys = std::move(unknown_keys),
  };
}

[[nodiscard]] UiConfigSnapshot build_ui_snapshot(
    const ws::Config& cfg, bool degraded, std::vector<std::string> unknown_keys,
    std::uint64_t revision) {
  UiConfigSnapshot snap;
  if (const auto v = cfg.get_string("schema_version"); v.has_value()) {
    snap.schema_version = *v;
  }
  if (const auto v = cfg.get_string("theme"); v.has_value()) {
    snap.theme = *v;
  }
  if (const auto v = cfg.get_string("default_view_mode"); v.has_value()) {
    snap.default_view_mode = *v;
  }
  if (const auto v = cfg.get_int("activity_log_limit"); v.has_value()) {
    snap.activity_log_limit = *v;
  }
  if (const auto v = cfg.get_int("stream_max_fps"); v.has_value()) {
    snap.stream_max_fps = *v;
  }
  if (const auto v = cfg.get_string("ruler_units"); v.has_value()) {
    snap.ruler_units = *v;
  }
  if (const auto v = cfg.get_bool("activity_log_collapsed"); v.has_value()) {
    snap.activity_log_collapsed = *v;
  }
  if (const auto v = cfg.get_array("user_preference_whitelist");
      v.has_value()) {
    snap.user_preference_whitelist.clear();
    snap.user_preference_whitelist.reserve(v->size());
    for (const auto& entry : *v) {
      if (entry.is_string()) {
        snap.user_preference_whitelist.push_back(entry.get<std::string>());
      }
    }
  }
  snap.raw_json = cfg.to_json().dump();
  snap.degraded = degraded;
  snap.unknown_keys = std::move(unknown_keys);
  snap.revision = revision;
  return snap;
}

[[nodiscard]] std::optional<ws::ValueType> parse_schema_value_type(
    std::string_view type_name) noexcept {
  if (type_name == "boolean" || type_name == "bool") {
    return ws::ValueType::Bool;
  }
  if (type_name == "integer" || type_name == "int") {
    return ws::ValueType::Int;
  }
  if (type_name == "number" || type_name == "double") {
    return ws::ValueType::Double;
  }
  if (type_name == "string") {
    return ws::ValueType::String;
  }
  if (type_name == "array") {
    return ws::ValueType::Array;
  }
  if (type_name == "object") {
    return ws::ValueType::Object;
  }
  return std::nullopt;
}

struct FieldConstraints {
  std::string key;
  ws::ValueType value_type = ws::ValueType::String;
  std::optional<std::int64_t> min_int;
  std::optional<std::int64_t> max_int;
  std::optional<double> min_double;
  std::optional<double> max_double;
  std::vector<nlohmann::json> allowed_enum;

  [[nodiscard]] bool empty() const noexcept {
    return !min_int.has_value() && !max_int.has_value() &&
           !min_double.has_value() && !max_double.has_value() &&
           allowed_enum.empty();
  }
};

[[nodiscard]] std::optional<std::string> validate_numeric_bounds(
    const FieldConstraints& c, const nlohmann::json& val) {
  if (c.value_type == ws::ValueType::Int) {
    const auto n = val.get<std::int64_t>();
    if (c.min_int.has_value() && n < *c.min_int) {
      return c.key + " must be >= " + std::to_string(*c.min_int);
    }
    if (c.max_int.has_value() && n > *c.max_int) {
      return c.key + " must be <= " + std::to_string(*c.max_int);
    }
    if (c.min_double.has_value() && static_cast<double>(n) < *c.min_double) {
      return c.key + " must be >= " + std::to_string(*c.min_double);
    }
    if (c.max_double.has_value() && static_cast<double>(n) > *c.max_double) {
      return c.key + " must be <= " + std::to_string(*c.max_double);
    }
    return std::nullopt;
  }
  if (c.value_type == ws::ValueType::Double) {
    const auto d = val.get<double>();
    if (c.min_double.has_value() && d < *c.min_double) {
      return c.key + " must be >= " + std::to_string(*c.min_double);
    }
    if (c.max_double.has_value() && d > *c.max_double) {
      return c.key + " must be <= " + std::to_string(*c.max_double);
    }
  }
  return std::nullopt;
}

[[nodiscard]] bool parse_bound_metadata(const nlohmann::json& meta,
                                        std::string_view bound_key,
                                        ws::ValueType value_type,
                                        std::optional<std::int64_t>& out_int,
                                        std::optional<double>& out_double) {
  const auto it = meta.find(std::string(bound_key));
  if (it == meta.end()) {
    return true;
  }
  if (!it->is_number()) {
    return false;
  }
  if (value_type == ws::ValueType::Int && it->is_number_integer()) {
    out_int = it->get<std::int64_t>();
  } else if (value_type == ws::ValueType::Double ||
             value_type == ws::ValueType::Int) {
    out_double = it->get<double>();
  }
  return true;
}

[[nodiscard]] std::optional<ws::FieldValidator>
build_validator_from_field_metadata(const std::string& key,
                                    ws::ValueType value_type,
                                    const nlohmann::json& meta) {
  FieldConstraints constraints;
  constraints.key = key;
  constraints.value_type = value_type;
  if (!parse_bound_metadata(meta, "minimum", value_type, constraints.min_int,
                            constraints.min_double) ||
      !parse_bound_metadata(meta, "maximum", value_type, constraints.max_int,
                            constraints.max_double)) {
    return std::nullopt;
  }
  if (const auto it = meta.find("enum"); it != meta.end()) {
    if (!it->is_array() || it->empty()) {
      return std::nullopt;
    }
    constraints.allowed_enum.assign(it->begin(), it->end());
  }
  if (constraints.empty()) {
    return ws::FieldValidator{nullptr};
  }
  return ws::FieldValidator{
      [c = std::move(constraints)](
          const nlohmann::json& val) -> std::optional<std::string> {
        if (!c.allowed_enum.empty() &&
            std::ranges::find(c.allowed_enum, val) == c.allowed_enum.end()) {
          return c.key + " value " + val.dump() + " is not in allowed enum";
        }
        return validate_numeric_bounds(c, val);
      }};
}

[[nodiscard]] std::optional<ws::ConfigSchema> build_schema_from_fields_metadata(
    const nlohmann::json& doc) {
  if (!doc.is_object()) {
    return std::nullopt;
  }
  const auto fields_it = doc.find("fields");
  if (fields_it == doc.end() || !fields_it->is_object() || fields_it->empty()) {
    return std::nullopt;
  }

  ws::ConfigSchema schema;
  for (const auto& [key, meta] : fields_it->items()) {
    if (!meta.is_object() || !meta.contains("type") ||
        !meta.at("type").is_string() || !meta.contains("default")) {
      return std::nullopt;
    }
    const auto value_type =
        parse_schema_value_type(meta.at("type").get_ref<const std::string&>());
    if (!value_type.has_value()) {
      return std::nullopt;
    }
    auto validator =
        build_validator_from_field_metadata(key, *value_type, meta);
    if (!validator.has_value()) {
      return std::nullopt;
    }
    const bool user_override =
        meta.contains("user_override") && meta.at("user_override").is_boolean()
            ? meta.at("user_override").get<bool>()
            : false;
    const bool requires_restart =
        meta.contains("requires_restart") &&
                meta.at("requires_restart").is_boolean()
            ? meta.at("requires_restart").get<bool>()
            : false;
    schema.add_field(ws::FieldSpec{
        .key = key,
        .type = *value_type,
        .default_value = meta.at("default"),
        .user_whitelisted = user_override,
        .requires_restart = requires_restart,
        .validator = std::move(*validator),
    });
  }

  if (!schema.validate().has_value()) {
    return std::nullopt;
  }
  return schema;
}

[[nodiscard]] std::vector<ConfigFieldDiff> to_field_diffs(
    std::string_view system_name, const std::vector<ws::FieldChange>& changes) {
  std::vector<ConfigFieldDiff> diffs;
  diffs.reserve(changes.size());
  for (const auto& change : changes) {
    diffs.push_back(ConfigFieldDiff{
        .system = std::string(system_name),
        .field_path = change.key,
        .old_value_json = change.previous_value.dump(),
        .new_value_json = change.new_value.dump(),
        .requires_restart = change.requires_restart,
    });
  }
  return diffs;
}

[[nodiscard]] std::string join_child_path(const std::string& prefix,
                                          std::string_view key) {
  if (prefix.empty()) {
    return std::string(key);
  }
  std::string out;
  out.reserve(prefix.size() + 1 + key.size());
  out.append(prefix);
  out.push_back('.');
  out.append(key);
  return out;
}

void diff_json_trees_recursive(std::string_view system_name,
                               const nlohmann::json& prev,
                               const nlohmann::json& next,
                               const std::string& prefix,
                               std::vector<ConfigFieldDiff>& out) {
  if (prev == next) {
    return;
  }
  if (prev.is_object() && next.is_object()) {
    std::set<std::string> keys;
    for (const auto& [k, _] : prev.items()) {
      keys.insert(k);
    }
    for (const auto& [k, _] : next.items()) {
      keys.insert(k);
    }
    for (const auto& key : keys) {
      const std::string child_path = join_child_path(prefix, key);
      const nlohmann::json prev_val =
          prev.contains(key) ? prev.at(key) : nlohmann::json(nullptr);
      const nlohmann::json next_val =
          next.contains(key) ? next.at(key) : nlohmann::json(nullptr);
      diff_json_trees_recursive(system_name, prev_val, next_val, child_path,
                                out);
    }
    return;
  }
  out.push_back(ConfigFieldDiff{
      .system = std::string(system_name),
      .field_path = prefix,
      .old_value_json = prev.dump(),
      .new_value_json = next.dump(),
      .requires_restart = false,
  });
}

[[nodiscard]] std::filesystem::path infer_project_root_from_app_config(
    const std::filesystem::path& app_config_path) {
  auto parent = app_config_path.parent_path();
  if (parent.filename() == "config") {
    return parent.parent_path();
  }
  return parent;
}

[[nodiscard]] std::filesystem::path resolve_config_path(
    const std::filesystem::path& base_dir,
    const std::filesystem::path& fallback_dir,
    const std::filesystem::path& target) {
  if (target.empty() || target.is_absolute()) {
    return target.lexically_normal();
  }
  std::error_code ec;
  if (!base_dir.empty()) {
    const auto candidate = (base_dir / target).lexically_normal();
    if (std::filesystem::exists(candidate, ec)) {
      return candidate;
    }
  }
  if (!fallback_dir.empty()) {
    const auto candidate = (fallback_dir / target).lexically_normal();
    if (std::filesystem::exists(candidate, ec)) {
      return candidate;
    }
  }
  if (!base_dir.empty()) {
    return (base_dir / target).lexically_normal();
  }
  return target.lexically_normal();
}

[[nodiscard]] ConfigSystemSettings extract_settings(const ws::Config& cfg) {
  ConfigSystemSettings settings;
  if (const auto v = cfg.get_bool("watch_enabled"); v.has_value()) {
    settings.watch_enabled = *v;
  }
  if (const auto v = cfg.get_int("watch_poll_ms"); v.has_value()) {
    settings.watch_poll_ms = *v;
  }
  if (const auto v = cfg.get_string("ui_config_path"); v.has_value()) {
    settings.ui_config_path = *v;
  }
  if (const auto v = cfg.get_string("settings_profiles_path"); v.has_value()) {
    settings.settings_profiles_path = *v;
  }
  return settings;
}

[[nodiscard]] ConfigResult<void> validate_user_doc_sections(
    const nlohmann::json& doc, std::string_view source) {
  if (!doc.is_object()) {
    return ws::unexpected_error(ConfigErrorCode::TypeMismatch,
                                "user.config.json root must be a JSON object",
                                std::string(source));
  }
  for (const auto& [section_name, section_val] : doc.items()) {
    if (!section_val.is_object()) {
      const std::string msg = "User override section for key '" + section_name +
                              "' must be a JSON object";
      return ws::unexpected_error(ConfigErrorCode::TypeMismatch, msg,
                                  std::string(source));
    }
  }
  return {};
}

[[nodiscard]] ConfigResult<nlohmann::json> load_optional_user_doc(
    const std::filesystem::path& user_path) {
  if (user_path.empty()) {
    return nlohmann::json::object();
  }
  std::error_code ec;
  if (!std::filesystem::exists(user_path, ec)) {
    return nlohmann::json::object();
  }
  auto loaded = ws::load_json(user_path);
  if (!loaded.has_value()) {
    return std::unexpected(std::move(loaded.error()));
  }
  auto valid = validate_user_doc_sections(*loaded, user_path.string());
  if (!valid.has_value()) {
    return std::unexpected(std::move(valid.error()));
  }
  return std::move(*loaded);
}

[[nodiscard]] std::optional<nlohmann::json> find_user_section(
    const nlohmann::json& user_doc, std::string_view system_name) {
  if (!user_doc.is_object()) {
    return std::nullopt;
  }
  const auto it = user_doc.find(std::string(system_name));
  if (it == user_doc.end() || !it->is_object()) {
    return std::nullopt;
  }
  return std::optional<nlohmann::json>{std::in_place, *it};
}

[[nodiscard]] ws::Config apply_hot_updates_only(const ws::Config& current,
                                                const ws::ConfigDiff& diff) {
  ws::Config::ValueMap next_values = current.values();
  ws::Config::TierMap next_tiers = current.tiers();
  for (const auto& change : diff.hot_updates) {
    next_values[change.key] = change.new_value;
    next_tiers[change.key] = change.new_tier;
  }
  return {std::move(next_values), std::move(next_tiers)};
}

[[nodiscard]] std::string read_optional_string(const nlohmann::json& obj,
                                               std::string_view key) {
  const auto it = obj.find(std::string(key));
  if (it != obj.end() && it->is_string()) {
    return it->get<std::string>();
  }
  return {};
}

[[nodiscard]] AppConfigManifest parse_manifest_header(
    const nlohmann::json& app_obj, const std::filesystem::path& base_dir,
    const std::filesystem::path& app_dir) {
  AppConfigManifest manifest;
  manifest.app_name = read_optional_string(app_obj, "name");
  manifest.app_version = read_optional_string(app_obj, "version");
  const std::string user_cfg = read_optional_string(app_obj, "user_config");
  if (!user_cfg.empty()) {
    manifest.user_config_path =
        resolve_config_path(base_dir, app_dir, std::filesystem::path(user_cfg));
  }
  return manifest;
}

void discard_stop_drain(const std::shared_ptr<ws::Endpoint>& endpoint) {
  if (!endpoint) {
    return;
  }
  const auto drain_result = endpoint->stop_and_drain();
  if (!drain_result.has_value()) {
    // Best-effort cleanup on rollback path.
    (void)drain_result.error().code;
  }
}

}  // namespace

struct WatchedSystemState {
  std::string name;
  std::filesystem::path config_path;
  nlohmann::json tier1_overrides = nlohmann::json::object();
  std::optional<ws::ConfigSchema> schema;
  std::optional<ws::Config> effective_config;
  nlohmann::json effective_json = nlohmann::json::object();
  std::uint64_t revision = 0;
};

struct ConfigSystem::Impl {
  explicit Impl(ws::Bus& bus_ref)
      : bus(bus_ref),
        profiles(bus_ref),
        self_schema(make_self_schema()),
        ui_schema(make_ui_schema()) {
    auto default_self = ws::load_from_json(self_schema);
    if (default_self.has_value()) {
      self_config = std::move(*default_self);
      settings = extract_settings(self_config);
    }
    auto default_ui = ws::load_from_json(ui_schema);
    if (default_ui.has_value()) {
      ui_config = std::move(*default_ui);
      ui_snapshot = build_ui_snapshot(ui_config, false, {}, 0);
    }
  }

  ~Impl() {
    const auto res = stop_impl();
    if (!res.has_value()) {
      // Destructor cannot propagate errors; watcher and endpoint have been
      // stopped.
      (void)res.error().code;
    }
  }

  void publish_events(
      const std::vector<PendingEvent>& events,
      ws::CorrelationId correlation_id = ws::kNoCorrelationId) const {
    if (bus.is_stopped()) {
      return;
    }
    const ws::MessageContext ctx{
        .correlation_id = correlation_id,
        .source = std::string(kSystemName),
    };
    for (const auto& event : events) {
      std::visit(
          [this, &ctx](const auto& payload) {
            const auto pub = bus.publish(payload, ctx);
            if (!pub.has_value()) {
              (void)pub.error().code;
            }
          },
          event);
    }
  }

  void apply_watcher_update(const WatcherUpdate& update) {
    if (update.enabled.has_value()) {
      watcher.set_enabled(*update.enabled);
    }
    if (update.poll_ms.has_value()) {
      watcher.set_poll_interval(std::chrono::milliseconds{*update.poll_ms});
    }
  }

  [[nodiscard]] ConfigResult<WatchedSystemState> load_watched_system_baseline(
      const std::string& system_name, const std::filesystem::path& config_path,
      const nlohmann::json& tier1_overrides,
      const std::optional<nlohmann::json>& user_section) const {
    auto doc_res = ws::load_json(config_path);
    if (!doc_res.has_value()) {
      return std::unexpected(std::move(doc_res.error()));
    }
    auto values_res = extract_tier1_values(*doc_res, config_path.string());
    if (!values_res.has_value()) {
      return std::unexpected(std::move(values_res.error()));
    }

    const nlohmann::json merged_tier1 =
        tier1_overrides.empty() ? *values_res
                                : ws::deep_merge(*values_res, tier1_overrides);

    WatchedSystemState state;
    state.name = system_name;
    state.config_path = config_path.lexically_normal();
    state.tier1_overrides = tier1_overrides;
    state.revision = 1;

    if (auto parsed_schema = build_schema_from_fields_metadata(*doc_res);
        parsed_schema.has_value()) {
      auto loaded = ws::load_from_json(
          *parsed_schema, std::optional<nlohmann::json>{merged_tier1},
          user_section);
      if (!loaded.has_value()) {
        // Keep Tier-1 baseline so startup wiring can still hand the raw
        // user_overrides_json section to the owning system's initialize().
        loaded = ws::load_from_json(*parsed_schema,
                                    std::optional<nlohmann::json>{merged_tier1},
                                    std::nullopt);
      }
      if (loaded.has_value()) {
        state.schema = std::move(*parsed_schema);
        state.effective_config = std::move(*loaded);
        state.effective_json = state.effective_config->to_json();
        return state;
      }
    }

    state.effective_json = user_section.has_value()
                               ? ws::deep_merge(merged_tier1, *user_section)
                               : merged_tier1;
    return state;
  }

  [[nodiscard]] ConfigResult<ParsedUiConfig> load_initial_ui_config(
      const std::filesystem::path& ui_path) const {
    std::error_code ec;
    if (!std::filesystem::exists(ui_path, ec)) {
      auto default_ui = ws::load_from_json(ui_schema);
      if (!default_ui.has_value()) {
        return std::unexpected(std::move(default_ui.error()));
      }
      return ParsedUiConfig{
          .config = std::move(*default_ui),
          .degraded = false,
          .unknown_keys = {},
      };
    }
    auto ui_doc = ws::load_json(ui_path);
    if (!ui_doc.has_value()) {
      return std::unexpected(std::move(ui_doc.error()));
    }
    return parse_ui_config_doc(ui_schema, *ui_doc);
  }

  void record_init_rejection_locked(ConfigTarget target,
                                    std::string_view system_name,
                                    const ConfigError& error,
                                    std::vector<PendingEvent>& out_events) {
    const std::string field_path = extract_error_field_path(system_name, error);
    const std::string reason = ws::format_config_error(error);
    health = ws::systems::HealthStatus{
        .state = ws::systems::Health::Failed,
        .detail = field_path + ": " + reason,
    };
    out_events.emplace_back(ConfigRejected{
        .target = target,
        .system = std::string(system_name),
        .field_path = field_path,
        .reason = reason,
    });
  }

  [[nodiscard]] bool initialize_locked(
      const std::filesystem::path& config_path,
      std::string_view user_overrides_json,
      std::vector<PendingEvent>& out_rejected,
      std::vector<std::filesystem::path>& out_watch_paths) {
    auto doc_res = ws::load_json(config_path);
    if (!doc_res.has_value()) {
      record_init_rejection_locked(ConfigTarget::System, kSystemName,
                                   doc_res.error(), out_rejected);
      return false;
    }

    auto values_res = extract_tier1_values(*doc_res, config_path.string());
    if (!values_res.has_value()) {
      record_init_rejection_locked(ConfigTarget::System, kSystemName,
                                   values_res.error(), out_rejected);
      return false;
    }

    auto user_obj_res =
        parse_json_object_string(user_overrides_json, "tier3:user");
    if (!user_obj_res.has_value()) {
      record_init_rejection_locked(ConfigTarget::System, kSystemName,
                                   user_obj_res.error(), out_rejected);
      return false;
    }

    std::optional<nlohmann::json> user_opt = std::nullopt;
    if (!user_obj_res->empty()) {
      user_opt = std::optional<nlohmann::json>{std::in_place, *user_obj_res};
    }

    auto loaded_self = ws::load_from_json(
        self_schema, std::optional<nlohmann::json>{std::in_place, *values_res},
        user_opt);
    if (!loaded_self.has_value()) {
      record_init_rejection_locked(ConfigTarget::System, kSystemName,
                                   loaded_self.error(), out_rejected);
      return false;
    }

    if (base_dir.empty()) {
      base_dir = ws::details::common::project_root_of(config_path);
    }
    const ConfigSystemSettings next_settings = extract_settings(*loaded_self);
    const std::filesystem::path ui_path = resolve_config_path(
        base_dir, config_path.parent_path(),
        std::filesystem::path(next_settings.ui_config_path));

    auto ui_loaded = load_initial_ui_config(ui_path);
    if (!ui_loaded.has_value()) {
      record_init_rejection_locked(ConfigTarget::Ui, "ui", ui_loaded.error(),
                                   out_rejected);
      return false;
    }

    restart_list.clear();
    startup_overrides = nlohmann::json::object();
    const auto from_file = find_user_section(user_doc, kSystemName);
    for (const auto& [key, value] : user_obj_res->items()) {
      if (!from_file.has_value() || !from_file->contains(key) ||
          from_file->at(key) != value) {
        startup_overrides[key] = value;
      }
    }
    self_config_path = config_path.lexically_normal();
    self_config = std::move(*loaded_self);
    settings = next_settings;
    resolved_ui_path = ui_path;
    ui_config = std::move(ui_loaded->config);
    ui_snapshot = build_ui_snapshot(ui_config, ui_loaded->degraded,
                                    std::move(ui_loaded->unknown_keys), 1);
    ui_rejected = false;
    revision = 1;
    initialized = true;
    health = ws::systems::HealthStatus{
        .state = ws::systems::Health::Stopped,
        .detail = "initialized",
    };

    out_watch_paths.push_back(self_config_path);
    out_watch_paths.push_back(resolved_ui_path);
    if (!user_config_path.empty()) {
      out_watch_paths.push_back(user_config_path);
    }
    for (const auto& [_, sys_state] : watched_systems) {
      out_watch_paths.push_back(sys_state.config_path);
    }
    return true;
  }

  void reload_self_locked(std::optional<nlohmann::json> user_section,
                          std::vector<PendingEvent>& out_events,
                          WatcherUpdate& out_watcher_update) {
    if (self_config_path.empty()) {
      return;
    }

    auto doc_res = ws::load_json(self_config_path);
    if (!doc_res.has_value()) {
      out_events.emplace_back(ConfigRejected{
          .target = ConfigTarget::System,
          .system = std::string(kSystemName),
          .field_path = extract_error_field_path(kSystemName, doc_res.error()),
          .reason = ws::format_config_error(doc_res.error()),
      });
      return;
    }

    auto values_res = extract_tier1_values(*doc_res, self_config_path.string());
    if (!values_res.has_value()) {
      out_events.emplace_back(ConfigRejected{
          .target = ConfigTarget::System,
          .system = std::string(kSystemName),
          .field_path =
              extract_error_field_path(kSystemName, values_res.error()),
          .reason = ws::format_config_error(values_res.error()),
      });
      return;
    }

    if (!startup_overrides.empty()) {
      user_section.emplace(ws::deep_merge(
          user_section.value_or(nlohmann::json::object()), startup_overrides));
    }
    auto reload_res = ws::reload_from_json(
        self_config, self_schema,
        std::optional<nlohmann::json>{std::in_place, *values_res},
        user_section);
    if (!reload_res.has_value()) {
      out_events.emplace_back(ConfigRejected{
          .target = ConfigTarget::System,
          .system = std::string(kSystemName),
          .field_path =
              extract_error_field_path(kSystemName, reload_res.error()),
          .reason = ws::format_config_error(reload_res.error()),
      });
      return;
    }

    const auto& diff = reload_res->diff;
    restart_list.set(std::string(kSystemName),
                     to_field_diffs(kSystemName, diff.restart_required));
    if (diff.empty()) {
      return;
    }

    if (!diff.hot_updates.empty()) {
      self_config = apply_hot_updates_only(self_config, diff);
      settings = extract_settings(self_config);
      ++revision;
      out_watcher_update.enabled = settings.watch_enabled;
      out_watcher_update.poll_ms = settings.watch_poll_ms;
      out_events.emplace_back(ConfigChanged{
          .target = ConfigTarget::System,
          .system = std::string(kSystemName),
          .diffs = to_field_diffs(kSystemName, diff.hot_updates),
          .revision = revision,
      });
    }
  }

  void reload_watched_system_locked(
      WatchedSystemState& state,
      const std::optional<nlohmann::json>& user_section,
      std::vector<PendingEvent>& out_events) {
    auto doc_res = ws::load_json(state.config_path);
    if (!doc_res.has_value()) {
      out_events.emplace_back(ConfigRejected{
          .target = ConfigTarget::System,
          .system = state.name,
          .field_path = extract_error_field_path(state.name, doc_res.error()),
          .reason = ws::format_config_error(doc_res.error()),
      });
      return;
    }

    auto values_res =
        extract_tier1_values(*doc_res, state.config_path.string());
    if (!values_res.has_value()) {
      out_events.emplace_back(ConfigRejected{
          .target = ConfigTarget::System,
          .system = state.name,
          .field_path =
              extract_error_field_path(state.name, values_res.error()),
          .reason = ws::format_config_error(values_res.error()),
      });
      return;
    }

    const nlohmann::json merged_tier1 =
        state.tier1_overrides.empty()
            ? *values_res
            : ws::deep_merge(*values_res, state.tier1_overrides);

    if (state.schema.has_value() && state.effective_config.has_value()) {
      auto reload_res = ws::reload_from_json(
          *state.effective_config, *state.schema,
          std::optional<nlohmann::json>{std::in_place, merged_tier1},
          user_section);
      if (!reload_res.has_value()) {
        out_events.emplace_back(ConfigRejected{
            .target = ConfigTarget::System,
            .system = state.name,
            .field_path =
                extract_error_field_path(state.name, reload_res.error()),
            .reason = ws::format_config_error(reload_res.error()),
        });
        return;
      }

      const auto& diff = reload_res->diff;
      restart_list.set(state.name,
                       to_field_diffs(state.name, diff.restart_required));
      if (diff.empty()) {
        return;
      }

      if (!diff.hot_updates.empty()) {
        state.effective_config =
            apply_hot_updates_only(*state.effective_config, diff);
        state.effective_json = state.effective_config->to_json();
        ++state.revision;
        out_events.emplace_back(ConfigChanged{
            .target = ConfigTarget::System,
            .system = state.name,
            .diffs = to_field_diffs(state.name, diff.hot_updates),
            .revision = state.revision,
        });
      }
      return;
    }

    const nlohmann::json next_json =
        user_section.has_value() ? ws::deep_merge(merged_tier1, *user_section)
                                 : merged_tier1;
    std::vector<ConfigFieldDiff> diffs;
    diff_json_trees_recursive(state.name, state.effective_json, next_json, "",
                              diffs);
    if (!diffs.empty()) {
      state.effective_json = next_json;
      ++state.revision;
      out_events.emplace_back(ConfigChanged{
          .target = ConfigTarget::System,
          .system = state.name,
          .diffs = std::move(diffs),
          .revision = state.revision,
      });
    }
  }

  void reload_ui_locked(std::vector<PendingEvent>& out_events) {
    if (resolved_ui_path.empty()) {
      return;
    }

    const auto reject = [&](const ConfigError& error) {
      ui_rejected = true;
      out_events.emplace_back(ConfigRejected{
          .target = ConfigTarget::Ui,
          .system = "ui",
          .field_path = extract_error_field_path("ui", error),
          .reason = ws::format_config_error(error),
      });
    };

    auto doc_res = ws::load_json(resolved_ui_path);
    if (!doc_res.has_value()) {
      reject(doc_res.error());
      return;
    }

    auto parsed_res = parse_ui_config_doc(ui_schema, *doc_res);
    if (!parsed_res.has_value()) {
      reject(parsed_res.error());
      return;
    }

    auto diff_res = ws::diff_configs(ui_config, parsed_res->config, ui_schema);
    if (!diff_res.has_value()) {
      reject(diff_res.error());
      return;
    }
    const bool accepted_again = std::exchange(ui_rejected, false);

    const bool degraded_changed =
        (parsed_res->degraded != ui_snapshot.degraded) ||
        (parsed_res->unknown_keys != ui_snapshot.unknown_keys);
    if (diff_res->empty() && !degraded_changed) {
      // Clients were told that the file is refused, so they also have to hear
      // that it is in order again, although nothing changed.
      if (accepted_again) {
        out_events.emplace_back(
            UiConfigUpdated{.snapshot = ui_snapshot, .diffs = {}});
      }
      return;
    }

    auto diffs = to_field_diffs("ui", diff_res->hot_updates);
    ui_config = std::move(parsed_res->config);
    const std::uint64_t next_rev = ui_snapshot.revision + 1;
    ui_snapshot =
        build_ui_snapshot(ui_config, parsed_res->degraded,
                          std::move(parsed_res->unknown_keys), next_rev);

    out_events.emplace_back(UiConfigUpdated{
        .snapshot = ui_snapshot,
        .diffs = diffs,
    });
    if (!diffs.empty()) {
      out_events.emplace_back(ConfigChanged{
          .target = ConfigTarget::Ui,
          .system = "ui",
          .diffs = std::move(diffs),
          .revision = ui_snapshot.revision,
      });
    }
  }

  [[nodiscard]] bool reload_user_doc_locked(
      nlohmann::json& candidate_user_doc,
      std::vector<PendingEvent>& out_events) const {
    if (user_config_path.empty()) {
      candidate_user_doc = user_doc;
      return true;
    }
    auto loaded = load_optional_user_doc(user_config_path);
    if (!loaded.has_value()) {
      out_events.emplace_back(ConfigRejected{
          .target = ConfigTarget::System,
          .system = "user",
          .field_path = extract_error_field_path("user", loaded.error()),
          .reason = ws::format_config_error(loaded.error()),
      });
      return false;
    }
    candidate_user_doc = std::move(*loaded);
    return true;
  }

  void apply_user_doc_commit_locked(const nlohmann::json& candidate_user_doc,
                                    const std::vector<PendingEvent>& events) {
    std::set<std::string> rejected_systems;
    for (const auto& ev : events) {
      if (const auto* rej = std::get_if<ConfigRejected>(&ev); rej != nullptr) {
        rejected_systems.insert(rej->system);
      }
    }

    nlohmann::json merged = user_doc;
    for (auto it = merged.begin(); it != merged.end();) {
      if (!candidate_user_doc.contains(it.key()) &&
          !rejected_systems.contains(it.key())) {
        it = merged.erase(it);
      } else {
        ++it;
      }
    }
    for (const auto& [key, value] : candidate_user_doc.items()) {
      if (!rejected_systems.contains(key)) {
        merged[key] = value;
      }
    }
    user_doc = std::move(merged);
  }

  [[nodiscard]] ChangedTargets classify_changed_paths_locked(
      const std::vector<std::filesystem::path>& changed_paths) const {
    ChangedTargets targets;
    for (const auto& raw_path : changed_paths) {
      const auto norm = raw_path.lexically_normal();
      if (!user_config_path.empty() && norm == user_config_path) {
        targets.user_changed = true;
      }
      if (!self_config_path.empty() && norm == self_config_path) {
        targets.self_changed = true;
      }
      if (!resolved_ui_path.empty() && norm == resolved_ui_path) {
        targets.ui_changed = true;
      }
      for (const auto& [sys_name, sys_state] : watched_systems) {
        if (norm == sys_state.config_path) {
          targets.systems.insert(sys_name);
        }
      }
    }
    return targets;
  }

  void reload_selected_systems_locked(const nlohmann::json& candidate_user_doc,
                                      bool reload_self,
                                      const std::set<std::string>& sys_names,
                                      std::vector<PendingEvent>& out_events,
                                      WatcherUpdate& out_watcher_update) {
    if (reload_self) {
      reload_self_locked(find_user_section(candidate_user_doc, kSystemName),
                         out_events, out_watcher_update);
    }
    for (const auto& sys_name : sys_names) {
      if (const auto it = watched_systems.find(sys_name);
          it != watched_systems.end()) {
        reload_watched_system_locked(
            it->second, find_user_section(candidate_user_doc, sys_name),
            out_events);
      }
    }
  }

  void announce_restart_list_locked(std::vector<PendingEvent>& out_events) {
    if (auto event = restart_list.take_change(); event.has_value()) {
      out_events.emplace_back(*std::move(event));
    }
  }

  [[nodiscard]] ConfigStateSnapshot state_snapshot() const {
    ConfigStateSnapshot out{.restart_required = {},
                            .profile_file_problem = profiles.file_problem()};
    std::scoped_lock lock(state_mutex);
    out.restart_required = restart_list.fields();
    return out;
  }

  void handle_files_changed(
      const std::vector<std::filesystem::path>& changed_paths) {
    std::vector<PendingEvent> events;
    WatcherUpdate watcher_update;
    // Held while publishing: a later restart list must not be overtaken.
    std::scoped_lock reload_lock(reload_mutex);
    {
      std::scoped_lock state_lock(state_mutex);
      if (stopping || !initialized) {
        return;
      }

      ChangedTargets targets = classify_changed_paths_locked(changed_paths);
      nlohmann::json candidate_user_doc = user_doc;
      bool user_ok = true;
      if (targets.user_changed) {
        user_ok = reload_user_doc_locked(candidate_user_doc, events);
        if (user_ok) {
          targets.self_changed = true;
          for (const auto& [sys_name, _] : watched_systems) {
            targets.systems.insert(sys_name);
          }
        }
      }

      if (user_ok) {
        reload_selected_systems_locked(candidate_user_doc, targets.self_changed,
                                       targets.systems, events, watcher_update);
        if (targets.user_changed) {
          apply_user_doc_commit_locked(candidate_user_doc, events);
        }
      }

      if (targets.ui_changed) {
        reload_ui_locked(events);
      }
      announce_restart_list_locked(events);
    }

    apply_watcher_update(watcher_update);
    publish_events(events);
  }

  void handle_reload_command_locked(const ReloadConfig& cmd,
                                    std::vector<PendingEvent>& events,
                                    WatcherUpdate& watcher_update) {
    const bool reload_all = cmd.target_system.empty();
    const bool target_ui = reload_all || cmd.target_system == "ui";
    const bool target_self = reload_all || cmd.target_system == kSystemName;
    const bool target_known_sys = watched_systems.contains(cmd.target_system);

    if (!reload_all && !target_ui && !target_self && !target_known_sys) {
      events.emplace_back(ConfigRejected{
          .target = ConfigTarget::System,
          .system = cmd.target_system,
          .field_path = cmd.target_system,
          .reason = "Unknown configuration target '" + cmd.target_system + "'",
      });
      return;
    }

    if (reload_all || target_self || target_known_sys) {
      nlohmann::json candidate_user_doc = user_doc;
      if (reload_user_doc_locked(candidate_user_doc, events)) {
        std::set<std::string> targets;
        if (reload_all) {
          for (const auto& [sys_name, _] : watched_systems) {
            targets.insert(sys_name);
          }
        } else if (target_known_sys) {
          targets.insert(cmd.target_system);
        }
        reload_selected_systems_locked(candidate_user_doc, target_self, targets,
                                       events, watcher_update);
        apply_user_doc_commit_locked(candidate_user_doc, events);
      }
    }

    if (target_ui) {
      reload_ui_locked(events);
    }
  }

  void handle_reload_command(const ReloadConfig& cmd,
                             ws::CorrelationId correlation_id) {
    std::vector<PendingEvent> events;
    WatcherUpdate watcher_update;
    std::scoped_lock reload_lock(reload_mutex);
    {
      std::scoped_lock state_lock(state_mutex);
      if (stopping || !initialized) {
        return;
      }
      handle_reload_command_locked(cmd, events, watcher_update);
      announce_restart_list_locked(events);
    }

    apply_watcher_update(watcher_update);
    publish_events(events, correlation_id);
  }

  [[nodiscard]] ConfigResult<void> parse_manifest_systems(
      const nlohmann::json& systems_obj, const std::filesystem::path& base,
      const std::filesystem::path& app_dir,
      const std::filesystem::path& app_cfg_path,
      const nlohmann::json& parsed_user_doc, AppConfigManifest& manifest,
      std::map<std::string, WatchedSystemState, std::less<>>& out_watched,
      std::vector<std::filesystem::path>& out_watch_paths) const {
    for (const auto& [sys_name, sys_obj] : systems_obj.items()) {
      if (!sys_obj.is_object() || !sys_obj.contains("config") ||
          !sys_obj.at("config").is_string()) {
        return ws::unexpected_error(
            ConfigErrorCode::InvalidSchema,
            "System entry '" + sys_name +
                "' must be an object with string field 'config'",
            app_cfg_path.string());
      }

      SystemConfigEntry entry;
      entry.name = sys_name;
      entry.config_path = resolve_config_path(
          base, app_dir,
          std::filesystem::path(sys_obj.at("config").get<std::string>()));

      nlohmann::json tier1_overrides = nlohmann::json::object();
      if (const auto ov_it = sys_obj.find("overrides");
          ov_it != sys_obj.end()) {
        if (!ov_it->is_object()) {
          const std::string msg = "System entry '" + sys_name +
                                  "' field 'overrides' must be an object";
          return ws::unexpected_error(ConfigErrorCode::TypeMismatch, msg,
                                      app_cfg_path.string());
        }
        tier1_overrides = *ov_it;
        entry.tier1_overrides_json = tier1_overrides.dump();
      }

      if (sys_name != kSystemName) {
        const auto user_sec = find_user_section(parsed_user_doc, sys_name);
        auto baseline = load_watched_system_baseline(
            sys_name, entry.config_path, tier1_overrides, user_sec);
        if (!baseline.has_value()) {
          return std::unexpected(std::move(baseline.error()));
        }
        out_watch_paths.push_back(baseline->config_path);
        out_watched.emplace(sys_name, std::move(*baseline));
      }

      manifest.systems.emplace(sys_name, std::move(entry));
    }
    return {};
  }

  auto stop_impl() -> std::expected<void, ws::systems::SystemError> {
    {
      std::scoped_lock lock(state_mutex);
      if (!started) {
        health = ws::systems::HealthStatus{
            .state = ws::systems::Health::Stopped,
            .detail = std::nullopt,
        };
        return {};
      }
      stopping = true;
    }

    watcher.stop();
    reload_cmd_handle.unsubscribe();
    get_ui_req_handle.unsubscribe();
    get_state_req_handle.unsubscribe();

    if (endpoint) {
      const auto profiles_stopped = profiles.stop();
      auto drain_res = endpoint->stop_and_drain();
      endpoint.reset();
      if (!profiles_stopped.has_value() && drain_res.has_value()) {
        drain_res = std::unexpected(profiles_stopped.error());
      }
      if (!drain_res.has_value()) {
        std::scoped_lock lock(state_mutex);
        started = false;
        stopping = false;
        health = ws::systems::HealthStatus{
            .state = ws::systems::Health::Failed,
            .detail = ws::format_bus_error(drain_res.error()),
        };
        return ws::unexpected_error(ws::systems::SystemErrorCode::StopFailed,
                                    ws::format_bus_error(drain_res.error()),
                                    "ConfigSystem::stop");
      }
    }

    {
      std::scoped_lock lock(state_mutex);
      started = false;
      stopping = false;
      health = ws::systems::HealthStatus{
          .state = ws::systems::Health::Stopped,
          .detail = "stopped",
      };
    }
    return {};
  }

  ws::Bus& bus;
  detail::SettingsProfileService profiles;
  ws::ConfigSchema self_schema;
  ws::ConfigSchema ui_schema;
  detail::FileWatcher watcher;

  std::shared_ptr<ws::Endpoint> endpoint;
  ws::RegistrationHandle reload_cmd_handle;
  ws::RegistrationHandle get_ui_req_handle;
  ws::RegistrationHandle get_state_req_handle;

  std::mutex reload_mutex;
  mutable std::mutex state_mutex;

  bool initialized = false;
  bool started = false;
  bool stopping = false;
  ws::systems::HealthStatus health{
      .state = ws::systems::Health::Stopped,
      .detail = std::nullopt,
  };

  std::filesystem::path base_dir;
  std::filesystem::path self_config_path;
  ws::Config self_config;
  ConfigSystemSettings settings;
  // Values from the command line or the environment, which no file holds.
  nlohmann::json startup_overrides = nlohmann::json::object();

  std::filesystem::path resolved_ui_path;
  ws::Config ui_config;
  UiConfigSnapshot ui_snapshot;
  bool ui_rejected = false;  // The last reload of ui.json was refused.

  std::filesystem::path user_config_path;
  nlohmann::json user_doc = nlohmann::json::object();

  std::map<std::string, WatchedSystemState, std::less<>> watched_systems;
  detail::RestartList restart_list;
  std::uint64_t revision = 0;
};

ConfigSystem::ConfigSystem(ws::Bus& bus) : impl_(std::make_unique<Impl>(bus)) {}

ConfigSystem::~ConfigSystem() = default;

auto ConfigSystem::initialize(std::filesystem::path const& config_path,
                              std::string_view user_overrides_json)
    -> std::expected<void, ws::systems::SystemError> {
  std::vector<PendingEvent> rejected_events;
  std::vector<std::filesystem::path> paths_to_watch;

  {
    std::scoped_lock lock(impl_->state_mutex);
    if (impl_->started) {
      return ws::unexpected_error(
          ws::systems::SystemErrorCode::InvalidState,
          "Cannot initialize ConfigSystem while running",
          "ConfigSystem::initialize");
    }
    if (config_path.empty()) {
      impl_->health = ws::systems::HealthStatus{
          .state = ws::systems::Health::Failed,
          .detail = "config_path must not be empty",
      };
      return ws::unexpected_error(ws::systems::SystemErrorCode::InitFailed,
                                  "config_path must not be empty",
                                  "ConfigSystem::initialize");
    }
    (void)impl_->initialize_locked(config_path, user_overrides_json,
                                   rejected_events, paths_to_watch);
  }

  if (!rejected_events.empty()) {
    impl_->publish_events(rejected_events);
    const auto& rej = std::get<ConfigRejected>(rejected_events.front());
    return ws::unexpected_error(ws::systems::SystemErrorCode::InitFailed,
                                rej.field_path + ": " + rej.reason,
                                "ConfigSystem::initialize");
  }

  impl_->profiles.load(ws::details::common::resolve_from_project_root(
      config_path, settings().settings_profiles_path));
  for (const auto& path : paths_to_watch) {
    impl_->watcher.watch(path);
  }
  return {};
}

auto ConfigSystem::start() -> std::expected<void, ws::systems::SystemError> {
  ConfigSystemSettings active_settings;
  std::vector<PendingEvent> loaded_events;

  {
    std::scoped_lock lock(impl_->state_mutex);
    if (!impl_->initialized) {
      return ws::unexpected_error(
          ws::systems::SystemErrorCode::InvalidState,
          "ConfigSystem must be initialized before start",
          "ConfigSystem::start");
    }
    if (impl_->started) {
      return ws::unexpected_error(ws::systems::SystemErrorCode::InvalidState,
                                  "ConfigSystem is already running",
                                  "ConfigSystem::start");
    }
    active_settings = impl_->settings;
  }

  auto ep_res = impl_->bus.create_endpoint(ws::EndpointConfig{
      .name = std::string(kSystemName),
      .queue_capacity = kConfigEndpointCapacity,
      .overflow_policy = ws::OverflowPolicy::DropOldest,
  });
  if (!ep_res.has_value()) {
    std::scoped_lock lock(impl_->state_mutex);
    impl_->health = ws::systems::HealthStatus{
        .state = ws::systems::Health::Failed,
        .detail = ws::format_bus_error(ep_res.error()),
    };
    return ws::unexpected_error(ws::systems::SystemErrorCode::StartFailed,
                                ws::format_bus_error(ep_res.error()),
                                "ConfigSystem::start");
  }

  auto endpoint = std::move(*ep_res);

  auto reload_reg = impl_->bus.register_command_handler<ReloadConfig>(
      endpoint,
      [impl = impl_.get()](const ws::CommandEnvelope<ReloadConfig>& env) {
        impl->handle_reload_command(env.payload, env.meta.correlation_id);
      });
  if (!reload_reg.has_value()) {
    discard_stop_drain(endpoint);
    std::scoped_lock lock(impl_->state_mutex);
    impl_->health = ws::systems::HealthStatus{
        .state = ws::systems::Health::Failed,
        .detail = ws::format_bus_error(reload_reg.error()),
    };
    return ws::unexpected_error(ws::systems::SystemErrorCode::StartFailed,
                                ws::format_bus_error(reload_reg.error()),
                                "ConfigSystem::start");
  }

  auto get_ui_reg = impl_->bus.register_request_handler<GetUiConfig>(
      endpoint, [this](const GetUiConfig&) -> UiConfigSnapshot {
        return ui_config_snapshot();
      });
  if (!get_ui_reg.has_value()) {
    reload_reg->unsubscribe();
    discard_stop_drain(endpoint);
    std::scoped_lock lock(impl_->state_mutex);
    impl_->health = ws::systems::HealthStatus{
        .state = ws::systems::Health::Failed,
        .detail = ws::format_bus_error(get_ui_reg.error()),
    };
    return ws::unexpected_error(ws::systems::SystemErrorCode::StartFailed,
                                ws::format_bus_error(get_ui_reg.error()),
                                "ConfigSystem::start");
  }

  auto state_reg = impl_->bus.register_request_handler<GetConfigState>(
      endpoint,
      [impl = impl_.get()](const GetConfigState&) -> ConfigStateSnapshot {
        return impl->state_snapshot();
      });
  if (!state_reg.has_value()) {
    reload_reg->unsubscribe();
    get_ui_reg->unsubscribe();
    discard_stop_drain(endpoint);
    std::scoped_lock lock(impl_->state_mutex);
    impl_->health = ws::systems::HealthStatus{
        .state = ws::systems::Health::Failed,
        .detail = ws::format_bus_error(state_reg.error()),
    };
    return ws::unexpected_error(ws::systems::SystemErrorCode::StartFailed,
                                ws::format_bus_error(state_reg.error()),
                                "ConfigSystem::start");
  }

  auto worker_res = impl_->profiles.start(endpoint).and_then(
      [&endpoint]() { return endpoint->start_worker(); });
  if (!worker_res.has_value()) {
    (void)impl_->profiles.stop().has_value();
    reload_reg->unsubscribe();
    get_ui_reg->unsubscribe();
    state_reg->unsubscribe();
    discard_stop_drain(endpoint);
    std::scoped_lock lock(impl_->state_mutex);
    impl_->health = ws::systems::HealthStatus{
        .state = ws::systems::Health::Failed,
        .detail = ws::format_bus_error(worker_res.error()),
    };
    return ws::unexpected_error(ws::systems::SystemErrorCode::StartFailed,
                                ws::format_bus_error(worker_res.error()),
                                "ConfigSystem::start");
  }

  {
    std::scoped_lock lock(impl_->state_mutex);
    impl_->endpoint = std::move(endpoint);
    impl_->reload_cmd_handle = std::move(*reload_reg);
    impl_->get_ui_req_handle = std::move(*get_ui_reg);
    impl_->get_state_req_handle = std::move(*state_reg);
    impl_->started = true;
    impl_->stopping = false;
    impl_->health = ws::systems::HealthStatus{
        .state = ws::systems::Health::Healthy,
        .detail = std::nullopt,
    };

    loaded_events.emplace_back(ConfigLoaded{
        .target = ConfigTarget::System,
        .system = std::string(kSystemName),
        .config_path = impl_->self_config_path.string(),
        .revision = impl_->revision,
    });
    for (const auto& [sys_name, sys_state] : impl_->watched_systems) {
      loaded_events.emplace_back(ConfigLoaded{
          .target = ConfigTarget::System,
          .system = sys_name,
          .config_path = sys_state.config_path.string(),
          .revision = sys_state.revision,
      });
    }
    loaded_events.emplace_back(ConfigLoaded{
        .target = ConfigTarget::Ui,
        .system = "ui",
        .config_path = impl_->resolved_ui_path.string(),
        .revision = impl_->ui_snapshot.revision,
    });
  }

  impl_->watcher.start(
      std::chrono::milliseconds{active_settings.watch_poll_ms},
      active_settings.watch_enabled,
      [impl = impl_.get()](const std::vector<std::filesystem::path>& changed) {
        impl->handle_files_changed(changed);
      });

  impl_->publish_events(loaded_events);
  return {};
}

auto ConfigSystem::stop() -> std::expected<void, ws::systems::SystemError> {
  return impl_->stop_impl();
}

auto ConfigSystem::name() const -> std::string_view { return kSystemName; }

auto ConfigSystem::version() const -> std::string_view {
  return kSystemVersion;
}

auto ConfigSystem::health() const -> ws::systems::HealthStatus {
  auto problem = impl_->profiles.problem();
  std::scoped_lock lock(impl_->state_mutex);
  if (impl_->health.is_healthy() && problem.has_value()) {
    return {.state = ws::systems::Health::Degraded,
            .detail = std::move(problem)};
  }
  return impl_->health;
}

void ConfigSystem::restore_active_settings_profile() {
  impl_->profiles.restore_active();
}

ConfigResult<AppConfigManifest> ConfigSystem::load_app_config(
    const std::filesystem::path& app_config_path) {
  auto doc_res = ws::load_json(app_config_path);
  if (!doc_res.has_value()) {
    return std::unexpected(std::move(doc_res.error()));
  }
  const nlohmann::json& doc = *doc_res;
  if (!doc.is_object() || !doc.contains("app") || !doc.at("app").is_object() ||
      !doc.contains("systems") || !doc.at("systems").is_object()) {
    return ws::unexpected_error(
        ConfigErrorCode::InvalidSchema,
        "App config must contain object sections 'app' and 'systems'",
        app_config_path.string());
  }

  const std::filesystem::path base_dir =
      infer_project_root_from_app_config(app_config_path);
  const std::filesystem::path app_dir = app_config_path.parent_path();
  AppConfigManifest manifest =
      parse_manifest_header(doc.at("app"), base_dir, app_dir);

  auto user_doc_res = load_optional_user_doc(manifest.user_config_path);
  if (!user_doc_res.has_value()) {
    return std::unexpected(std::move(user_doc_res.error()));
  }

  std::map<std::string, WatchedSystemState, std::less<>> new_watched;
  std::vector<std::filesystem::path> watch_paths;
  auto systems_res = impl_->parse_manifest_systems(
      doc.at("systems"), base_dir, app_dir, app_config_path, *user_doc_res,
      manifest, new_watched, watch_paths);
  if (!systems_res.has_value()) {
    return std::unexpected(std::move(systems_res.error()));
  }

  {
    std::scoped_lock lock(impl_->state_mutex);
    impl_->base_dir = base_dir;
    impl_->user_config_path = manifest.user_config_path.lexically_normal();
    impl_->user_doc = std::move(*user_doc_res);
    impl_->watched_systems = std::move(new_watched);
  }

  if (!manifest.user_config_path.empty()) {
    impl_->watcher.watch(manifest.user_config_path);
  }
  for (const auto& path : watch_paths) {
    impl_->watcher.watch(path);
  }
  return manifest;
}

ConfigResult<void> ConfigSystem::set_user_config_path(
    const std::filesystem::path& user_config_path) {
  const std::filesystem::path norm = user_config_path.lexically_normal();
  auto user_doc_res = load_optional_user_doc(norm);
  if (!user_doc_res.has_value()) {
    return std::unexpected(std::move(user_doc_res.error()));
  }

  {
    std::scoped_lock lock(impl_->state_mutex);
    impl_->user_config_path = norm;
    impl_->user_doc = std::move(*user_doc_res);
  }
  if (!norm.empty()) {
    impl_->watcher.watch(norm);
  }
  return {};
}

ConfigResult<void> ConfigSystem::register_system_config(
    std::string system_name, const std::filesystem::path& config_path,
    std::string_view tier1_overrides_json) {
  if (system_name.empty() || system_name == kSystemName ||
      system_name == "ui") {
    return ws::unexpected_error(
        ConfigErrorCode::InvalidSchema,
        "register_system_config requires a sibling system name",
        "ConfigSystem::register_system_config");
  }

  auto ov_res = parse_json_object_string(tier1_overrides_json,
                                         "tier1:overrides:" + system_name);
  if (!ov_res.has_value()) {
    return std::unexpected(std::move(ov_res.error()));
  }

  std::optional<nlohmann::json> user_sec = std::nullopt;
  {
    std::scoped_lock lock(impl_->state_mutex);
    user_sec = find_user_section(impl_->user_doc, system_name);
  }

  auto baseline = impl_->load_watched_system_baseline(system_name, config_path,
                                                      *ov_res, user_sec);
  if (!baseline.has_value()) {
    return std::unexpected(std::move(baseline.error()));
  }

  const std::filesystem::path watch_path = baseline->config_path;
  {
    std::scoped_lock lock(impl_->state_mutex);
    impl_->watched_systems[std::move(system_name)] = std::move(*baseline);
  }
  impl_->watcher.watch(watch_path);
  return {};
}

std::string ConfigSystem::extract_system_overrides(
    std::string_view system_name) const {
  std::scoped_lock lock(impl_->state_mutex);
  const auto sec = find_user_section(impl_->user_doc, system_name);
  if (!sec.has_value()) {
    return "{}";
  }
  return sec->dump();
}

std::string ConfigSystem::extract_tier1_overrides(
    std::string_view system_name) const {
  std::scoped_lock lock(impl_->state_mutex);
  const auto it = impl_->watched_systems.find(system_name);
  if (it == impl_->watched_systems.end() ||
      it->second.tier1_overrides.empty()) {
    return "{}";
  }
  return it->second.tier1_overrides.dump();
}

ConfigSystemSettings ConfigSystem::settings() const {
  std::scoped_lock lock(impl_->state_mutex);
  return impl_->settings;
}

UiConfigSnapshot ConfigSystem::ui_config_snapshot() const {
  std::scoped_lock lock(impl_->state_mutex);
  return impl_->ui_snapshot;
}

std::size_t ConfigSystem::poll_watched_files() {
  return impl_->watcher.poll_once();
}

void ConfigSystem::trigger_watch_poll() { impl_->watcher.trigger_poll(); }

}  // namespace ws::systems::config
