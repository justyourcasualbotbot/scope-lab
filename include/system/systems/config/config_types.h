#ifndef SCOPE_LAB_SYSTEM_SYSTEMS_CONFIG_CONFIG_TYPES_H_
#define SCOPE_LAB_SYSTEM_SYSTEMS_CONFIG_CONFIG_TYPES_H_

#include <systems/hardware/hardware_types.h>
#include <ws/bus/bus_error.h>
#include <ws/error/error.h>

#include <chrono>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace ws::systems::config {

enum class ConfigTarget : std::uint8_t {
  System,
  Ui,
};

[[nodiscard]] constexpr std::string_view to_string(
    ConfigTarget target) noexcept {
  switch (target) {
    case ConfigTarget::System:
      return "system";
    case ConfigTarget::Ui:
      return "ui";
  }
  return "unknown";
}

// Leaf-level difference for a single configuration field.
// old_value_json and new_value_json hold canonical JSON-encoded values so this
// header remains strictly self-contained under scope_lab::user_headers.
struct ConfigFieldDiff {
  std::string system;
  std::string field_path;
  std::string old_value_json;
  std::string new_value_json;
  bool requires_restart = false;

  [[nodiscard]] bool operator==(const ConfigFieldDiff&) const = default;
};

// Command accepted by ConfigSystem to reload watched config files on demand.
// Empty target_system reloads all watched system configs, user overrides, and
// ui.json; non-empty targets a specific system name (e.g. "config", "hardware",
// or "ui").
struct ReloadConfig {
  std::string target_system;
  std::string reason;

  [[nodiscard]] bool operator==(const ReloadConfig&) const = default;
};

using ConfigReloadRequested = ReloadConfig;

// Request accepted by ConfigSystem returning the active UiConfigSnapshot.
struct GetUiConfig {
  [[nodiscard]] bool operator==(const GetUiConfig&) const = default;
};

// Validated Tier-1 UI runtime configuration snapshot (config/ui.json).
struct UiConfigSnapshot {
  std::string schema_version{"0.1.0"};
  std::string theme{"dark"};
  std::string default_view_mode{"full"};
  std::int64_t activity_log_limit = 1000;
  std::int64_t stream_max_fps = 60;
  std::string ruler_units{"auto"};
  bool activity_log_collapsed = false;
  std::vector<std::string> user_preference_whitelist{
      "theme",
      "default_view_mode",
      "ruler_units",
      "activity_log_collapsed",
  };
  // Canonical JSON serialization of the validated Tier-1 UI config object.
  std::string raw_json;
  // True when unknown Tier-1 keys were encountered and fell back to defaults.
  bool degraded = false;
  std::vector<std::string> unknown_keys;
  std::uint64_t revision = 0;

  [[nodiscard]] bool operator==(const UiConfigSnapshot&) const = default;
};

// Event published when a system or UI config finishes loading at startup.
struct ConfigLoaded {
  ConfigTarget target = ConfigTarget::System;
  std::string system;
  std::string config_path;
  std::uint64_t revision = 0;

  [[nodiscard]] bool operator==(const ConfigLoaded&) const = default;
};

// Event published when hot-swappable fields change on reload.
struct ConfigChanged {
  ConfigTarget target = ConfigTarget::System;
  std::string system;
  std::vector<ConfigFieldDiff> diffs;
  std::uint64_t revision = 0;

  [[nodiscard]] bool operator==(const ConfigChanged&) const = default;
};

// Event published when a startup override or hot-reload change fails validation
// (malformed JSON, schema violation, or non-whitelisted user override).
struct ConfigRejected {
  ConfigTarget target = ConfigTarget::System;
  std::string system;
  std::string field_path;
  std::string reason;

  [[nodiscard]] bool operator==(const ConfigRejected&) const = default;
};

// Event published when the list of settings that need a restart changes. It
// holds the whole list: every requires_restart field for which the files differ
// from what runs. Empty: nothing needs a restart any more.
struct ConfigRequiresRestart {
  ConfigTarget target = ConfigTarget::System;
  std::vector<std::string> fields;     // "system.field"
  std::vector<ConfigFieldDiff> diffs;  // From the running value to the file's.

  [[nodiscard]] bool operator==(const ConfigRequiresRestart&) const = default;
};

// The settings profile file could not be read at the start, so only Default is
// left. Gone after the next change of the profiles.
struct SettingsProfileFileProblem {
  std::string message;
  std::uint64_t read_at_ns = 0;  // Tells one start of the daemon from another.

  [[nodiscard]] bool operator==(const SettingsProfileFileProblem&) const =
      default;
};

