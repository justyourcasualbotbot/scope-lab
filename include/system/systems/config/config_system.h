#ifndef SCOPE_LAB_SYSTEM_SYSTEMS_CONFIG_CONFIG_SYSTEM_H_
#define SCOPE_LAB_SYSTEM_SYSTEMS_CONFIG_CONFIG_SYSTEM_H_

#include <isystem.h>
#include <systems/config/config_types.h>
#include <ws/bus/bus.h>
#include <ws/config/config_error.h>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>

namespace ws::systems::config {

// Alias ws-config-cpp23 error types (owned by ws-config, never redefined).
using ConfigErrorCode = ws::ConfigErrorCode;
using ConfigError = ws::ConfigError;

template <typename T>
using ConfigResult = ws::ConfigResult<T>;

struct SystemConfigEntry {
  std::string name;
  std::filesystem::path config_path;
  // Optional Tier-1 overrides (e.g. from config/ci.config.json), merged over
  // Tier-1 values before applying Tier-2 user overrides.
  std::string tier1_overrides_json;

  [[nodiscard]] bool operator==(const SystemConfigEntry&) const = default;
};

struct AppConfigManifest {
  std::string app_name;
  std::string app_version;
  std::filesystem::path user_config_path;
  std::map<std::string, SystemConfigEntry, std::less<>> systems;

  [[nodiscard]] bool operator==(const AppConfigManifest&) const = default;
};

struct ConfigSystemSettings {
  bool watch_enabled = true;
  std::int64_t watch_poll_ms = 500;
  std::string ui_config_path{"config/ui.json"};
  std::string settings_profiles_path{"var/settings_profiles.json"};

  [[nodiscard]] bool operator==(const ConfigSystemSettings&) const = default;
};

class ConfigSystem final : public ws::systems::ISystem {
 public:
  explicit ConfigSystem(ws::Bus& bus);
  ~ConfigSystem() override;

  ConfigSystem(const ConfigSystem&) = delete;
  ConfigSystem& operator=(const ConfigSystem&) = delete;
  ConfigSystem(ConfigSystem&&) = delete;
  ConfigSystem& operator=(ConfigSystem&&) = delete;

  // ISystem lifecycle
  auto initialize(std::filesystem::path const& config_path,
                  std::string_view user_overrides_json)
      -> std::expected<void, ws::systems::SystemError> override;
  auto start() -> std::expected<void, ws::systems::SystemError> override;
  auto stop() -> std::expected<void, ws::systems::SystemError> override;

  // ISystem identity & health
  [[nodiscard]] auto name() const -> std::string_view override;
  [[nodiscard]] auto version() const -> std::string_view override;
  [[nodiscard]] auto health() const -> ws::systems::HealthStatus override;

  // Startup wiring helpers (used by App::start before initializing systems).
  [[nodiscard]] ConfigResult<AppConfigManifest> load_app_config(
      const std::filesystem::path& app_config_path);
  [[nodiscard]] ConfigResult<void> set_user_config_path(
      const std::filesystem::path& user_config_path);
  [[nodiscard]] ConfigResult<void> register_system_config(
      std::string system_name, const std::filesystem::path& config_path,
      std::string_view tier1_overrides_json = {});

  // Extracts opaque Tier-2 user-override JSON object for system_name from the
  // loaded user.config.json (returns "{}" when absent).
  [[nodiscard]] std::string extract_system_overrides(
      std::string_view system_name) const;

  // Extracts opaque Tier-1 override JSON object for system_name from the loaded
  // app/CI manifest (returns "{}" when absent).
  [[nodiscard]] std::string extract_tier1_overrides(
      std::string_view system_name) const;

  // Applies the settings profile that was active last. Call once, when the
  // hardware runs and before clients can connect. Never fails: a profile that
  // the oscilloscope refuses leads to Default and a degraded health().
  void restore_active_settings_profile();

  // Thread-safe active state queries.
  [[nodiscard]] ConfigSystemSettings settings() const;
  [[nodiscard]] UiConfigSnapshot ui_config_snapshot() const;

  // Deterministic watcher triggers for tests without sleeps.
  std::size_t poll_watched_files();
  void trigger_watch_poll();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace ws::systems::config

#endif  // SCOPE_LAB_SYSTEM_SYSTEMS_CONFIG_CONFIG_SYSTEM_H_
