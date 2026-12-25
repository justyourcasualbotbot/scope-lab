#ifndef SCOPE_LAB_DETAILS_SYSTEMS_HARDWARE_HARDWARE_WORKER_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_HARDWARE_HARDWARE_WORKER_H_

#include <systems/hardware/hardware_system.h>
#include <systems/hardware/hardware_types.h>

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>
#include <variant>
#include <vector>

#include "details/systems/hardware/ioscilloscope.h"

namespace ws::systems::hardware::detail {

inline constexpr std::uint64_t kMaxPreviewSamples = 4'000'000ULL;

struct WorkerStartResult {
  DeviceCapabilities capabilities;
  AcquisitionConfig active_config;
  std::optional<HardwareError> profile_load_error;
};

struct WorkerAcquireResult {
  DeviceCapabilities capabilities;
  AcquisitionConfig active_config;
  std::optional<HardwareError> profile_load_error;
};

struct WorkerBlockCaptureResult {
  CapturedBlockMetadata metadata;
  bool config_updated = false;
  AcquisitionConfig applied_config;
};

struct HardwareWorkerConfig {
  std::size_t max_queue_depth = 64;
  std::filesystem::path profiles_dir;
  std::uint32_t preview_target_fps = 30;
  std::uint32_t default_capture_timeout_ms = 5000;
  ClockNowFn clock_now;
  std::function<void(HardwareState, std::optional<std::string>)>
      on_state_change;
  std::function<void(std::uint64_t, const CapturedBlockMetadata&)>
      on_preview_frame;
  std::function<void()> on_tick;
};

// Single-owner hardware thread owning IOscilloscope, bounded command queue,
// deterministic watchdog abort thread, preview cadence loop, and runtime
// release_hardware/acquire_hardware lifecycle.
class HardwareWorker {
 public:
  HardwareWorker(std::unique_ptr<IOscilloscope> driver,
                 HardwareWorkerConfig config);
  ~HardwareWorker();

  HardwareWorker(const HardwareWorker&) = delete;
  HardwareWorker& operator=(const HardwareWorker&) = delete;
  HardwareWorker(HardwareWorker&&) = delete;
  HardwareWorker& operator=(HardwareWorker&&) = delete;

  // Starts watchdog + worker threads, opens driver on worker thread,
  // intersects DeviceProfile if needed, and applies initial_config.
  [[nodiscard]] HardwareResult<WorkerStartResult> start(
      const AcquisitionConfig& initial_config);

  // Aborts any in-flight capture, fails queued tasks with CaptureAborted,
  // joins watchdog & worker threads cleanly, and closes driver on worker
  // thread. Safe to call multiple times.
  void stop();

  // Thread-safe immediate abort of any in-flight capture (does not mark
  // watchdog_fired_ so caller receives CaptureAborted).
  void request_abort_active_capture() noexcept;

  // Bounded asynchronous submissions (return QueueFull immediately when queue
  // depth reaches max_queue_depth, HardwareReleased when released, or
  // CaptureAborted when stopped).
  [[nodiscard]] HardwareResult<std::future<HardwareResult<AcquisitionConfig>>>
  enqueue_apply_config(AcquisitionConfig config,
                       std::optional<std::chrono::steady_clock::time_point>
                           not_after = std::nullopt);

  [[nodiscard]] HardwareResult<
      std::future<HardwareResult<WorkerBlockCaptureResult>>>
  enqueue_block_capture(CaptureBufferTarget target,
                        std::optional<AcquisitionConfig> config_override,
                        std::uint32_t timeout_ms,
                        std::function<void(const AcquisitionConfig&)>
                            on_config_applied = nullptr);

  [[nodiscard]] HardwareResult<
      std::future<HardwareResult<CapturedBlockMetadata>>>
  enqueue_preview_capture(CaptureBufferTarget target,
                          std::optional<std::uint64_t> num_samples,
                          std::uint32_t timeout_ms);

  // Synchronous convenience wrappers over enqueue_*.
  // An apply_config still queued at not_after fails with QueueFull and never
  // reaches the driver.
  [[nodiscard]] HardwareResult<AcquisitionConfig> apply_config(
      AcquisitionConfig config,
      std::optional<std::chrono::steady_clock::time_point> not_after =
          std::nullopt);

  [[nodiscard]] HardwareResult<WorkerBlockCaptureResult> execute_block_capture(
      CaptureBufferTarget target,
      std::optional<AcquisitionConfig> config_override,
      std::uint32_t timeout_ms,
      std::function<void(const AcquisitionConfig&)> on_config_applied =
          nullptr);

  [[nodiscard]] HardwareResult<CapturedBlockMetadata> execute_preview_capture(
      CaptureBufferTarget target, std::optional<std::uint64_t> num_samples,
      std::uint32_t timeout_ms);

  // Preview control.
  [[nodiscard]] HardwareResult<void> start_preview(
      std::optional<std::uint32_t> target_fps,
      std::optional<std::uint64_t> num_samples);
  void stop_preview();

  // Runtime USB handoff (preempts queue and aborts in-flight capture).
  [[nodiscard]] HardwareResult<void> release_hardware();
  [[nodiscard]] HardwareResult<WorkerAcquireResult> acquire_hardware(
      AcquisitionConfig config_to_restore);

  // Hot-reload update for preview cadence and preview capture timeout.
  void update_runtime_settings(std::uint32_t preview_target_fps,
                               std::uint32_t default_capture_timeout_ms);

