#include "details/systems/analysis/plugin_registry.h"

#include <plugin_registry.h>

#include <cstddef>
#include <expected>
#include <memory>
#include <mutex>
#include <set>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ws::systems::analysis::plugins {

#if SCOPED_PLUGIN_ENABLED_BASIC_VOLTAGE &&       \
    defined(SCOPED_PLUGIN_IMPL_BASIC_VOLTAGE) && \
    SCOPED_PLUGIN_IMPL_BASIC_VOLTAGE
[[nodiscard]] std::shared_ptr<const IAnalysisPlugin>
create_basic_voltage_plugin();
#endif

#if SCOPED_PLUGIN_ENABLED_TIMING_EDGES &&       \
    defined(SCOPED_PLUGIN_IMPL_TIMING_EDGES) && \
    SCOPED_PLUGIN_IMPL_TIMING_EDGES
[[nodiscard]] std::shared_ptr<const IAnalysisPlugin>
create_timing_edges_plugin();
#endif

#if SCOPED_PLUGIN_ENABLED_GPIO_EVENTS && \
    defined(SCOPED_PLUGIN_IMPL_GPIO_EVENTS) && SCOPED_PLUGIN_IMPL_GPIO_EVENTS
[[nodiscard]] std::shared_ptr<const IAnalysisPlugin>
create_gpio_events_plugin();
#endif

#if SCOPED_PLUGIN_ENABLED_DIFF_CHANNEL &&       \
    defined(SCOPED_PLUGIN_IMPL_DIFF_CHANNEL) && \
    SCOPED_PLUGIN_IMPL_DIFF_CHANNEL
[[nodiscard]] std::shared_ptr<const IAnalysisPlugin>
create_diff_channel_plugin();
#endif

#if SCOPED_PLUGIN_ENABLED_DECODE_UART && \
    defined(SCOPED_PLUGIN_IMPL_DECODE_UART) && SCOPED_PLUGIN_IMPL_DECODE_UART
[[nodiscard]] std::shared_ptr<const IAnalysisPlugin>
create_decode_uart_plugin();
#endif

#if SCOPED_PLUGIN_ENABLED_DECODE_SPI && \
    defined(SCOPED_PLUGIN_IMPL_DECODE_SPI) && SCOPED_PLUGIN_IMPL_DECODE_SPI
[[nodiscard]] std::shared_ptr<const IAnalysisPlugin> create_decode_spi_plugin();
#endif

#if SCOPED_PLUGIN_ENABLED_DECODE_CAN && \
    defined(SCOPED_PLUGIN_IMPL_DECODE_CAN) && SCOPED_PLUGIN_IMPL_DECODE_CAN
[[nodiscard]] std::shared_ptr<const IAnalysisPlugin> create_decode_can_plugin();
#endif

}  // namespace ws::systems::analysis::plugins

