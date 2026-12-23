#include <poll.h>
#include <sys/eventfd.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <mutex>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include "details/common/string_helpers.h"
#include "details/platform/platform.h"

namespace ws::details::platform {

namespace {

static_assert(std::atomic<int>::is_always_lock_free,
              "SignalWakeup requires lock-free std::atomic<int>");

// Global async-signal-safe bridge read by signal_wakeup_handler().
// NEVER acquire g_signal_slot_mutex inside the signal handler!
std::atomic<int> g_signal_eventfd{-1};
std::atomic<int> g_triggered_signal{0};

std::mutex g_signal_slot_mutex;
bool g_signal_slot_installed = false;
struct sigaction g_prev_sigint{};
struct sigaction g_prev_sigterm{};

PlatformError make_errno_error(int err_no, std::string_view context) {
  std::string msg(context);
  if (err_no != 0) {
    msg += ": ";
    msg += std::generic_category().message(err_no);
  }
  return PlatformError{.err_no = err_no, .message = std::move(msg)};
}

PlatformError make_errno_error_noexcept(int err_no,
                                        std::string_view context) noexcept {
  try {
    return make_errno_error(err_no, context);
  } catch (...) {
    return PlatformError{.err_no = err_no, .message = {}};
  }
}

PlatformResult<void> drain_eventfd(int fd) {
  std::uint64_t value = 0;
  while (true) {
    const ssize_t rc = ::read(fd, &value, sizeof(value));
    if (std::cmp_equal(rc, sizeof(value))) {
      return {};
    }
    if (rc < 0) {
      if (errno == EINTR) {
        continue;
      }
      if (errno == EAGAIN) {
        return {};
      }
      return std::unexpected(
          make_errno_error(errno, "read() on SignalWakeup eventfd failed"));
    }
    return {};
  }
}

void drain_eventfd_noexcept(int fd) noexcept {
  if (fd < 0) {
    return;
  }
  std::uint64_t value = 0;
  while (true) {
    const ssize_t rc = ::read(fd, &value, sizeof(value));
    if (std::cmp_equal(rc, sizeof(value))) {
      return;
    }
    if (rc < 0 && errno == EINTR) {
      continue;
    }
    return;
  }
}

int compute_poll_timeout_ms(std::chrono::steady_clock::time_point deadline,
                            bool& expired) noexcept {
  if (expired) {
    return 0;
  }
  const auto now = std::chrono::steady_clock::now();
  if (now >= deadline) {
    expired = true;
    return 0;
  }
  const auto remaining =
      std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now);
  const std::int64_t rem_ms = remaining.count() > 0 ? remaining.count() : 1;
  return static_cast<int>(
      std::min<std::int64_t>(rem_ms, std::numeric_limits<int>::max()));
}

// Checks whether `dir` is an existing directory writable by this process.
// Also checks that at least one POSIX write permission bit is set so an
// explicitly read-only directory (e.g. 0555) is treated consistently even when
// tests execute inside a root container.
bool is_writable_directory(const std::filesystem::path& dir, int& out_errno) {
  struct stat st{};
  if (::stat(dir.c_str(), &st) != 0) {
    out_errno = errno;
    return false;
  }
  if (!S_ISDIR(st.st_mode)) {
    out_errno = ENOTDIR;
    return false;
  }
  constexpr mode_t kAnyWriteBit = S_IWUSR | S_IWGRP | S_IWOTH;
  if ((st.st_mode & kAnyWriteBit) == 0U) {
    out_errno = EACCES;
    return false;
  }
  if (::access(dir.c_str(), W_OK | X_OK) != 0) {
    out_errno = errno;
    return false;
  }
  out_errno = 0;
  return true;
}

bool ensure_writable_parent_dir(const std::filesystem::path& dir,
                                std::optional<mode_t> created_mode,
                                int& out_errno) {
  if (dir.empty()) {
    out_errno = EINVAL;
    return false;
  }

  struct stat st{};
  if (::lstat(dir.c_str(), &st) == 0) {
    if (S_ISLNK(st.st_mode)) {
      // Follow symlink only if it resolves to a writable directory when no
      // strict directory-ownership mode is requested; for private /tmp dirs
      // (created_mode set) refuse symlinks outright.
      if (created_mode.has_value()) {
        out_errno = ELOOP;
        return false;
      }
    }
    return is_writable_directory(dir, out_errno);
  }

  if (errno != ENOENT) {
    out_errno = errno;
    return false;
  }

  // Walk up to the nearest existing ancestor and confirm it is writable before
  // attempting any directory creation so unwritable roots like /run are never
  // probed noisily.
  std::filesystem::path ancestor = dir.parent_path();
  while (!ancestor.empty()) {
    struct stat anc_st{};
    if (::stat(ancestor.c_str(), &anc_st) == 0) {
      if (!is_writable_directory(ancestor, out_errno)) {
        return false;
      }
      break;
    }
    if (errno != ENOENT) {
      out_errno = errno;
      return false;
    }
    const auto next = ancestor.parent_path();
    if (next == ancestor) {
      out_errno = ENOENT;
      return false;
    }
    ancestor = next;
  }

  std::error_code ec;
  std::filesystem::create_directories(dir, ec);
  if (ec) {
    out_errno = ec.value() != 0 ? ec.value() : EIO;
    return false;
  }

  if (created_mode.has_value()) {
    if (::chmod(dir.c_str(), *created_mode) != 0) {
      out_errno = errno;
      return false;
    }
  }

  return is_writable_directory(dir, out_errno);
}

bool try_prepare_private_dir(const std::filesystem::path& parent_root,
                             const std::filesystem::path& leaf_dir, mode_t mode,
                             bool require_owner_match, int& out_errno) {
  if (parent_root.empty() || !is_writable_directory(parent_root, out_errno)) {
    return false;
  }

  struct stat st{};
  if (::lstat(leaf_dir.c_str(), &st) == 0) {
    if (S_ISLNK(st.st_mode)) {
      out_errno = ELOOP;
      return false;
    }
    if (!S_ISDIR(st.st_mode)) {
      out_errno = ENOTDIR;
      return false;
    }
    if (require_owner_match && st.st_uid != ::geteuid()) {
      out_errno = EACCES;
      return false;
    }
    return is_writable_directory(leaf_dir, out_errno);
  }

  if (errno != ENOENT) {
    out_errno = errno;
    return false;
  }

  if (::mkdir(leaf_dir.c_str(), mode) != 0) {
    if (errno != EEXIST) {
      out_errno = errno;
      return false;
    }
  }

  if (::lstat(leaf_dir.c_str(), &st) != 0) {
    out_errno = errno;
    return false;
  }
  if (S_ISLNK(st.st_mode)) {
    out_errno = ELOOP;
    return false;
  }
  if (!S_ISDIR(st.st_mode)) {
    out_errno = ENOTDIR;
    return false;
  }
  if (require_owner_match && st.st_uid != ::geteuid()) {
    out_errno = EACCES;
    return false;
  }

  if (::chmod(leaf_dir.c_str(), mode) != 0) {
    out_errno = errno;
    return false;
  }

  return is_writable_directory(leaf_dir, out_errno);
}

}  // namespace

