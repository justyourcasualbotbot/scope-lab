#ifndef SCOPE_LAB_DETAILS_PLATFORM_PLATFORM_H_
#define SCOPE_LAB_DETAILS_PLATFORM_PLATFORM_H_

#include <atomic>
#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace ws::details::platform {

struct PlatformError {
  int err_no = 0;
  std::string message;

  [[nodiscard]] bool operator==(const PlatformError&) const = default;
};

template <typename T>
using PlatformResult = std::expected<T, PlatformError>;

// Linux eventfd-backed, async-signal-safe wakeup primitive used by app/main.cpp
// and TransportSystem to coordinate shutdown and POSIX signal delivery without
// ever invoking non-async-signal-safe functions inside a signal handler.
class SignalWakeup {
 public:
  [[nodiscard]] static PlatformResult<SignalWakeup> create();

  ~SignalWakeup();

  SignalWakeup(const SignalWakeup&) = delete;
  SignalWakeup& operator=(const SignalWakeup&) = delete;

  SignalWakeup(SignalWakeup&& other) noexcept;
  SignalWakeup& operator=(SignalWakeup&& other) noexcept;

  // Installs async-signal-safe POSIX sigaction handlers for SIGINT and SIGTERM
  // that record the signal number and wake this instance's eventfd. Rejects
  // with EBUSY if another SignalWakeup instance currently owns the process-wide
  // signal handler slot. Idempotent if this instance already owns the slot.
  [[nodiscard]] PlatformResult<void> install_signal_handlers();

  // Restores prior SIGINT and SIGTERM dispositions and releases the global
  // signal handler slot if owned by this instance. Safe to call repeatedly.
  void uninstall_signal_handlers() noexcept;

  // Wakes any thread waiting on this SignalWakeup (EAGAIN treated as already
  // notified). Safe to call concurrently from other threads.
  [[nodiscard]] PlatformResult<void> notify() noexcept;

  // Waits up to `timeout` for a notification or signal. Drains the underlying
  // eventfd on wake and returns true, or returns false on timeout. Handles
  // EINTR cleanly against a monotonic steady_clock deadline.
  [[nodiscard]] PlatformResult<bool> wait_for(
      std::chrono::milliseconds timeout);

  // Blocks until notified or woken by a registered signal, draining the
  // underlying eventfd.
  [[nodiscard]] PlatformResult<void> wait();

  // Returns true if notified (via notify(), signal, or pending eventfd read)
  // since construction or the last reset().
  [[nodiscard]] bool is_notified() const noexcept;

  // Returns 0 if woken via notify() (or not woken by a signal), or the signal
  // number (e.g. SIGINT / SIGTERM) if woken by a registered POSIX signal.
  [[nodiscard]] int triggered_signal() const noexcept;

  // Drains any unread eventfd count and clears notified & triggered-signal
  // state.
  void reset() noexcept;

  // Underlying non-blocking eventfd descriptor for external poll integration
  // (-1 if moved-from).
  [[nodiscard]] int native_fd() const noexcept;

 private:
  explicit SignalWakeup(int fd) noexcept;

  void close_fd() noexcept;
  void latch_signal_if_owned() noexcept;

  int fd_ = -1;
  std::atomic<bool> owns_signal_handlers_{false};
  std::atomic<bool> notified_{false};
  std::atomic<int> latched_signal_{0};
};

// Optional environment overrides for deterministic UDS path resolution tests.
// Any unset field falls back to the live process environment (XDG_RUNTIME_DIR,
// "/tmp", and ::geteuid()).
struct UdsPathResolutionEnv {
  std::optional<std::filesystem::path> xdg_runtime_dir = std::nullopt;
  std::optional<std::filesystem::path> tmp_root = std::nullopt;
  std::optional<std::uint32_t> uid = std::nullopt;
};

// Resolves a writable Unix domain socket path using the fallback chain:
//   1. preferred_path (default "/run/scoped/scoped.sock") if its parent
//      directory exists and is writable or can be created cleanly.
//   2. <XDG_RUNTIME_DIR>/scoped/scoped.sock if XDG_RUNTIME_DIR is non-empty,
//      absolute, and writable.
//   3. <tmp_root>/scoped-<uid>/scoped.sock (ensuring directory mode 0700).
[[nodiscard]] PlatformResult<std::filesystem::path> resolve_default_uds_path(
    const std::filesystem::path& preferred_path = "/run/scoped/scoped.sock",
    const UdsPathResolutionEnv& env = {});

// Parses an octal POSIX file mode string (e.g. "0660" -> 0660U). Rejects
// empty strings, non-octal characters, and values outside [0, 07777].
[[nodiscard]] PlatformResult<std::uint32_t> parse_octal_mode(
    std::string_view mode_str);

// Applies POSIX permissions to an existing non-symlink UDS path (checked with
// ::lstat first). Refuses symlinks and missing paths.
[[nodiscard]] PlatformResult<void> apply_uds_permissions(
    const std::filesystem::path& socket_path, std::uint32_t mode);

// Convenience wrapper applying mode 0660 to a bound UDS path.
[[nodiscard]] PlatformResult<void> apply_uds_permissions_0660(
    const std::filesystem::path& socket_path);

// Returns the host hostname trimmed of ASCII whitespace, falling back to
// "scoped-node" if unavailable or empty.
[[nodiscard]] std::string default_node_id();

}  // namespace ws::details::platform

#endif  // SCOPE_LAB_DETAILS_PLATFORM_PLATFORM_H_
