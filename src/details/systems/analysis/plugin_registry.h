#ifndef SCOPE_LAB_DETAILS_SYSTEMS_ANALYSIS_PLUGIN_REGISTRY_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_ANALYSIS_PLUGIN_REGISTRY_H_

#include <systems/analysis/analysis_types.h>
#include <systems/analysis/plugin_interfaces.h>

#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <vector>

namespace ws::systems::analysis::detail {

// Thread-safe two-level opt-in plugin registry:
//   Level 1 (Compile-time): register_builtin_plugins() registers only plugins
//     enabled in generated <plugin_registry.h> (SCOPED_PLUGIN_ENABLED_<NAME>)
//     and linked via SCOPED_PLUGIN_IMPL_<NAME>. In the `minimal` preset
//     (SCOPED_ENABLE_PLUGINS=OFF), 0 built-in plugins are compiled/registered.
//   Level 2 (Runtime): set_enabled_plugins() atomically swaps the active
//     allowlist from config/systems/analysis.json (hot-reloadable via
//     ConfigChanged).
class PluginRegistry final {
 public:
  PluginRegistry() = default;
  ~PluginRegistry() = default;

  PluginRegistry(const PluginRegistry&) = delete;
  PluginRegistry& operator=(const PluginRegistry&) = delete;
  PluginRegistry(PluginRegistry&&) = delete;
  PluginRegistry& operator=(PluginRegistry&&) = delete;

  // Registers a compiled/provided plugin instance. Returns false if plugin is
  // null, has an empty descriptor.id, or collides with an existing plugin ID.
  [[nodiscard]] bool register_plugin(
      std::shared_ptr<const IAnalysisPlugin> plugin);

  // Removes all registered plugins (retaining the runtime allowlist unless
  // updated separately).
  void clear_plugins();

  // Atomically replaces the runtime allowlist of enabled plugin IDs.
  void set_enabled_plugins(std::vector<std::string> enabled_ids);

  // Returns a snapshot of the runtime allowlist (sorted).
  [[nodiscard]] std::vector<std::string> enabled_plugins() const;

  // Returns descriptors for all registered (compiled) plugins, sorted by id,
  // with `compiled = true` and `enabled` reflecting the active allowlist.
  [[nodiscard]] std::vector<PluginDescriptor> list_descriptors() const;

  // Resolves a plugin ID for execution under two-level opt-in rules:
  //   - Unknown / excluded at compile time -> AnalysisErrorCode::PluginNotFound
  //   - Compiled but omitted from runtime allowlist ->
  //     AnalysisErrorCode::PluginDisabled
  //   - Compiled and enabled -> plugin pointer
  [[nodiscard]] AnalysisResult<std::shared_ptr<const IAnalysisPlugin>>
  resolve_for_execution(std::string_view plugin_id) const;

  [[nodiscard]] std::size_t compiled_count() const;
  [[nodiscard]] bool is_compiled(std::string_view plugin_id) const;
  [[nodiscard]] bool is_enabled(std::string_view plugin_id) const;

 private:
  struct Entry {
    PluginDescriptor descriptor;
    std::shared_ptr<const IAnalysisPlugin> plugin;
  };

  mutable std::shared_mutex mutex_;
  std::map<std::string, Entry, std::less<>> plugins_;
  std::set<std::string, std::less<>> enabled_allowlist_;
};

// Explicit compile-time registration wired to generated <plugin_registry.h>
// (never static-init registration). Registers every built-in plugin that is
// both enabled via SCOPED_PLUGIN_ENABLED_<NAME> and compiled via
// SCOPED_PLUGIN_IMPL_<NAME>.
void register_builtin_plugins(PluginRegistry& registry);

}  // namespace ws::systems::analysis::detail

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_ANALYSIS_PLUGIN_REGISTRY_H_