extern "C" {
static void signal_wakeup_handler(int signum) noexcept {
  const int saved_errno = errno;
  int expected = 0;
  (void)g_triggered_signal.compare_exchange_strong(
      expected, signum, std::memory_order_relaxed, std::memory_order_relaxed);

  const int fd = g_signal_eventfd.load(std::memory_order_relaxed);
  if (fd >= 0) {
    const std::uint64_t one = 1;
    for (int attempt = 0; attempt < 4; ++attempt) {
      const ssize_t rc = ::write(fd, &one, sizeof(one));
      if (std::cmp_equal(rc, sizeof(one))) {
        break;
      }
      if (rc < 0 && errno == EINTR) {
        continue;
      }
      break;
    }
  }

  errno = saved_errno;
}
}  // extern "C"

SignalWakeup::SignalWakeup(int fd) noexcept : fd_(fd) {}

PlatformResult<SignalWakeup> SignalWakeup::create() {
  const int fd = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
  if (fd < 0) {
    return std::unexpected(
        make_errno_error(errno, "eventfd() failed creating SignalWakeup"));
  }
  return SignalWakeup(fd);
}

SignalWakeup::~SignalWakeup() {
  uninstall_signal_handlers();
  close_fd();
}

SignalWakeup::SignalWakeup(SignalWakeup&& other) noexcept
    : fd_(other.fd_),
      owns_signal_handlers_(other.owns_signal_handlers_.exchange(
          false, std::memory_order_acq_rel)),
      notified_(other.notified_.exchange(false, std::memory_order_acq_rel)),
      latched_signal_(
          other.latched_signal_.exchange(0, std::memory_order_acq_rel)) {
  other.fd_ = -1;
}