  // State queries (lock-free / mutex-safe).
  [[nodiscard]] HardwareState state() const noexcept;
  [[nodiscard]] bool is_running() const noexcept;
  [[nodiscard]] bool is_released() const noexcept;
  [[nodiscard]] std::size_t pending_queue_depth() const;

 private:
  struct InitTask {
    AcquisitionConfig initial_config;
    std::promise<HardwareResult<WorkerStartResult>> promise;
  };

  struct ApplyConfigTask {
    AcquisitionConfig config;
    std::optional<std::chrono::steady_clock::time_point> not_after;
    std::promise<HardwareResult<AcquisitionConfig>> promise;
  };

  struct BlockCaptureTask {
    CaptureBufferTarget target;
    std::optional<AcquisitionConfig> config_override;
    std::uint32_t timeout_ms = 5000;
    std::function<void(const AcquisitionConfig&)> on_config_applied;
    std::promise<HardwareResult<WorkerBlockCaptureResult>> promise;
  };

  struct PreviewCaptureTask {
    CaptureBufferTarget target;
    std::optional<std::uint64_t> num_samples = std::nullopt;
    std::uint32_t timeout_ms = 5000;
    std::promise<HardwareResult<CapturedBlockMetadata>> promise;
  };

  struct ReleaseTask {
    std::promise<HardwareResult<void>> promise;
  };

  struct AcquireTask {
    AcquisitionConfig config_to_restore;
    std::promise<HardwareResult<WorkerAcquireResult>> promise;
  };

  enum class CaptureKind : std::uint8_t {
    Block,
    InternalPreview,
    ExternalPreview,
  };

  using WorkerTask = std::variant<InitTask, ApplyConfigTask, BlockCaptureTask,
                                  PreviewCaptureTask, ReleaseTask, AcquireTask>;

  void worker_loop(const std::stop_token& stop_token);
  [[nodiscard]] bool wait_for_next_work(const std::stop_token& stop_token,
                                        std::optional<WorkerTask>& next_task);
  void watchdog_loop(const std::stop_token& stop_token);

  void handle_task(WorkerTask& task, const std::stop_token& stop_token);
  void handle_init_task(InitTask& task);
  void handle_apply_config_task(ApplyConfigTask& task);
  void handle_block_capture_task(BlockCaptureTask& task,
                                 const std::stop_token& stop_token);
  void handle_preview_capture_task(PreviewCaptureTask& task,
                                   const std::stop_token& stop_token);
  void handle_release_task(ReleaseTask& task);
  void handle_acquire_task(AcquireTask& task);

  void run_preview_frame(const std::stop_token& stop_token);
  [[nodiscard]] bool prepare_preview_buffers();
  void fail_pending_tasks(HardwareErrorCode code, std::string_view message);
  [[nodiscard]] bool set_state_locked(HardwareState next_state) noexcept;
  void notify_state_change(
      HardwareState next_state,
      std::optional<std::string> detail = std::nullopt) const;
  void abort_active_capture_locked() noexcept;
  void transition_state(HardwareState next_state,
                        std::optional<std::string> detail = std::nullopt);

  [[nodiscard]] HardwareResult<WorkerStartResult> open_and_configure_driver(
      const AcquisitionConfig& config_to_apply);

  [[nodiscard]] HardwareResult<CapturedBlockMetadata> run_capture_with_watchdog(
      const CaptureBufferTarget& target, std::uint32_t timeout_ms,
      const std::stop_token& worker_stop_token, CaptureKind kind);

  std::unique_ptr<IOscilloscope> driver_;
  HardwareWorkerConfig config_;

  // Worker queue, state transitions & lifecycle synchronization.
  // Strict lock order: queue_mutex_ -> watchdog_mutex_.
  mutable std::mutex queue_mutex_;
  std::condition_variable_any queue_cv_;
  std::deque<WorkerTask> queue_;

  // Watchdog & driver abort/close serialization (never acquire queue_mutex_
  // while holding watchdog_mutex_).
  std::mutex watchdog_mutex_;
  std::condition_variable_any watchdog_cv_;
  std::chrono::steady_clock::time_point watchdog_deadline_;
  std::stop_source* active_capture_stop_ = nullptr;

  // Worker-thread-only state (accessed strictly on worker_thread_).
  DeviceCapabilities worker_capabilities_;
  AcquisitionConfig worker_active_config_;
  std::array<std::vector<std::int16_t>, kAnalogChannelCount>
      preview_analog_buffers_;
  std::array<std::vector<std::int16_t>, kDigitalPortCount>
      preview_digital_buffers_;
  std::size_t pending_release_requests_ = 0;
  std::uint64_t preview_sequence_ = 0;
  std::chrono::steady_clock::time_point next_preview_at_;

  std::jthread watchdog_thread_;
  std::jthread worker_thread_;

  // 4-byte scalars.
  std::uint32_t preview_fps_ = 30;
  std::uint32_t default_capture_timeout_ms_ = 5000;

  // 1-byte flags & atomic state (grouped to minimize padding).
  bool custom_clock_provided_ = false;
  bool running_ = false;
  bool stopping_ = false;
  bool released_ = false;
  bool preview_enabled_ = false;
  bool preview_fps_overridden_ = false;
  bool preview_buffers_dirty_ = true;
  std::atomic<HardwareState> state_{HardwareState::Disconnected};
  bool watchdog_armed_ = false;
  bool watchdog_fired_ = false;
  bool active_capture_is_preview_ = false;
  bool next_preview_initialized_ = false;
};

}  // namespace ws::systems::hardware::detail

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_HARDWARE_HARDWARE_WORKER_H_