namespace ws::systems::analysis::detail {

namespace {

[[nodiscard]] AnalysisError make_registry_error(AnalysisErrorCode code,
                                                std::string message) {
  return ws::make_error(code, std::move(message), std::string("analysis"));
}

}  // namespace

bool PluginRegistry::register_plugin(
    std::shared_ptr<const IAnalysisPlugin> plugin) {
  if (!plugin) {
    return false;
  }
  PluginDescriptor desc = plugin->descriptor();
  if (desc.id.empty()) {
    return false;
  }
  desc.compiled = true;
  desc.enabled = false;
  if (desc.params_schema_json.empty()) {
    desc.params_schema_json = "{}";
  }

  std::string key = desc.id;
  std::unique_lock lk(mutex_);
  auto [it, inserted] = plugins_.try_emplace(
      std::move(key),
      Entry{.descriptor = std::move(desc), .plugin = std::move(plugin)});
  (void)it;
  return inserted;
}

void PluginRegistry::clear_plugins() {
  std::unique_lock lk(mutex_);
  plugins_.clear();
}

void PluginRegistry::set_enabled_plugins(std::vector<std::string> enabled_ids) {
  std::set<std::string, std::less<>> next_allowlist;
  for (auto& id : enabled_ids) {
    if (!id.empty()) {
      next_allowlist.insert(std::move(id));
    }
  }
  std::unique_lock lk(mutex_);
  enabled_allowlist_ = std::move(next_allowlist);
}

std::vector<std::string> PluginRegistry::enabled_plugins() const {
  std::shared_lock lk(mutex_);
  return {enabled_allowlist_.begin(), enabled_allowlist_.end()};
}

std::vector<PluginDescriptor> PluginRegistry::list_descriptors() const {
  std::shared_lock lk(mutex_);
  std::vector<PluginDescriptor> out;
  out.reserve(plugins_.size());
  for (const auto& [id, entry] : plugins_) {
    PluginDescriptor desc = entry.descriptor;
    desc.compiled = true;
    desc.enabled = enabled_allowlist_.contains(id);
    out.push_back(std::move(desc));
  }
  return out;
}

AnalysisResult<std::shared_ptr<const IAnalysisPlugin>>
PluginRegistry::resolve_for_execution(std::string_view plugin_id) const {
  if (plugin_id.empty()) {
    return std::unexpected(make_registry_error(
        AnalysisErrorCode::PluginNotFound, "Plugin ID must not be empty"));
  }

  std::shared_lock lk(mutex_);
  const auto it = plugins_.find(plugin_id);
  if (it == plugins_.end()) {
    return std::unexpected(
        make_registry_error(AnalysisErrorCode::PluginNotFound,
                            "Plugin '" + std::string(plugin_id) +
                                "' is not compiled or registered"));
  }
  if (!enabled_allowlist_.contains(plugin_id)) {
    return std::unexpected(
        make_registry_error(AnalysisErrorCode::PluginDisabled,
                            "Plugin '" + std::string(plugin_id) +
                                "' is disabled by runtime configuration"));
  }
  return it->second.plugin;
}

std::size_t PluginRegistry::compiled_count() const {
  std::shared_lock lk(mutex_);
  return plugins_.size();
}

bool PluginRegistry::is_compiled(std::string_view plugin_id) const {
  std::shared_lock lk(mutex_);
  return plugins_.contains(plugin_id);
}

bool PluginRegistry::is_enabled(std::string_view plugin_id) const {
  std::shared_lock lk(mutex_);
  return plugins_.contains(plugin_id) && enabled_allowlist_.contains(plugin_id);
}

void register_builtin_plugins(PluginRegistry& registry) {
#if SCOPED_PLUGIN_ENABLED_BASIC_VOLTAGE &&       \
    defined(SCOPED_PLUGIN_IMPL_BASIC_VOLTAGE) && \
    SCOPED_PLUGIN_IMPL_BASIC_VOLTAGE
  (void)registry.register_plugin(plugins::create_basic_voltage_plugin());
#endif

#if SCOPED_PLUGIN_ENABLED_TIMING_EDGES &&       \
    defined(SCOPED_PLUGIN_IMPL_TIMING_EDGES) && \
    SCOPED_PLUGIN_IMPL_TIMING_EDGES
  (void)registry.register_plugin(plugins::create_timing_edges_plugin());
#endif

#if SCOPED_PLUGIN_ENABLED_GPIO_EVENTS && \
    defined(SCOPED_PLUGIN_IMPL_GPIO_EVENTS) && SCOPED_PLUGIN_IMPL_GPIO_EVENTS
  (void)registry.register_plugin(plugins::create_gpio_events_plugin());
#endif

#if SCOPED_PLUGIN_ENABLED_DIFF_CHANNEL &&       \
    defined(SCOPED_PLUGIN_IMPL_DIFF_CHANNEL) && \
    SCOPED_PLUGIN_IMPL_DIFF_CHANNEL
  (void)registry.register_plugin(plugins::create_diff_channel_plugin());
#endif

#if SCOPED_PLUGIN_ENABLED_DECODE_UART && \
    defined(SCOPED_PLUGIN_IMPL_DECODE_UART) && SCOPED_PLUGIN_IMPL_DECODE_UART
  (void)registry.register_plugin(plugins::create_decode_uart_plugin());
#endif

#if SCOPED_PLUGIN_ENABLED_DECODE_SPI && \
    defined(SCOPED_PLUGIN_IMPL_DECODE_SPI) && SCOPED_PLUGIN_IMPL_DECODE_SPI
  (void)registry.register_plugin(plugins::create_decode_spi_plugin());
#endif

#if SCOPED_PLUGIN_ENABLED_DECODE_CAN && \
    defined(SCOPED_PLUGIN_IMPL_DECODE_CAN) && SCOPED_PLUGIN_IMPL_DECODE_CAN
  (void)registry.register_plugin(plugins::create_decode_can_plugin());
#endif

  (void)registry;
}

}  // namespace ws::systems::analysis::detail
