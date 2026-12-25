#ifndef SCOPE_LAB_APP_APP_OPTIONS_H_
#define SCOPE_LAB_APP_APP_OPTIONS_H_

#include <user_api.h>

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace ws::app_detail {

[[nodiscard]] AppError make_app_error(AppErrorCode code, std::string message);

// Directories searched for config/app.config.json when --config is absent.
[[nodiscard]] std::vector<std::filesystem::path> default_config_roots();

// Finds app.config.json for config, searching roots when no path was given.
// Returns an absolute path, so later directory changes do not matter.
[[nodiscard]] AppResult<std::filesystem::path> find_app_config(
    const AppConfig& config, const std::vector<std::filesystem::path>& roots);

// Adds the command line and environment settings of one system on top of its
// user overrides, both as JSON object text.
[[nodiscard]] std::string apply_startup_overrides(
    std::string_view system, std::string_view user_overrides_json,
    const AppConfig& config);

}  // namespace ws::app_detail

#endif  // SCOPE_LAB_APP_APP_OPTIONS_H_
