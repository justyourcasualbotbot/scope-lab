#ifndef SCOPE_LAB_DETAILS_SYSTEMS_CONFIG_FILE_WATCHER_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_CONFIG_FILE_WATCHER_H_

#include <array>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <new>
#include <stop_token>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace ws::systems::config::detail {

struct FileFingerprint {
  bool exists = false;
  std::uint64_t size = 0;
  std::uint64_t content_hash = 0;

  [[nodiscard]] bool operator==(const FileFingerprint&) const = default;
};

[[nodiscard]] inline FileFingerprint compute_file_fingerprint(
    const std::filesystem::path& path) {
  FileFingerprint fp{};
  std::error_code ec;
  const auto status = std::filesystem::status(path, ec);
  if (ec || !std::filesystem::exists(status) ||
      std::filesystem::is_directory(status)) {
    return fp;
  }

  fp.exists = true;
  const auto file_size = std::filesystem::file_size(path, ec);
  if (!ec) {
    fp.size = static_cast<std::uint64_t>(file_size);
  }

  // FNV-1a 64-bit hash over the file bytes ensures deterministic change
  // detection even when two writes land within the same filesystem timestamp
  // tick. Config files are small (typically < 10 KB).
  constexpr std::uint64_t kFnvOffsetBasis = 14695981039346656037ULL;
  constexpr std::uint64_t kFnvPrime = 1099511628211ULL;
  std::uint64_t hash = kFnvOffsetBasis;

  try {
    std::ifstream input(path, std::ios::in | std::ios::binary);
    if (input.is_open()) {
      std::array<char, 4096> buffer{};
      const auto buf_size = static_cast<std::streamsize>(buffer.size());
      while (input.read(buffer.data(), buf_size) || input.gcount() > 0) {
        const auto count = static_cast<std::size_t>(input.gcount());
        for (std::size_t i = 0; i < count; ++i) {
          hash ^= static_cast<std::uint8_t>(buffer[i]);
          hash *= kFnvPrime;
        }
        if (input.eof()) {
          break;
        }
      }
    }
  } catch (const std::ios_base::failure&) {
    return FileFingerprint{};
  } catch (const std::bad_alloc&) {
    return FileFingerprint{};
  }
  fp.content_hash = hash;
  return fp;
}

class FileWatcher {
 public:
  using ChangeCallback =
      std::function<void(const std::vector<std::filesystem::path>&)>;
  using PollHook = std::function<void()>;

  FileWatcher() = default;
  ~FileWatcher() { stop(); }

  FileWatcher(const FileWatcher&) = delete;
  FileWatcher& operator=(const FileWatcher&) = delete;
  FileWatcher(FileWatcher&&) = delete;
  FileWatcher& operator=(FileWatcher&&) = delete;

  void watch(const std::filesystem::path& path) {
    if (path.empty()) {
      return;
    }
    const std::filesystem::path normalized = path.lexically_normal();
    const FileFingerprint baseline = compute_file_fingerprint(normalized);
    std::scoped_lock lock(mutex_);
    entries_[normalized] = baseline;
  }

  void unwatch(const std::filesystem::path& path) {
    const std::filesystem::path normalized = path.lexically_normal();
    std::scoped_lock lock(mutex_);
    entries_.erase(normalized);
  }

  void clear() {
    std::scoped_lock lock(mutex_);
    entries_.clear();
  }

  void set_poll_interval(std::chrono::milliseconds interval) {
    {
      std::scoped_lock lock(mutex_);
      poll_interval_ = interval;
    }
    cv_.notify_all();
  }

  void set_enabled(bool enabled) {
    {
      std::scoped_lock lock(mutex_);
      enabled_ = enabled;
    }
    cv_.notify_all();
  }

  void set_poll_hook(PollHook hook) {
    std::scoped_lock lock(mutex_);
    poll_hook_ = std::move(hook);
  }

  void set_change_callback(ChangeCallback on_change) {
    std::scoped_lock lock(mutex_);
    on_change_ = std::move(on_change);
  }

