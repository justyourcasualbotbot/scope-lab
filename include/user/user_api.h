#ifndef SCOPE_LAB_USER_USER_API_H_
#define SCOPE_LAB_USER_USER_API_H_

// Public contract of the scoped daemon and the only authored header that
// app/main.cpp includes. The generated user_types.h supplies the system types.

#include <user_types.h>
#include <ws/error/error.h>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace ws {

enum class AppErrorCode : std::uint8_t {
  InvalidArgument,
  ConfigNotFound,
  ConfigInvalid,
  SystemInitFailed,
  SystemStartFailed,
  SystemStopFailed,
  AlreadyRunning,
  NotRunning,
};

using AppError = ws::Error<AppErrorCode>;

template <typename T>
using AppResult = std::expected<T, AppError>;

[[nodiscard]] constexpr std::string_view to_string(AppErrorCode code) noexcept {
  switch (code) {
    case AppErrorCode::InvalidArgument:
      return "InvalidArgument";
    case AppErrorCode::ConfigNotFound:
      return "ConfigNotFound";
    case AppErrorCode::ConfigInvalid:
      return "ConfigInvalid";
    case AppErrorCode::SystemInitFailed:
      return "SystemInitFailed";
    case AppErrorCode::SystemStartFailed:
      return "SystemStartFailed";
    case AppErrorCode::SystemStopFailed:
      return "SystemStopFailed";
    case AppErrorCode::AlreadyRunning:
      return "AlreadyRunning";
    case AppErrorCode::NotRunning:
      return "NotRunning";
  }
  return "UnknownAppErrorCode";
}

[[nodiscard]] std::string format_app_error(const AppError& error);

// Process exit code: 2 when the caller must fix arguments or configuration, so
// a service manager should not retry; 1 for every other failure.
[[nodiscard]] constexpr int exit_code(AppErrorCode code) noexcept {
  return (code == AppErrorCode::InvalidArgument ||
          code == AppErrorCode::ConfigNotFound ||
          code == AppErrorCode::ConfigInvalid)
             ? 2
             : 1;
}

// Startup options. Every field set here wins over the configuration files.
struct AppConfig {
  // app.config.json or the directory holding it. Unset: the first match in
  // ./config, ~/.local/share/scope-lab/config and
  // /usr/local/share/scope-lab/config.
  std::optional<std::filesystem::path> config_path = std::nullopt;
  std::optional<std::string> driver = std::nullopt;
  std::optional<std::string> profile = std::nullopt;
  std::optional<std::string> node_id = std::nullopt;

  [[nodiscard]] bool operator==(const AppConfig&) const = default;
};

// Parses the scoped command line, without the program name.
[[nodiscard]] AppResult<AppConfig> parse_app_args(std::span<char* const> args);

// Text for --help, -h and --version; empty for any other argument.
[[nodiscard]] std::optional<std::string> info_text(std::string_view arg);

struct AppStatus {
  bool running = false;
  std::size_t healthy_systems = 0;
  std::size_t degraded_systems = 0;  // Every system that is not healthy.
  std::optional<std::string> degraded_detail = std::nullopt;  // The first one.

  [[nodiscard]] bool operator==(const AppStatus&) const = default;
};

// Owns the message bus and the five systems behind the scoped daemon. start(),
// stop(), status() and endpoint() may be called from any thread.
class App {
 public:
  App();
  ~App();

  App(const App&) = delete;
  App& operator=(const App&) = delete;
  App(App&&) = delete;
  App& operator=(App&&) = delete;

  // Starts every system in order. On failure, whatever had started is stopped
  // again. SIGINT and SIGTERM then request shutdown until stop().
  [[nodiscard]] auto start(const AppConfig& config = {}) -> AppResult<void>;

  // Blocks until SIGINT, SIGTERM, request_shutdown() or stop().
  [[nodiscard]] auto wait_for_shutdown() -> AppResult<void>;
  void request_shutdown() noexcept;

  // Stops every system in reverse order, even when one of them fails. A second
  // SIGINT or SIGTERM during stop() ends the process at once.
  [[nodiscard]] auto stop() -> AppResult<void>;

  [[nodiscard]] auto status() const -> AppStatus;
  // Where the daemon is listening; empty while it is not running.
  [[nodiscard]] auto endpoint() const
      -> std::optional<systems::transport::TransportEndpointInfo>;
  // One line naming the version, the addresses and the node.
  [[nodiscard]] auto ready_line() const -> std::string;

 private:
  class Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace ws

#endif  // SCOPE_LAB_USER_USER_API_H_
