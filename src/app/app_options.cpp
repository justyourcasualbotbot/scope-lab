#include "app/app_options.h"

#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace ws {

namespace {

using app_detail::make_app_error;

constexpr std::string_view kAppConfigName = "app.config.json";
constexpr std::string_view kUsage =
    R"(Usage: scoped [--config PATH] [--driver NAME] [--profile ID] [--node-id NAME]

Oscilloscope daemon: HTTP and WebSocket API, browser UI and Unix socket.

  --config PATH   app.config.json or its directory. Default: the first match in
                  ./config, ~/.local/share/scope-lab/config and
                  /usr/local/share/scope-lab/config
  --driver NAME   mock or pico
  --profile ID    device emulated by the mock driver, for example 5444DMSO
  --node-id NAME  name reported by the API (default: host name)
  -h, --help      show this help
  --version       show the version

Environment:
  SCOPED_API_TOKEN  bearer token, required in lan mode
  SCOPED_DATA_DIR   directory for saved captures and settings profiles

Exit codes: 0 clean shutdown, 1 a system failed to start or stop,
2 bad arguments or app config file.
)";

[[nodiscard]] std::optional<std::string> non_empty_env(const char* name) {
  // NOLINTNEXTLINE(concurrency-mt-unsafe): read during single-threaded startup.
  const char* value = std::getenv(name);
  if (value == nullptr || std::string_view(value).empty()) {
    return std::nullopt;
  }
  return std::string(value);
}

[[nodiscard]] std::optional<std::filesystem::path> data_dir() {
  const auto dir = non_empty_env("SCOPED_DATA_DIR");
  if (!dir.has_value()) {
    return std::nullopt;
  }
  std::error_code ec;
  const auto absolute = std::filesystem::absolute(*dir, ec);
  return ec ? std::filesystem::path(*dir) : absolute;
}

}  // namespace

std::string format_app_error(const AppError& error) {
  return ws::format_error(error,
                          [](AppErrorCode code) { return to_string(code); });
}

std::optional<std::string> info_text(std::string_view arg) {
  if (arg == "--help" || arg == "-h") {
    return std::string(kUsage);
  }
  if (arg == "--version") {
    return std::string("scoped ") + SCOPED_VERSION + "\n";
  }
  return std::nullopt;
}

AppResult<AppConfig> parse_app_args(std::span<char* const> args) {
  AppConfig out;
  std::optional<std::string> config_path;
  const std::vector<std::pair<std::string_view, std::optional<std::string>*>>
      flags{{"--config", &config_path},
            {"--driver", &out.driver},
            {"--profile", &out.profile},
            {"--node-id", &out.node_id}};

  for (std::size_t i = 0; i < args.size(); ++i) {
    // Accepts "--flag value" and "--flag=value".
    const std::string_view arg(args[i]);
    const std::size_t eq = arg.find('=');
    const std::string_view name = arg.substr(0, eq);
    std::optional<std::string>* target = nullptr;
    for (const auto& [flag, slot] : flags) {
      if (flag == name) {
        target = slot;
      }
    }
    if (target == nullptr) {
      return std::unexpected(make_app_error(
          AppErrorCode::InvalidArgument,
          "Unknown argument '" + std::string(arg) + "' (see --help)"));
    }
    if (target->has_value()) {
      return std::unexpected(
          make_app_error(AppErrorCode::InvalidArgument,
                         std::string(name) + " was given more than once"));
    }
    std::string_view value;
    if (eq != std::string_view::npos) {
      value = arg.substr(eq + 1U);
    } else if (i + 1U < args.size()) {
      value = args[++i];
    }
    const bool looks_like_flag =
        eq == std::string_view::npos && value.starts_with("--");
    if (value.empty() || looks_like_flag) {
      return std::unexpected(
          make_app_error(AppErrorCode::InvalidArgument,
                         std::string(name) + " needs a value (see --help)"));
    }
    *target = std::string(value);
  }
  if (config_path.has_value()) {
    out.config_path = std::filesystem::path(*config_path);
  }
  return out;
}

namespace app_detail {

AppError make_app_error(AppErrorCode code, std::string message) {
  return ws::make_error(code, std::move(message), std::string("app"));
}

std::vector<std::filesystem::path> default_config_roots() {
  std::vector<std::filesystem::path> roots{"."};
  if (const auto home = non_empty_env("HOME"); home.has_value()) {
    roots.push_back(std::filesystem::path(*home) / ".local/share/scope-lab");
  }
  roots.emplace_back("/usr/local/share/scope-lab");
  return roots;
}

AppResult<std::filesystem::path> find_app_config(
    const AppConfig& config, const std::vector<std::filesystem::path>& roots) {
  std::vector<std::filesystem::path> candidates;
  std::error_code ec;
  if (config.config_path.has_value()) {
    candidates.push_back(std::filesystem::is_directory(*config.config_path, ec)
                             ? *config.config_path / kAppConfigName
                             : *config.config_path);
  } else {
    for (const auto& root : roots) {
      candidates.push_back(root / "config" / kAppConfigName);
    }
  }

  std::string tried;
  for (const auto& candidate : candidates) {
    if (std::filesystem::is_regular_file(candidate, ec)) {
      const auto absolute = std::filesystem::absolute(candidate, ec);
      return (ec ? candidate : absolute).lexically_normal();
    }
    tried += (tried.empty() ? "" : ", ") + candidate.string();
  }
  return std::unexpected(make_app_error(AppErrorCode::ConfigNotFound,
                                        "No app config found at " + tried));
}

std::string apply_startup_overrides(std::string_view system,
                                    std::string_view user_overrides_json,
                                    const AppConfig& config) {
  nlohmann::json out =
      nlohmann::json::parse(user_overrides_json, nullptr, false);
  if (!out.is_object()) {
    return std::string(user_overrides_json);  // The system reports the error.
  }
  const auto set = [&out](const char* key,
                          const std::optional<std::string>& value) {
    if (value.has_value()) {
      out[key] = *value;
    }
  };
  if (system == "hardware") {
    set("driver", config.driver);
    set("mock_profile", config.profile);
  } else if (system == "transport") {
    set("node_id", config.node_id);
  } else if (const auto dir = data_dir(); dir.has_value()) {
    if (system == "acquisition") {
      set("data_dir", dir->string());
    } else if (system == "config") {
      // In a folder of its own: the API serves every <name>.json next to the
      // captures as a capture.
      set("settings_profiles_path",
          (*dir / "settings/settings_profiles.json").string());
    }
  }
  return out.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

}  // namespace app_detail

}  // namespace ws
