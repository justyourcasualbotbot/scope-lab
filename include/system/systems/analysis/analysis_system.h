#ifndef SCOPE_LAB_SYSTEM_SYSTEMS_ANALYSIS_ANALYSIS_SYSTEM_H_
#define SCOPE_LAB_SYSTEM_SYSTEMS_ANALYSIS_ANALYSIS_SYSTEM_H_

#include <isystem.h>
#include <systems/analysis/analysis_types.h>
#include <systems/analysis/plugin_interfaces.h>
#include <ws/bus/bus.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ws::systems::analysis {

struct AnalysisSystemSettings {
  std::vector<std::string> enabled_plugins{
      "basic_voltage", "timing_edges", "gpio_events", "diff_channel",
      "decode_uart",   "decode_spi",   "decode_can",
  };
  std::uint32_t max_decoded_frames_per_call = 10000;

  [[nodiscard]] bool operator==(const AnalysisSystemSettings&) const = default;
};

struct AnalysisSystemOptions {
  // Bounded depth for analysis.work queue (overflow rejects with
  // AnalysisErrorCode::QueueFull).
  std::size_t max_queue_depth = 32;

  // Optional programmatically registered plugins appended alongside compiled
  // built-in plugins during initialize().
  std::vector<std::shared_ptr<const IAnalysisPlugin>> extra_plugins;

  // Optional Tier-1 override JSON object (e.g. from config/ci.config.json via
  // ConfigSystem::extract_tier1_overrides("analysis")), deep-merged over
  // Tier-1 config values before applying Tier-2 user_overrides_json.
  std::string tier1_overrides_json;
};

class AnalysisSystem final : public ws::systems::ISystem {
 public:
  explicit AnalysisSystem(ws::Bus& bus);
  AnalysisSystem(ws::Bus& bus, AnalysisSystemOptions options);
  ~AnalysisSystem() override;

  AnalysisSystem(const AnalysisSystem&) = delete;
  AnalysisSystem& operator=(const AnalysisSystem&) = delete;
  AnalysisSystem(AnalysisSystem&&) = delete;
  AnalysisSystem& operator=(AnalysisSystem&&) = delete;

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

  // Thread-safe read-only state queries.
  [[nodiscard]] AnalysisSystemSettings settings() const;
  [[nodiscard]] std::vector<PluginDescriptor> list_plugins() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// Convenience synchronous wrapper over RunAnalysis translating bus queue
// rejection into native AnalysisErrorCode::QueueFull and other bus transport
// failures into structured upstream AnalyzeError values.
[[nodiscard]] inline AnalyzeOutcome<AnalyzeResult> run_analysis_sync(
    ws::Bus& bus, RunAnalysis req,
    std::chrono::milliseconds timeout = std::chrono::seconds{30},
    ws::CommandOptions opts = {}) {
  auto res = bus.send_request<RunAnalysis::Response>(std::move(req),
                                                     std::move(opts), timeout);
  if (!res.has_value()) {
    const auto& bus_err = res.error();
    if (bus_err.code == ws::BusErrorCode::QueueFull) {
      return std::unexpected(AnalyzeError::from_analysis(ws::make_error(
          AnalysisErrorCode::QueueFull,
          bus_err.message.value_or("Analysis work queue is full"),
          std::string("analysis"), bus_err.context)));
    }
    const auto bus_source =
        (bus_err.source.has_value() && !bus_err.source->empty())
            ? bus_err.source
            : std::optional<std::string>(std::string("bus"));
    return std::unexpected(AnalyzeError{
        .error = ws::make_error(AnalysisErrorCode::PluginExecutionFailed,
                                bus_err.message, bus_source, bus_err.context),
        .upstream_domain = std::string("bus"),
        .upstream_code = std::string(ws::to_string(bus_err.code)),
    });
  }
  return std::move(*res);
}

}  // namespace ws::systems::analysis

#endif  // SCOPE_LAB_SYSTEM_SYSTEMS_ANALYSIS_ANALYSIS_SYSTEM_H_
