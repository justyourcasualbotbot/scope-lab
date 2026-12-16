#ifndef SCOPE_LAB_SYSTEM_SYSTEMS_ACQUISITION_ACQUISITION_SYSTEM_H_
#define SCOPE_LAB_SYSTEM_SYSTEMS_ACQUISITION_ACQUISITION_SYSTEM_H_

#include <isystem.h>
#include <systems/acquisition/acquisition_types.h>
#include <ws/bus/bus.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace ws::systems::acquisition {

using ClockNowFn = std::function<std::chrono::steady_clock::time_point()>;

struct AcquisitionSystemSettings {
  std::uint64_t max_samples_per_capture = 4'000'000;
  std::uint32_t preview_slab_count = 2;
  std::uint32_t capture_ring_slabs = 8;
  std::string data_dir{"var/captures"};
  bool persist_captures = true;
  std::uint32_t default_envelope_bins = 1200;
  std::uint32_t request_id_cache_size = 64;
  std::uint32_t request_id_ttl_s = 300;

  [[nodiscard]] bool operator==(const AcquisitionSystemSettings&) const =
      default;
};

struct AcquisitionSystemOptions {
  // Optional monotonic clock provider for deterministic request_id TTL tests.
  // When empty, std::chrono::steady_clock::now is used.
  ClockNowFn clock_now;

  // Bounded depth for AcquisitionSystem work admission (bounded rejection with
  // AcquisitionErrorCode::QueueFull on overflow).
  std::size_t max_queue_depth = 64;
};

class AcquisitionSystem final : public ws::systems::ISystem {
 public:
  explicit AcquisitionSystem(ws::Bus& bus);
  AcquisitionSystem(ws::Bus& bus, AcquisitionSystemOptions options);
  ~AcquisitionSystem() override;

  AcquisitionSystem(const AcquisitionSystem&) = delete;
  AcquisitionSystem& operator=(const AcquisitionSystem&) = delete;
  AcquisitionSystem(AcquisitionSystem&&) = delete;
  AcquisitionSystem& operator=(AcquisitionSystem&&) = delete;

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

  // Thread-safe active state queries.
  [[nodiscard]] AcquisitionSystemSettings settings() const;

  // Blocks until all queued and in-flight background persistence jobs complete
  // (or until timeout expires). Returns true when fully drained.
  bool flush_persistence(
      std::chrono::milliseconds timeout = std::chrono::seconds(30));

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace ws::systems::acquisition

#endif  // SCOPE_LAB_SYSTEM_SYSTEMS_ACQUISITION_ACQUISITION_SYSTEM_H_
