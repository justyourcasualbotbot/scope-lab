#ifndef SCOPE_LAB_SYSTEM_SYSTEMS_HARDWARE_HARDWARE_SYSTEM_H_
#define SCOPE_LAB_SYSTEM_SYSTEMS_HARDWARE_HARDWARE_SYSTEM_H_

#include <isystem.h>
#include <systems/hardware/hardware_types.h>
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

namespace ws::systems::hardware {

namespace detail {
class IOscilloscope;
}  // namespace detail

using ClockNowFn = std::function<std::chrono::steady_clock::time_point()>;
using DriverFactoryFn = std::function<std::unique_ptr<detail::IOscilloscope>()>;

struct HardwareSystemSettings {
  DriverKind driver = DriverKind::Mock;
  std::string mock_profile{"5444DMSO"};
  std::string profiles_dir{"config/profiles"};
  std::uint32_t capture_timeout_default_ms = 5000;
  std::uint32_t capture_timeout_max_ms = 60000;
  std::uint32_t manual_lock_idle_timeout_s = 300;
  std::uint32_t ws_disconnect_grace_s = 15;
  std::uint32_t preview_target_fps = 30;

  [[nodiscard]] bool operator==(const HardwareSystemSettings&) const = default;
};

struct HardwareSystemOptions {
  // Optional monotonic clock provider for deterministic watchdog / lease tests.
  // When empty, std::chrono::steady_clock::now is used.
  ClockNowFn clock_now;

  // Optional driver factory for injecting custom / fault-injected IOscilloscope
  // instances in unit tests without leaking src/details/ into public headers.
  // When empty, HardwareSystem instantiates MockDriver or PicoDriver from
  // config.
  DriverFactoryFn driver_factory;

  // Bounded depth for HardwareSystem work admission (`hardware.work` bus
  // endpoint and HardwareWorker command queue; bounded rejection on overflow).
  std::size_t max_queue_depth = 64;

  // Optional Tier-1 override JSON object (e.g. from config/ci.config.json via
  // ConfigSystem::extract_tier1_overrides("hardware")), deep-merged over
  // Tier-1 config values before applying Tier-2 user_overrides_json.
  std::string tier1_overrides_json;
};

class HardwareSystem final : public ws::systems::ISystem {
 public:
  explicit HardwareSystem(ws::Bus& bus);
  HardwareSystem(ws::Bus& bus, HardwareSystemOptions options);
  ~HardwareSystem() override;

  HardwareSystem(const HardwareSystem&) = delete;
  HardwareSystem& operator=(const HardwareSystem&) = delete;
  HardwareSystem(HardwareSystem&&) = delete;
  HardwareSystem& operator=(HardwareSystem&&) = delete;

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
  [[nodiscard]] HardwareSystemSettings settings() const;
  [[nodiscard]] HardwareStatusSnapshot status_snapshot() const;
  [[nodiscard]] DeviceCapabilities capabilities() const;
  [[nodiscard]] LeaseStatus lease_status() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace ws::systems::hardware

#endif  // SCOPE_LAB_SYSTEM_SYSTEMS_HARDWARE_HARDWARE_SYSTEM_H_
