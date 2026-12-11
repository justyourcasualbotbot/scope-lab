#ifndef SCOPE_LAB_SYSTEM_ISYSTEM_H_
#define SCOPE_LAB_SYSTEM_ISYSTEM_H_

#include <ws/error/error.h>

#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace ws::systems {

// Universal lifecycle errors. Domain error codes are defined per system
// alongside their ws::Error<> alias in <name>_types.h.
enum class SystemErrorCode : std::uint8_t {
  InitFailed,
  StartFailed,
  StopFailed,
  InvalidState,
};

using SystemError = ws::Error<SystemErrorCode>;

template <typename T>
using SystemResult = ws::Result<T, SystemErrorCode>;

[[nodiscard]] constexpr std::string_view to_string(
    SystemErrorCode code) noexcept {
  switch (code) {
    case SystemErrorCode::InitFailed:
      return "InitFailed";
    case SystemErrorCode::StartFailed:
      return "StartFailed";
    case SystemErrorCode::StopFailed:
      return "StopFailed";
    case SystemErrorCode::InvalidState:
      return "InvalidState";
  }
  return "UnknownSystemErrorCode";
}

[[nodiscard]] inline std::string format_system_error(const SystemError& error) {
  return ws::format_error(error,
                          [](SystemErrorCode code) { return to_string(code); });
}

enum class Health : std::uint8_t {
  Healthy,
  Degraded,
  Stopped,
  Failed,
};

[[nodiscard]] constexpr std::string_view to_string(Health state) noexcept {
  switch (state) {
    case Health::Healthy:
      return "healthy";
    case Health::Degraded:
      return "degraded";
    case Health::Stopped:
      return "stopped";
    case Health::Failed:
      return "failed";
  }
  return "unknown";
}

struct HealthStatus {
  Health state = Health::Stopped;
  std::optional<std::string> detail = std::nullopt;

  [[nodiscard]] constexpr bool is_healthy() const noexcept {
    return state == Health::Healthy;
  }

  [[nodiscard]] bool operator==(const HealthStatus&) const = default;
};

class ISystem {
 public:
  ISystem() = default;
  virtual ~ISystem() = default;

  ISystem(const ISystem&) = delete;
  ISystem& operator=(const ISystem&) = delete;
  ISystem(ISystem&&) = delete;
  ISystem& operator=(ISystem&&) = delete;

  virtual auto initialize(std::filesystem::path const& config_path,
                          std::string_view user_overrides_json)
      -> std::expected<void, SystemError> = 0;
  virtual auto start() -> std::expected<void, SystemError> = 0;
  virtual auto stop() -> std::expected<void, SystemError> = 0;

  [[nodiscard]] virtual auto name() const -> std::string_view = 0;
  [[nodiscard]] virtual auto version() const -> std::string_view = 0;
  [[nodiscard]] virtual auto health() const -> HealthStatus = 0;
};

}  // namespace ws::systems

namespace ws {

using systems::Health;
using systems::HealthStatus;
using systems::ISystem;
using systems::SystemError;
using systems::SystemErrorCode;
using systems::SystemResult;

}  // namespace ws

#endif  // SCOPE_LAB_SYSTEM_ISYSTEM_H_
