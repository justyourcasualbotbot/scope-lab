#ifndef SCOPE_LAB_SYSTEM_SYSTEMS_TRANSPORT_TRANSPORT_SYSTEM_H_
#define SCOPE_LAB_SYSTEM_SYSTEMS_TRANSPORT_TRANSPORT_SYSTEM_H_

#include <isystem.h>
#include <systems/transport/transport_types.h>
#include <ws/bus/bus.h>

#include <chrono>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace ws::systems::transport {

using ClockNowFn = std::function<std::chrono::steady_clock::time_point()>;
using AppStatusJsonProviderFn = std::function<std::string()>;

struct TransportSystemOptions {
  // Optional monotonic clock provider for deterministic heartbeat / ws-ticket
  // TTL tests. When empty, std::chrono::steady_clock::now is used.
  ClockNowFn clock_now;

  // Optional Tier-1 override JSON object (e.g. from config/ci.config.json via
  // ConfigSystem::extract_tier1_overrides("transport")), deep-merged over
  // Tier-1 config values before applying Tier-2 user_overrides_json.
  std::string tier1_overrides_json;

  // Optional in-memory Bearer token override for TSan-safe testing without
  // mutating process environment variables (takes precedence over
  // auth_token_env when set).
  std::optional<std::string> auth_token_override = std::nullopt;

  // Optional callback supplying an aggregated AppStatus JSON object string
  // merged into GET /api/v1/status responses.
  AppStatusJsonProviderFn app_status_json_provider;

  // Path to the canonical portmap wrapper script invoked for persistent
  // non-ephemeral TCP port claims/releases.
  std::filesystem::path portmap_script_path{"scripts/portmap.sh"};

  // Feature flags allowing unit tests to isolate individual listeners.
  bool enable_portmap = true;
  bool enable_tcp = true;
  bool enable_uds = true;
};

class TransportSystem final : public ws::systems::ISystem {
 public:
  explicit TransportSystem(ws::Bus& bus);
  TransportSystem(ws::Bus& bus, TransportSystemOptions options);
  ~TransportSystem() override;

  TransportSystem(const TransportSystem&) = delete;
  TransportSystem& operator=(const TransportSystem&) = delete;
  TransportSystem(TransportSystem&&) = delete;
  TransportSystem& operator=(TransportSystem&&) = delete;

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
  [[nodiscard]] TransportSettings settings() const;
  [[nodiscard]] TransportEndpointInfo endpoint_info() const;
  [[nodiscard]] TransportStatusSnapshot status_snapshot() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace ws::systems::transport

#endif  // SCOPE_LAB_SYSTEM_SYSTEMS_TRANSPORT_TRANSPORT_SYSTEM_H_