SignalWakeup& SignalWakeup::operator=(SignalWakeup&& other) noexcept {
  if (this == &other) {
    return *this;
  }

  uninstall_signal_handlers();
  close_fd();

  fd_ = other.fd_;
  other.fd_ = -1;
  owns_signal_handlers_.store(
      other.owns_signal_handlers_.exchange(false, std::memory_order_acq_rel),
      std::memory_order_release);
  notified_.store(other.notified_.exchange(false, std::memory_order_acq_rel),
                  std::memory_order_release);
  latched_signal_.store(
      other.latched_signal_.exchange(0, std::memory_order_acq_rel),
      std::memory_order_release);
  return *this;
}

PlatformResult<void> SignalWakeup::install_signal_handlers() {
  if (fd_ < 0) {
    return std::unexpected(PlatformError{
        .err_no = EBADF,
        .message = "Cannot install signal handlers on closed SignalWakeup",
    });
  }

  std::scoped_lock lock(g_signal_slot_mutex);
  if (owns_signal_handlers_.load(std::memory_order_acquire)) {
    return {};
  }
  if (g_signal_slot_installed) {
    return std::unexpected(PlatformError{
        .err_no = EBUSY,
        .message = "Signal handlers are already owned by another SignalWakeup "
                   "instance",
    });
  }

  g_triggered_signal.store(0, std::memory_order_relaxed);
  g_signal_eventfd.store(fd_, std::memory_order_release);

  struct sigaction sa{};
  sa.sa_handler = &signal_wakeup_handler;
  ::sigemptyset(&sa.sa_mask);
  sa.sa_flags = 0;

  struct sigaction prev_int{};
  if (::sigaction(SIGINT, &sa, &prev_int) != 0) {
    const int err = errno;
    g_signal_eventfd.store(-1, std::memory_order_release);
    return std::unexpected(
        make_errno_error(err, "sigaction(SIGINT) install failed"));
  }

  struct sigaction prev_term{};
  if (::sigaction(SIGTERM, &sa, &prev_term) != 0) {
    const int err = errno;
    (void)::sigaction(SIGINT, &prev_int, nullptr);
    g_signal_eventfd.store(-1, std::memory_order_release);
    return std::unexpected(
        make_errno_error(err, "sigaction(SIGTERM) install failed"));
  }

  g_prev_sigint = prev_int;
  g_prev_sigterm = prev_term;
  g_signal_slot_installed = true;
  owns_signal_handlers_.store(true, std::memory_order_release);
  return {};
}

void SignalWakeup::uninstall_signal_handlers() noexcept {
  if (!owns_signal_handlers_.load(std::memory_order_acquire)) {
    return;
  }

  std::scoped_lock lock(g_signal_slot_mutex);
  if (!owns_signal_handlers_.load(std::memory_order_acquire)) {
    return;
  }

  // Stop the signal handler from writing to our fd before restoring
  // dispositions and eventually closing fd_.
  g_signal_eventfd.store(-1, std::memory_order_release);

  (void)::sigaction(SIGINT, &g_prev_sigint, nullptr);
  (void)::sigaction(SIGTERM, &g_prev_sigterm, nullptr);

  const int sig = g_triggered_signal.exchange(0, std::memory_order_acq_rel);
  if (sig != 0) {
    int expected = 0;
    (void)latched_signal_.compare_exchange_strong(
        expected, sig, std::memory_order_acq_rel, std::memory_order_acquire);
    notified_.store(true, std::memory_order_release);
  }

  g_prev_sigint = {};
  g_prev_sigterm = {};
  g_signal_slot_installed = false;
  owns_signal_handlers_.store(false, std::memory_order_release);
}

PlatformResult<void> SignalWakeup::notify() noexcept {
  if (fd_ < 0) {
    return std::unexpected(make_errno_error_noexcept(
        EBADF, "SignalWakeup::notify() on closed descriptor"));
  }

  notified_.store(true, std::memory_order_release);
  const std::uint64_t one = 1;
  while (true) {
    const ssize_t rc = ::write(fd_, &one, sizeof(one));
    if (std::cmp_equal(rc, sizeof(one))) {
      return {};
    }
    if (rc < 0) {
      if (errno == EINTR) {
        continue;
      }
      if (errno == EAGAIN) {
        // Counter already saturated / notified.
        return {};
      }
      return std::unexpected(make_errno_error_noexcept(
          errno, "write() on SignalWakeup eventfd failed"));
    }
    return {};
  }
}