struct ConfigStateSnapshot {
  std::vector<std::string> restart_required;  // As in ConfigRequiresRestart.
  std::optional<SettingsProfileFileProblem> profile_file_problem;

  [[nodiscard]] bool operator==(const ConfigStateSnapshot&) const = default;
};

// Request accepted by ConfigSystem returning the active ConfigStateSnapshot.
struct GetConfigState {
  [[nodiscard]] bool operator==(const GetConfigState&) const = default;
};

// Event published when config/ui.json reloads with one or more field changes,
// or (without diffs) when its unknown keys change or a refused file is
// accepted again.
struct UiConfigUpdated {
  UiConfigSnapshot snapshot;
  std::vector<ConfigFieldDiff> diffs;

  [[nodiscard]] bool operator==(const UiConfigUpdated&) const = default;
};

// ---------------------------------------------------------------------------
// Settings profiles: named oscilloscope settings that outlive a restart. Not
// to be confused with the device profiles of the hardware system.
// ---------------------------------------------------------------------------

// 1:1 with schemas/common.schema.json.
enum class SettingsProfileErrorCode : std::uint8_t {
  SettingsProfileNotFound,
  SettingsProfileExists,
  SettingsProfileBuiltIn,
  SettingsProfileNameInvalid,
  SettingsProfileLimitReached,
  SettingsProfileNotSaved,
};

[[nodiscard]] constexpr std::string_view to_string(
    SettingsProfileErrorCode code) noexcept {
  switch (code) {
    case SettingsProfileErrorCode::SettingsProfileNotFound:
      return "SettingsProfileNotFound";
    case SettingsProfileErrorCode::SettingsProfileExists:
      return "SettingsProfileExists";
    case SettingsProfileErrorCode::SettingsProfileBuiltIn:
      return "SettingsProfileBuiltIn";
    case SettingsProfileErrorCode::SettingsProfileNameInvalid:
      return "SettingsProfileNameInvalid";
    case SettingsProfileErrorCode::SettingsProfileLimitReached:
      return "SettingsProfileLimitReached";
    case SettingsProfileErrorCode::SettingsProfileNotSaved:
      return "SettingsProfileNotSaved";
  }
  return "UnknownSettingsProfileErrorCode";
}

using SettingsProfileError = ws::Error<SettingsProfileErrorCode>;

template <typename T>
using SettingsProfileStoreResult = std::expected<T, SettingsProfileError>;

struct SettingsProfile {
  std::string name;
  bool built_in = false;  // Only Default.
  ws::systems::hardware::AcquisitionConfig config;

  [[nodiscard]] bool operator==(const SettingsProfile&) const = default;
};

struct SettingsProfileList {
  std::string active;
  std::vector<SettingsProfile> profiles;  // Default first, then by name.

  [[nodiscard]] bool operator==(const SettingsProfileList&) const = default;
};

// The profiles after a change, with the settings that are now active.
struct SettingsProfileChange {
  SettingsProfileList list;
  ws::systems::hardware::AcquisitionConfig config;
  std::uint64_t config_revision = 0;
};

// Errors of the oscilloscope pass through as they are. A BusError means that
// the hardware system did not answer.
using SettingsProfileFailure =
    std::variant<SettingsProfileError, ws::systems::hardware::HardwareError,
                 ws::BusError>;
using SettingsProfileResult =
    std::expected<SettingsProfileChange, SettingsProfileFailure>;

struct ListSettingsProfiles {
  using Response = SettingsProfileList;
};

// The three changes run one after the other. Each needs the holder_id while
// someone holds the manual lock. A change that has not reached the oscilloscope
// at not_after is dropped.
struct UseSettingsProfile {
  using Response = SettingsProfileResult;

  std::string name;
  std::optional<std::string> holder_id;
  std::chrono::steady_clock::time_point not_after;
};

struct SaveSettingsProfile {
  using Response = SettingsProfileResult;

  std::string name;
  ws::systems::hardware::AcquisitionConfig config;
  bool create = false;  // true: only a new name, false: only an existing one.
  std::optional<std::string> holder_id;
  std::optional<std::uint64_t> expected_config_revision;
  std::chrono::steady_clock::time_point not_after;
};

struct DeleteSettingsProfile {
  using Response = SettingsProfileResult;

  std::string name;
  std::optional<std::string> holder_id;
  std::chrono::steady_clock::time_point not_after;
};

// Event after every change of the profiles or of the active one.
struct SettingsProfilesChanged {
  std::string active;

  [[nodiscard]] bool operator==(const SettingsProfilesChanged&) const = default;
};

}  // namespace ws::systems::config

#endif  // SCOPE_LAB_SYSTEM_SYSTEMS_CONFIG_CONFIG_TYPES_H_