  void start(std::chrono::milliseconds poll_interval, bool enabled,
             ChangeCallback on_change) {
    stop();
    {
      std::scoped_lock lock(mutex_);
      poll_interval_ = poll_interval;
      enabled_ = enabled;
      on_change_ = std::move(on_change);
      manual_trigger_ = false;
      running_ = true;
    }
    thread_ = std::jthread(
        [this](const std::stop_token& stop_token) { run_loop(stop_token); });
  }

  void stop() {
    if (thread_.joinable()) {
      thread_.request_stop();
      cv_.notify_all();
      thread_.join();
    }
    std::scoped_lock lock(mutex_);
    running_ = false;
    manual_trigger_ = false;
  }

  [[nodiscard]] bool is_running() const {
    std::scoped_lock lock(mutex_);
    return running_;
  }

  // Synchronously scans all watched files once and invokes the change callback
  // outside internal locks if any file fingerprints changed.
  std::size_t poll_once() {
    std::scoped_lock poll_lock(poll_mutex_);

    std::vector<std::pair<std::filesystem::path, FileFingerprint>> snapshot;
    PollHook hook;
    {
      std::scoped_lock lock(mutex_);
      snapshot.reserve(entries_.size());
      for (const auto& [path, fp] : entries_) {
        snapshot.emplace_back(path, fp);
      }
      hook = poll_hook_;
    }

    if (hook) {
      hook();
    }

    std::vector<std::pair<std::filesystem::path, FileFingerprint>> updated;
    std::vector<std::filesystem::path> changed;
    for (const auto& [path, prev_fp] : snapshot) {
      const FileFingerprint next_fp = compute_file_fingerprint(path);
      if (next_fp != prev_fp) {
        updated.emplace_back(path, next_fp);
        changed.push_back(path);
      }
    }

    ChangeCallback callback;
    {
      std::scoped_lock lock(mutex_);
      for (const auto& [path, next_fp] : updated) {
        if (const auto it = entries_.find(path); it != entries_.end()) {
          it->second = next_fp;
        }
      }
      callback = on_change_;
    }

    if (!changed.empty() && callback) {
      callback(changed);
    }
    return changed.size();
  }

  // Wakes the background watcher thread to perform an immediate poll cycle.
  void trigger_poll() {
    {
      std::scoped_lock lock(mutex_);
      manual_trigger_ = true;
    }
    cv_.notify_all();
  }

 private:
  void run_loop(const std::stop_token& stop_token) {
    while (!stop_token.stop_requested()) {
      bool should_poll = false;
      {
        std::unique_lock lock(mutex_);
        if (manual_trigger_) {
          manual_trigger_ = false;
          should_poll = true;
        } else if (!enabled_) {
          cv_.wait(lock, stop_token,
                   [this]() { return manual_trigger_ || enabled_; });
          if (stop_token.stop_requested()) {
            break;
          }
          if (manual_trigger_) {
            manual_trigger_ = false;
            should_poll = true;
          }
        } else {
          const auto interval = poll_interval_;
          const bool woken =
              cv_.wait_for(lock, stop_token, interval, [this, interval]() {
                return manual_trigger_ || !enabled_ ||
                       poll_interval_ != interval;
              });
          if (stop_token.stop_requested()) {
            break;
          }
          if (manual_trigger_) {
            manual_trigger_ = false;
            should_poll = true;
          } else if (!woken && enabled_) {
            should_poll = true;
          }
        }
      }

      if (should_poll && !stop_token.stop_requested()) {
        (void)poll_once();
      }
    }
  }

  // Lock ordering: poll_mutex_ (outer, only in poll_once) -> mutex_ (inner).
  std::mutex poll_mutex_;
  mutable std::mutex mutex_;
  std::condition_variable_any cv_;
  std::map<std::filesystem::path, FileFingerprint> entries_;
  std::chrono::milliseconds poll_interval_{500};
  bool enabled_ = true;
  bool manual_trigger_ = false;
  bool running_ = false;
  ChangeCallback on_change_;
  PollHook poll_hook_;
  std::jthread thread_;
};

}  // namespace ws::systems::config::detail

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_CONFIG_FILE_WATCHER_H_