PlatformResult<bool> SignalWakeup::wait_for(std::chrono::milliseconds timeout) {
  if (fd_ < 0) {
    return std::unexpected(PlatformError{
        .err_no = EBADF,
        .message = "SignalWakeup::wait_for() on closed descriptor",
    });
  }

  const auto clamped = std::max(timeout, std::chrono::milliseconds::zero());
  const auto deadline = std::chrono::steady_clock::now() + clamped;
  bool expired = (clamped == std::chrono::milliseconds::zero());

  while (true) {
    struct pollfd pfd{};
    pfd.fd = fd_;
    pfd.events = POLLIN;
    const int rc = ::poll(&pfd, 1, compute_poll_timeout_ms(deadline, expired));
    if (rc == 0) {
      return false;
    }
    if (rc < 0) {
      if (errno == EINTR) {
        continue;
      }
      return std::unexpected(
          make_errno_error(errno, "poll() on SignalWakeup eventfd failed"));
    }
    if ((pfd.revents & (POLLERR | POLLNVAL)) != 0) {
      return std::unexpected(PlatformError{
          .err_no = EIO,
          .message = "poll() reported POLLERR/POLLNVAL on SignalWakeup",
      });
    }
    if ((pfd.revents & POLLIN) != 0) {
      auto drain_res = drain_eventfd(fd_);
      if (!drain_res.has_value()) {
        return std::unexpected(std::move(drain_res.error()));
      }
      latch_signal_if_owned();
      notified_.store(true, std::memory_order_release);
      return true;
    }
  }
}

PlatformResult<void> SignalWakeup::wait() {
  if (fd_ < 0) {
    return std::unexpected(PlatformError{
        .err_no = EBADF,
        .message = "SignalWakeup::wait() on closed descriptor",
    });
  }

  while (true) {
    struct pollfd pfd{};
    pfd.fd = fd_;
    pfd.events = POLLIN;
    const int rc = ::poll(&pfd, 1, -1);
    if (rc > 0) {
      if ((pfd.revents & (POLLERR | POLLNVAL)) != 0) {
        return std::unexpected(PlatformError{
            .err_no = EIO,
            .message = "poll() reported POLLERR/POLLNVAL on SignalWakeup",
        });
      }
      if ((pfd.revents & POLLIN) != 0) {
        auto drain_res = drain_eventfd(fd_);
        if (!drain_res.has_value()) {
          return std::unexpected(std::move(drain_res.error()));
        }
        latch_signal_if_owned();
        notified_.store(true, std::memory_order_release);
        return {};
      }
    } else if (rc < 0) {
      if (errno == EINTR) {
        continue;
      }
      return std::unexpected(
          make_errno_error(errno, "poll() on SignalWakeup eventfd failed"));
    }
  }
}

bool SignalWakeup::is_notified() const noexcept {
  if (notified_.load(std::memory_order_acquire)) {
    return true;
  }
  if (owns_signal_handlers_.load(std::memory_order_acquire) &&
      g_triggered_signal.load(std::memory_order_acquire) != 0) {
    return true;
  }
  if (fd_ < 0) {
    return false;
  }
  struct pollfd pfd{};
  pfd.fd = fd_;
  pfd.events = POLLIN;
  const int rc = ::poll(&pfd, 1, 0);
  return rc > 0 && ((pfd.revents & POLLIN) != 0);
}

int SignalWakeup::triggered_signal() const noexcept {
  const int latched = latched_signal_.load(std::memory_order_acquire);
  if (latched != 0) {
    return latched;
  }
  if (owns_signal_handlers_.load(std::memory_order_acquire)) {
    return g_triggered_signal.load(std::memory_order_acquire);
  }
  return 0;
}

void SignalWakeup::reset() noexcept {
  drain_eventfd_noexcept(fd_);
  latched_signal_.store(0, std::memory_order_release);
  if (owns_signal_handlers_.load(std::memory_order_acquire)) {
    g_triggered_signal.store(0, std::memory_order_release);
  }
  notified_.store(false, std::memory_order_release);
}

int SignalWakeup::native_fd() const noexcept { return fd_; }

void SignalWakeup::close_fd() noexcept {
  if (fd_ >= 0) {
    (void)::close(fd_);
    fd_ = -1;
  }
}

void SignalWakeup::latch_signal_if_owned() noexcept {
  if (!owns_signal_handlers_.load(std::memory_order_acquire)) {
    return;
  }
  const int sig = g_triggered_signal.load(std::memory_order_acquire);
  if (sig != 0) {
    int expected = 0;
    (void)latched_signal_.compare_exchange_strong(
        expected, sig, std::memory_order_acq_rel, std::memory_order_acquire);
  }
}

