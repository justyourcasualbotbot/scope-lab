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

// Invokes portmap.sh via POSIX fork + execv (NEVER std::system() / shell
// interpolation). Returns child exit code (3 = portmap not installed).
[[nodiscard]] int run_portmap_execv(const std::filesystem::path& script_path,
                                    const std::vector<std::string>& args);

}  // namespace ws::details::transport

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_TRANSPORT_CONFIG_SCHEMA_H_
