#ifndef SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_TRANSPORT_CONFIG_SCHEMA_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_TRANSPORT_CONFIG_SCHEMA_H_

#include <systems/config/config_types.h>
#include <systems/transport/transport_types.h>
#include <ws/config/config_loader.h>

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace ws::details::transport {

inline constexpr int kPortmapExitNotInstalled = 3;

struct HotConfigRejection {
  std::string field_path;
  std::string reason;
};

[[nodiscard]] ws::ConfigSchema make_transport_config_schema();

[[nodiscard]] ws::systems::transport::TransportSettings
extract_transport_settings(const ws::Config& cfg);

[[nodiscard]] std::string resolve_transport_api_token(
    const ws::systems::transport::TransportSettings& settings,
    const std::optional<std::string>& override_token);

[[nodiscard]] std::optional<HotConfigRejection>
apply_transport_hot_config_diff_item(
    const ws::systems::config::ConfigFieldDiff& diff,
    ws::systems::transport::TransportSettings& next, bool& changed);

struct PortmapExecResult {
  int exit_code = -1;
  std::string output;
};

// Invokes portmap.sh via POSIX fork + execv (NEVER std::system() / shell
// interpolation). Captures bounded combined stdout/stderr diagnostics and
// returns {exit_code, output} (exit_code == 3 means portmap not installed).
[[nodiscard]] PortmapExecResult run_portmap_execv(
    const std::filesystem::path& script_path,
    const std::vector<std::string>& args);

}  // namespace ws::details::transport

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_TRANSPORT_CONFIG_SCHEMA_H_