PlatformResult<std::filesystem::path> resolve_default_uds_path(
    const std::filesystem::path& preferred_path,
    const UdsPathResolutionEnv& env) {
  int last_errno = EACCES;

  // 1. Preferred path (default: /run/scoped/scoped.sock).
  if (!preferred_path.empty() && preferred_path.has_filename() &&
      preferred_path.filename() != "." && preferred_path.filename() != "..") {
    std::filesystem::path parent = preferred_path.parent_path();
    if (parent.empty()) {
      parent = ".";
    }
    if (ensure_writable_parent_dir(parent, std::nullopt, last_errno)) {
      return preferred_path;
    }
  }

  // 2. <XDG_RUNTIME_DIR>/scoped/scoped.sock (if non-empty, absolute, writable).
  std::filesystem::path xdg_dir;
  if (env.xdg_runtime_dir.has_value()) {
    xdg_dir = *env.xdg_runtime_dir;
  } else if (const char* xdg_env = std::getenv("XDG_RUNTIME_DIR");
             xdg_env != nullptr && *xdg_env != '\0') {
    xdg_dir = std::filesystem::path(xdg_env);
  }

  if (!xdg_dir.empty() && xdg_dir.is_absolute()) {
    const std::filesystem::path xdg_scoped_dir = xdg_dir / "scoped";
    if (try_prepare_private_dir(xdg_dir, xdg_scoped_dir, 0700U,
                                /*require_owner_match=*/false, last_errno)) {
      return xdg_scoped_dir / "scoped.sock";
    }
  }

  // 3. <tmp_root>/scoped-<uid>/scoped.sock (private mode 0700).
  const std::filesystem::path tmp_root =
      env.tmp_root.has_value() ? *env.tmp_root : std::filesystem::path("/tmp");
  const std::uint32_t uid =
      env.uid.has_value() ? *env.uid : static_cast<std::uint32_t>(::geteuid());
  const std::filesystem::path tmp_scoped_dir =
      tmp_root / ("scoped-" + std::to_string(uid));

  if (try_prepare_private_dir(tmp_root, tmp_scoped_dir, 0700U,
                              /*require_owner_match=*/true, last_errno)) {
    return tmp_scoped_dir / "scoped.sock";
  }

  return std::unexpected(make_errno_error(
      last_errno, "Unable to resolve a writable UDS directory"));
}

PlatformResult<std::uint32_t> parse_octal_mode(std::string_view mode_str) {
  if (mode_str.empty()) {
    return std::unexpected(PlatformError{
        .err_no = EINVAL,
        .message = "Octal mode string must not be empty",
    });
  }

  std::uint64_t parsed = 0;
  for (const char ch : mode_str) {
    if (ch < '0' || ch > '7') {
      return std::unexpected(PlatformError{
          .err_no = EINVAL,
          .message = "Octal mode string contains non-octal character",
      });
    }
    parsed = (parsed << 3U) | static_cast<std::uint64_t>(ch - '0');
    if (parsed > 07777U) {
      return std::unexpected(PlatformError{
          .err_no = ERANGE,
          .message = "Octal mode exceeds maximum POSIX mode 07777",
      });
    }
  }

  return static_cast<std::uint32_t>(parsed);
}

PlatformResult<void> apply_uds_permissions(
    const std::filesystem::path& socket_path, std::uint32_t mode) {
  if (socket_path.empty()) {
    return std::unexpected(PlatformError{
        .err_no = EINVAL,
        .message = "UDS socket path must not be empty",
    });
  }

  struct stat st{};
  if (::lstat(socket_path.c_str(), &st) != 0) {
    return std::unexpected(
        make_errno_error(errno, "lstat() failed for UDS socket path"));
  }

  if (S_ISLNK(st.st_mode)) {
    return std::unexpected(PlatformError{
        .err_no = ELOOP,
        .message = "Refusing to apply UDS permissions to a symbolic link",
    });
  }

  const auto masked_mode = static_cast<mode_t>(mode & 07777U);
  if (::chmod(socket_path.c_str(), masked_mode) != 0) {
    return std::unexpected(
        make_errno_error(errno, "chmod() failed for UDS socket path"));
  }

  return {};
}

PlatformResult<void> apply_uds_permissions_0660(
    const std::filesystem::path& socket_path) {
  return apply_uds_permissions(socket_path, 0660U);
}

std::string default_node_id() {
  std::array<char, 256> host_buf{};
  if (::gethostname(host_buf.data(), host_buf.size() - 1U) == 0) {
    host_buf.back() = '\0';
    const std::string_view trimmed =
        ws::details::common::trim_ascii(std::string_view(host_buf.data()));
    if (!trimmed.empty()) {
      return std::string(trimmed);
    }
  }
  return "scoped-node";
}

}  // namespace ws::details::platform
