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

struct HardwareWorkerConfig {
  std::size_t max_queue_depth = 64;
  std::filesystem::path profiles_dir;
  ClockNowFn clock_now;
  std::function<void(HardwareState, std::optional<std::string>)>
      on_state_change;
  std::function<void()> on_tick;
};

// Single-owner hardware thread owning IOscilloscope, bounded command queue,
// deterministic watchdog abort thread, and runtime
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

  // Asks for the end of the capture that runs now, if any, and returns at once.
  // The capture ends with CaptureAborted. Thread-safe.
  void request_abort_active_capture() noexcept;

  // Bounded asynchronous submissions (return QueueFull immediately when queue
  // depth reaches max_queue_depth, HardwareReleased when released, or
  // CaptureAborted when stopped).
  [[nodiscard]] HardwareResult<std::future<HardwareResult<AcquisitionConfig>>>
  enqueue_apply_config(AcquisitionConfig config,
                       std::optional<std::chrono::steady_clock::time_point>
                           not_after = std::nullopt);

  [[nodiscard]] HardwareResult<
      std::future<HardwareResult<CapturedBlockMetadata>>>
  enqueue_block_capture(
      CaptureBufferTarget target,
      std::optional<AcquisitionConfig> config_override,
      std::uint32_t timeout_ms,
      std::optional<std::uint64_t> expected_config_revision = std::nullopt);

  [[nodiscard]] HardwareResult<
      std::future<HardwareResult<CapturedBlockMetadata>>>
  enqueue_preview_capture(CaptureBufferTarget target,
                          std::optional<std::uint64_t> num_samples,
                          std::uint32_t timeout_ms,
                          std::uint64_t stream_id = 0);

  // Synchronous convenience wrappers over enqueue_*.
  // An apply_config still queued at not_after fails with QueueFull and never
  // reaches the driver.
  [[nodiscard]] HardwareResult<AcquisitionConfig> apply_config(
      AcquisitionConfig config,
      std::optional<std::chrono::steady_clock::time_point> not_after =
          std::nullopt);

  // Fails with ConfigRevisionMismatch, without arming, when another revision is
  // active at the moment the capture would start.
  [[nodiscard]] HardwareResult<CapturedBlockMetadata> execute_block_capture(
      CaptureBufferTarget target,
      std::optional<AcquisitionConfig> config_override,
      std::uint32_t timeout_ms,
      std::optional<std::uint64_t> expected_config_revision = std::nullopt);

  [[nodiscard]] HardwareResult<CapturedBlockMetadata> execute_preview_capture(
      CaptureBufferTarget target, std::optional<std::uint64_t> num_samples,
      std::uint32_t timeout_ms, std::uint64_t stream_id = 0);

  // See EndPreviewStream. The state leaves Previewing at once.
  void end_preview_stream(std::uint64_t stream_id);

  // Runtime USB handoff (preempts queue and aborts in-flight capture).
  [[nodiscard]] HardwareResult<void> release_hardware();
  [[nodiscard]] HardwareResult<WorkerAcquireResult> acquire_hardware(
      AcquisitionConfig config_to_restore);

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
    std::optional<std::uint64_t> expected_config_revision;
    std::promise<HardwareResult<CapturedBlockMetadata>> promise;
  };

  struct PreviewCaptureTask {
    CaptureBufferTarget target;
    std::optional<std::uint64_t> num_samples = std::nullopt;
    std::uint32_t timeout_ms = 5000;
    std::uint64_t stream_id = 0;
    std::promise<HardwareResult<CapturedBlockMetadata>> promise;
  };

  struct ReleaseTask {
    std::promise<HardwareResult<void>> promise;
  };

  struct AcquireTask {
    AcquisitionConfig config_to_restore;
    std::promise<HardwareResult<WorkerAcquireResult>> promise;
  };

  using WorkerTask = std::variant<InitTask, ApplyConfigTask, BlockCaptureTask,
                                  PreviewCaptureTask, ReleaseTask, AcquireTask>;

  void worker_loop(const std::stop_token& stop_token);
  [[nodiscard]] std::optional<WorkerTask> wait_for_next_task(
      const std::stop_token& stop_token);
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

  void fail_pending_tasks(HardwareErrorCode code, std::string_view message);
  [[nodiscard]] bool set_state_locked(HardwareState next_state) noexcept;
  // Leaves the active state once a task is done.
  void return_to_resting_state();
  void notify_state_change(
      HardwareState next_state,
      std::optional<std::string> detail = std::nullopt) const;
  // Only records the wish and wakes the watchdog thread, which alone calls the
  // driver. Needs watchdog_mutex_.
  void abort_active_capture_locked() noexcept;
  // Watchdog thread only. Releases the lock during the call to the driver.
  void call_driver_abort(std::unique_lock<std::mutex>& watchdog_lock) noexcept;
  // How long the watchdog thread may sleep. Needs watchdog_mutex_.
  [[nodiscard]] std::chrono::milliseconds watchdog_sleep_locked() const;
  // A preview may wait long for its trigger, so newer work stops it.
  void preempt_preview() noexcept;
  void transition_state(HardwareState next_state,
                        std::optional<std::string> detail = std::nullopt);

  [[nodiscard]] HardwareResult<WorkerStartResult> open_and_configure_driver(
      const AcquisitionConfig& config_to_apply);

  // Applies a config for one capture only or, when temporary is null, puts the
  // active config back if the previous capture used its own.
  [[nodiscard]] HardwareResult<void> configure_for_capture(
      const AcquisitionConfig* temporary);

  // preview is null for a block capture.
  [[nodiscard]] HardwareResult<CapturedBlockMetadata> run_capture_with_watchdog(
      const CaptureBufferTarget& target, std::uint32_t timeout_ms,
      const PreviewCaptureTask* preview);
  // Needs queue_mutex_.
  [[nodiscard]] bool stream_ended_locked(
      std::uint64_t stream_id) const noexcept;

  std::unique_ptr<IOscilloscope> driver_;
  HardwareWorkerConfig config_;

  // Worker queue, state transitions & lifecycle synchronization.
  // Strict lock order: queue_mutex_ -> watchdog_mutex_.
  mutable std::mutex queue_mutex_;
  std::condition_variable_any queue_cv_;
  std::deque<WorkerTask> queue_;

  // The running capture and its end (never acquire queue_mutex_ while holding
  // watchdog_mutex_, and hold neither while calling the driver).
  std::mutex watchdog_mutex_;
  std::condition_variable_any watchdog_cv_;
  std::chrono::steady_clock::time_point watchdog_deadline_;
  // Set from before arm_and_capture_into() until after it has returned and no
  // abort_capture() is running any more.
  std::stop_source* active_capture_stop_ = nullptr;
  // Counts captures, so that the watchdog thread notices a new one.
  std::uint64_t capture_number_ = 0;
  // Stream of the active preview; 0 for anything else.
  std::uint64_t active_preview_stream_ = 0;

  // Worker-thread-only state (accessed strictly on worker_thread_).
  DeviceCapabilities worker_capabilities_;
  AcquisitionConfig worker_active_config_;
  // Counts with HardwareSystem's revision. Captures are stamped here, because
  // only this thread knows which configuration a capture really used.
  std::uint64_t worker_config_revision_ = 0;
  bool driver_config_is_temporary_ = false;
  std::size_t pending_release_requests_ = 0;
  // The state stays Previewing until then, so it does not flip on every frame.
  std::chrono::steady_clock::time_point previewing_until_;
  // The newest live view that had a preview.
  std::uint64_t previewing_stream_ = 0;
  // This and all earlier live views have ended.
  std::uint64_t ended_preview_stream_ = 0;

  std::jthread watchdog_thread_;
  std::jthread worker_thread_;

  // 1-byte flags & atomic state (grouped to minimize padding).
  bool custom_clock_provided_ = false;
  bool running_ = false;
  bool stopping_ = false;
  bool released_ = false;
  std::atomic<HardwareState> state_{HardwareState::Disconnected};
  bool watchdog_fired_ = false;
  // Of the running capture.
  bool abort_requested_ = false;
  bool driver_abort_called_ = false;
  // abort_capture() is running; the capture must not be left before its end.
  bool driver_abort_running_ = false;
  bool active_capture_is_preview_ = false;
  // The preview was stopped for newer work; live view goes on.
  bool preview_preempted_ = false;
};

}  // namespace ws::systems::hardware::detail

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_HARDWARE_HARDWARE_WORKER_H_
