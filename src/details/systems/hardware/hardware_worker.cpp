#include "details/systems/hardware/hardware_worker.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>

#include "details/systems/hardware/device_profile.h"

namespace ws::systems::hardware::detail {
namespace {

constexpr std::string_view kWorkerSource = "hardware.worker";
constexpr std::chrono::milliseconds kCustomClockPollStep{2};
constexpr std::chrono::milliseconds kSteadyClockPollStep{10};
constexpr std::chrono::milliseconds kCustomClockIdleTick{5};
constexpr std::chrono::milliseconds kSteadyClockIdleTick{25};
// Longer than one frame at the lowest preview rate (1 fps).
constexpr std::chrono::milliseconds kPreviewLinger{1500};

[[nodiscard]] HardwareError make_worker_error(HardwareErrorCode code,
                                              std::string message) {
  return ws::make_error(code, std::move(message), std::string(kWorkerSource));
}

template <typename T>
void fulfill_error(std::promise<HardwareResult<T>>& promise,
                   HardwareErrorCode code, std::string_view message) {
  promise.set_value(
      std::unexpected(make_worker_error(code, std::string(message))));
}

void discard_close_result(const HardwareResult<void>& res) noexcept {
  if (!res.has_value()) {
    (void)res.error().code;
  }
}

}  // namespace

HardwareWorker::HardwareWorker(std::unique_ptr<IOscilloscope> driver,
                               HardwareWorkerConfig config)
    : driver_(std::move(driver)),
      config_(std::move(config)),
      custom_clock_provided_(static_cast<bool>(config_.clock_now)) {
  if (config_.max_queue_depth == 0) {
    config_.max_queue_depth = 1;
  }
  if (!config_.clock_now) {
    config_.clock_now = []() { return std::chrono::steady_clock::now(); };
  }
}

HardwareWorker::~HardwareWorker() {
  try {
    stop();
  } catch (...) {
    state_.store(HardwareState::Disconnected, std::memory_order_release);
  }
}

HardwareResult<WorkerStartResult> HardwareWorker::start(
    const AcquisitionConfig& initial_config) {
  if (!driver_) {
    return std::unexpected(make_worker_error(HardwareErrorCode::DriverError,
                                             "HardwareWorker has no driver"));
  }

  std::future<HardwareResult<WorkerStartResult>> init_future;
  {
    std::scoped_lock lock(queue_mutex_);
    if (running_) {
      return std::unexpected(make_worker_error(
          HardwareErrorCode::DeviceBusy, "HardwareWorker is already running"));
    }
    running_ = true;
    stopping_ = false;
    released_ = false;
    pending_release_requests_ = 0;
    previewing_until_ = {};
    queue_.clear();

    InitTask task;
    task.initial_config = initial_config;
    init_future = task.promise.get_future();
    queue_.emplace_back(std::move(task));
  }

  watchdog_thread_ =
      std::jthread([this](const std::stop_token& st) { watchdog_loop(st); });
  worker_thread_ =
      std::jthread([this](const std::stop_token& st) { worker_loop(st); });
  queue_cv_.notify_one();

  auto result = init_future.get();
  if (!result.has_value()) {
    stop();
    return std::unexpected(std::move(result.error()));
  }
  return result;
}

void HardwareWorker::stop() {
  {
    std::scoped_lock lock(queue_mutex_);
    if (!running_ && !worker_thread_.joinable() &&
        !watchdog_thread_.joinable()) {
      return;
    }
    stopping_ = true;
  }

  // Stop watchdog first so it cannot invoke driver_->abort_capture() while
  // worker_thread_ shuts down and closes the driver.
  if (watchdog_thread_.joinable()) {
    watchdog_thread_.request_stop();
    watchdog_cv_.notify_all();
    watchdog_thread_.join();
  }

  // Abort any in-flight capture synchronously under watchdog_mutex_ before
  // waking worker_thread_ to exit and close the driver.
  request_abort_active_capture();

  if (worker_thread_.joinable()) {
    worker_thread_.request_stop();
    queue_cv_.notify_all();
    worker_thread_.join();
  }

  fail_pending_tasks(HardwareErrorCode::CaptureAborted,
                     "HardwareWorker stopped before task could execute");

  bool state_changed = false;
  {
    std::scoped_lock lock(queue_mutex_);
    running_ = false;
    stopping_ = false;
    released_ = false;
    pending_release_requests_ = 0;
    state_changed = set_state_locked(HardwareState::Disconnected);
  }
  if (state_changed) {
    notify_state_change(HardwareState::Disconnected, "stopped");
  }
}

void HardwareWorker::abort_active_capture_locked() noexcept {
  if (active_capture_stop_ != nullptr) {
    active_capture_stop_->request_stop();
    if (driver_) {
      driver_->abort_capture();
    }
  }
}

void HardwareWorker::request_abort_active_capture() noexcept {
  std::scoped_lock lock(watchdog_mutex_);
  abort_active_capture_locked();
}

void HardwareWorker::preempt_preview() noexcept {
  std::scoped_lock lock(watchdog_mutex_);
  if (active_capture_is_preview_) {
    preview_preempted_ = true;
    abort_active_capture_locked();
  }
}

HardwareResult<std::future<HardwareResult<AcquisitionConfig>>>
HardwareWorker::enqueue_apply_config(
    AcquisitionConfig config,
    std::optional<std::chrono::steady_clock::time_point> not_after) {
  std::scoped_lock lock(queue_mutex_);
  if (!running_ || stopping_) {
    return std::unexpected(make_worker_error(HardwareErrorCode::CaptureAborted,
                                             "HardwareWorker is not running"));
  }
  if (released_) {
    return std::unexpected(make_worker_error(
        HardwareErrorCode::HardwareReleased,
        "Hardware is currently released; call AcquireHardware first"));
  }
  if (queue_.size() >= config_.max_queue_depth) {
    return std::unexpected(
        make_worker_error(HardwareErrorCode::QueueFull,
                          "HardwareWorker command queue is saturated"));
  }

  ApplyConfigTask task;
  task.config = std::move(config);
  task.not_after = not_after;
  auto future = task.promise.get_future();
  queue_.emplace_back(std::move(task));
  // Under the lock, so that it cannot hit a preview that starts afterwards.
  preempt_preview();
  queue_cv_.notify_one();
  return future;
}

HardwareResult<std::future<HardwareResult<CapturedBlockMetadata>>>
HardwareWorker::enqueue_block_capture(
    CaptureBufferTarget target,
    std::optional<AcquisitionConfig> config_override, std::uint32_t timeout_ms,
    std::optional<std::uint64_t> expected_config_revision) {
  std::future<HardwareResult<CapturedBlockMetadata>> future;
  {
    std::scoped_lock lock(queue_mutex_);
    if (!running_ || stopping_) {
      return std::unexpected(make_worker_error(
          HardwareErrorCode::CaptureAborted, "HardwareWorker is not running"));
    }
    if (released_) {
      return std::unexpected(make_worker_error(
          HardwareErrorCode::HardwareReleased,
          "Hardware is currently released; call AcquireHardware first"));
    }
    if (queue_.size() >= config_.max_queue_depth) {
      return std::unexpected(
          make_worker_error(HardwareErrorCode::QueueFull,
                            "HardwareWorker command queue is saturated"));
    }

    BlockCaptureTask task;
    task.target = target;
    task.config_override = std::move(config_override);
    task.timeout_ms = timeout_ms;
    task.expected_config_revision = expected_config_revision;
    future = task.promise.get_future();
    queue_.emplace_back(std::move(task));
    // Under the lock, so that it cannot hit a preview that starts afterwards.
    preempt_preview();
  }

  queue_cv_.notify_one();
  return future;
}

HardwareResult<std::future<HardwareResult<CapturedBlockMetadata>>>
HardwareWorker::enqueue_preview_capture(
    CaptureBufferTarget target, std::optional<std::uint64_t> num_samples,
    std::uint32_t timeout_ms, std::uint64_t stream_id,
    std::optional<std::chrono::steady_clock::time_point> not_after) {
  if (num_samples.has_value() &&
      (*num_samples == 0 || *num_samples > kMaxPreviewSamples)) {
    return std::unexpected(
        make_worker_error(HardwareErrorCode::ConfigInvalid,
                          "Preview num_samples must be between 1 and " +
                              std::to_string(kMaxPreviewSamples)));
  }

  std::scoped_lock lock(queue_mutex_);
  if (!running_ || stopping_) {
    return std::unexpected(make_worker_error(HardwareErrorCode::CaptureAborted,
                                             "HardwareWorker is not running"));
  }
  if (released_) {
    return std::unexpected(make_worker_error(
        HardwareErrorCode::HardwareReleased,
        "Hardware is currently released; call AcquireHardware first"));
  }
  if (queue_.size() >= config_.max_queue_depth) {
    return std::unexpected(
        make_worker_error(HardwareErrorCode::QueueFull,
                          "HardwareWorker command queue is saturated"));
  }

  PreviewCaptureTask task;
  task.target = target;
  task.num_samples = num_samples;
  task.timeout_ms = timeout_ms;
  task.stream_id = stream_id;
  task.not_after = not_after;
  auto future = task.promise.get_future();
  queue_.emplace_back(std::move(task));
  queue_cv_.notify_one();
  return future;
}

HardwareResult<AcquisitionConfig> HardwareWorker::apply_config(
    AcquisitionConfig config,
    std::optional<std::chrono::steady_clock::time_point> not_after) {
  auto fut = enqueue_apply_config(std::move(config), not_after);
  if (!fut.has_value()) {
    return std::unexpected(std::move(fut.error()));
  }
  return fut->get();
}

HardwareResult<CapturedBlockMetadata> HardwareWorker::execute_block_capture(
    CaptureBufferTarget target,
    std::optional<AcquisitionConfig> config_override, std::uint32_t timeout_ms,
    std::optional<std::uint64_t> expected_config_revision) {
  auto fut = enqueue_block_capture(target, std::move(config_override),
                                   timeout_ms, expected_config_revision);
  if (!fut.has_value()) {
    return std::unexpected(std::move(fut.error()));
  }
  return fut->get();
}

HardwareResult<CapturedBlockMetadata> HardwareWorker::execute_preview_capture(
    CaptureBufferTarget target, std::optional<std::uint64_t> num_samples,
    std::uint32_t timeout_ms, std::uint64_t stream_id,
    std::optional<std::chrono::steady_clock::time_point> not_after) {
  auto fut = enqueue_preview_capture(target, num_samples, timeout_ms, stream_id,
                                     not_after);
  if (!fut.has_value()) {
    return std::unexpected(std::move(fut.error()));
  }
  return fut->get();
}

bool HardwareWorker::stream_ended_locked(
    std::uint64_t stream_id) const noexcept {
  return stream_id != 0 && stream_id <= ended_preview_stream_;
}

void HardwareWorker::end_preview_stream(std::uint64_t stream_id) {
  {
    std::scoped_lock lock(queue_mutex_, watchdog_mutex_);
    ended_preview_stream_ = std::max(ended_preview_stream_, stream_id);
    if (stream_ended_locked(active_preview_stream_)) {
      abort_active_capture_locked();
    }
    if (previewing_stream_ <= ended_preview_stream_) {
      previewing_until_ = {};
    }
  }
  // The worker thread changes the state, so that events keep their order.
  queue_cv_.notify_one();
}

HardwareResult<void> HardwareWorker::release_hardware() {
  std::future<HardwareResult<void>> future;
  {
    std::scoped_lock lock(queue_mutex_);
    if (!running_ || stopping_) {
      return std::unexpected(make_worker_error(
          HardwareErrorCode::CaptureAborted, "HardwareWorker is not running"));
    }
    ++pending_release_requests_;
    ReleaseTask task;
    future = task.promise.get_future();
    queue_.emplace_front(std::move(task));
  }

  // Interrupt any active capture immediately under watchdog_mutex_ so
  // ReleaseHardware does not wait for a long trigger timeout or race with
  // driver_->close().
  request_abort_active_capture();
  queue_cv_.notify_one();
  return future.get();
}

HardwareResult<WorkerAcquireResult> HardwareWorker::acquire_hardware(
    AcquisitionConfig config_to_restore) {
  std::future<HardwareResult<WorkerAcquireResult>> future;
  {
    std::scoped_lock lock(queue_mutex_);
    if (!running_ || stopping_) {
      return std::unexpected(make_worker_error(
          HardwareErrorCode::CaptureAborted, "HardwareWorker is not running"));
    }
    AcquireTask task;
    task.config_to_restore = std::move(config_to_restore);
    future = task.promise.get_future();
    queue_.emplace_back(std::move(task));
    // Hardware that was never released may be waiting for a preview trigger.
    preempt_preview();
  }
  queue_cv_.notify_one();
  return future.get();
}

HardwareState HardwareWorker::state() const noexcept {
  return state_.load(std::memory_order_acquire);
}

bool HardwareWorker::is_running() const noexcept {
  std::scoped_lock lock(queue_mutex_);
  return running_ && !stopping_;
}

bool HardwareWorker::is_released() const noexcept {
  std::scoped_lock lock(queue_mutex_);
  return released_;
}

std::size_t HardwareWorker::pending_queue_depth() const {
  std::scoped_lock lock(queue_mutex_);
  return queue_.size();
}

bool HardwareWorker::set_state_locked(HardwareState next_state) noexcept {
  const HardwareState prev = state_.load(std::memory_order_relaxed);
  if (prev == next_state) {
    return false;
  }
  state_.store(next_state, std::memory_order_release);
  return true;
}

void HardwareWorker::return_to_resting_state() {
  HardwareState next_state = HardwareState::Idle;
  bool state_changed = false;
  {
    std::scoped_lock lock(queue_mutex_);
    if (!released_ && !stopping_) {
      if (std::chrono::steady_clock::now() < previewing_until_) {
        next_state = HardwareState::Previewing;
      }
      state_changed = set_state_locked(next_state);
    }
  }
  if (state_changed) {
    notify_state_change(next_state);
  }
}

void HardwareWorker::notify_state_change(
    HardwareState next_state, std::optional<std::string> detail) const {
  if (config_.on_state_change) {
    config_.on_state_change(next_state, std::move(detail));
  }
}

void HardwareWorker::transition_state(HardwareState next_state,
                                      std::optional<std::string> detail) {
  bool state_changed = false;
  {
    std::scoped_lock lock(queue_mutex_);
    state_changed = set_state_locked(next_state);
  }
  if (state_changed) {
    notify_state_change(next_state, std::move(detail));
  }
}

void HardwareWorker::fail_pending_tasks(HardwareErrorCode code,
                                        std::string_view message) {
  std::deque<WorkerTask> remaining;
  {
    std::scoped_lock lock(queue_mutex_);
    remaining.swap(queue_);
  }
  for (auto& task : remaining) {
    std::visit([code, message](
                   auto& item) { fulfill_error(item.promise, code, message); },
               task);
  }
}

HardwareResult<WorkerStartResult> HardwareWorker::open_and_configure_driver(
    const AcquisitionConfig& config_to_apply) {
  auto open_res = driver_->open();
  if (!open_res.has_value()) {
    return std::unexpected(std::move(open_res.error()));
  }

  auto caps_res = driver_->query_capabilities();
  if (!caps_res.has_value()) {
    std::scoped_lock wd_lock(watchdog_mutex_);
    discard_close_result(driver_->close());
    return std::unexpected(std::move(caps_res.error()));
  }

  DeviceCapabilities caps = std::move(*caps_res);
  caps.auto_trigger_ms_max =
      std::min(caps.auto_trigger_ms_max, kMaxAutoTriggerMs);
  std::optional<HardwareError> profile_error;
  if (!caps.profile_matched && !config_.profiles_dir.empty()) {
    auto found =
        find_device_profile_for_variant(config_.profiles_dir, caps.variant);
    if (found.has_value()) {
      caps = intersect_capabilities(caps, *found);
    } else {
      profile_error = std::move(found.error());
    }
  }

  auto apply_validated =
      [&](const AcquisitionConfig& cfg) -> HardwareResult<AcquisitionConfig> {
    auto validated = validate_config_against_capabilities(cfg, caps);
    if (!validated.has_value()) {
      return std::unexpected(std::move(validated.error()));
    }
    return driver_->apply_config(*validated);
  };

  auto apply_res = apply_validated(config_to_apply);
  if (!apply_res.has_value()) {
    auto fallback = apply_validated(default_acquisition_config());
    if (!fallback.has_value()) {
      std::scoped_lock wd_lock(watchdog_mutex_);
      discard_close_result(driver_->close());
      return std::unexpected(std::move(apply_res.error()));
    }
    apply_res = std::move(fallback);
  }

  worker_capabilities_ = caps;
  worker_active_config_ = *apply_res;
  driver_config_is_temporary_ = false;

  return WorkerStartResult{
      .capabilities = std::move(caps),
      .active_config = std::move(*apply_res),
      .profile_load_error = std::move(profile_error),
  };
}

HardwareResult<void> HardwareWorker::configure_for_capture(
    const AcquisitionConfig* temporary) {
  if (temporary == nullptr && !driver_config_is_temporary_) {
    return {};
  }
  AcquisitionConfig next = worker_active_config_;
  if (temporary != nullptr) {
    auto validated =
        validate_config_against_capabilities(*temporary, worker_capabilities_);
    if (!validated.has_value()) {
      return std::unexpected(std::move(validated.error()));
    }
    next = std::move(*validated);
  }
  // Set first: a failed apply leaves the driver in an unknown state.
  driver_config_is_temporary_ = true;
  auto applied = driver_->apply_config(next);
  if (!applied.has_value()) {
    return std::unexpected(std::move(applied.error()));
  }
  driver_config_is_temporary_ = temporary != nullptr;
  return {};
}

HardwareResult<CapturedBlockMetadata> HardwareWorker::run_capture_with_watchdog(
    const CaptureBufferTarget& target, std::uint32_t timeout_ms,
    const std::stop_token& worker_stop_token,
    const PreviewCaptureTask* preview) {
  std::stop_source capture_stop;
  std::stop_callback worker_stop_cb(worker_stop_token, [this, &capture_stop]() {
    std::scoped_lock lock(watchdog_mutex_);
    if (active_capture_stop_ == &capture_stop) {
      capture_stop.request_stop();
      if (driver_) {
        driver_->abort_capture();
      }
    }
  });

  const auto start_time = config_.clock_now();
  const auto deadline = start_time + std::chrono::milliseconds(timeout_ms);
  const HardwareState active_state =
      preview != nullptr ? HardwareState::Previewing : HardwareState::Capturing;
  bool state_changed = false;
  {
    std::scoped_lock lock(queue_mutex_, watchdog_mutex_);
    preview_preempted_ = false;
    if (stopping_ || worker_stop_token.stop_requested() ||
        pending_release_requests_ > 0 || released_) {
      return std::unexpected(
          make_worker_error(HardwareErrorCode::CaptureAborted,
                            "Hardware capture aborted before arming"));
    }
    if (preview != nullptr && stream_ended_locked(preview->stream_id)) {
      return std::unexpected(make_worker_error(
          HardwareErrorCode::CaptureAborted, "The live view has ended"));
    }
    // The same for work that was queued before this preview could be stopped.
    preview_preempted_ =
        preview != nullptr &&
        std::ranges::any_of(queue_, [](const WorkerTask& task) {
          return std::holds_alternative<ApplyConfigTask>(task) ||
                 std::holds_alternative<BlockCaptureTask>(task) ||
                 std::holds_alternative<AcquireTask>(task);
        });
    if (preview_preempted_) {
      return std::unexpected(
          make_worker_error(HardwareErrorCode::CaptureAborted,
                            "Preview made way for queued work"));
    }
    watchdog_armed_ = true;
    watchdog_fired_ = false;
    active_capture_is_preview_ = preview != nullptr;
    active_preview_stream_ = preview != nullptr ? preview->stream_id : 0;
    watchdog_deadline_ = deadline;
    active_capture_stop_ = &capture_stop;
    state_changed = set_state_locked(active_state);
  }
  if (state_changed) {
    notify_state_change(active_state);
  }
  watchdog_cv_.notify_one();

  HardwareResult<CapturedBlockMetadata> result =
      capture_stop.stop_requested()
          ? HardwareResult<CapturedBlockMetadata>{std::unexpected(
                make_worker_error(HardwareErrorCode::CaptureAborted,
                                  "Hardware capture aborted before arming"))}
          : driver_->arm_and_capture_into(target, timeout_ms,
                                          capture_stop.get_token());

  bool fired = false;
  {
    std::scoped_lock lock(watchdog_mutex_);
    fired = watchdog_fired_;
    watchdog_armed_ = false;
    active_capture_is_preview_ = false;
    active_preview_stream_ = 0;
    active_capture_stop_ = nullptr;
  }
  watchdog_cv_.notify_all();

  if (fired && !result.has_value() &&
      result.error().code == HardwareErrorCode::CaptureAborted) {
    return std::unexpected(
        make_worker_error(HardwareErrorCode::CaptureTimeout,
                          "Hardware capture watchdog expired after " +
                              std::to_string(timeout_ms) + " ms"));
  }
  return result;
}

void HardwareWorker::handle_init_task(InitTask& task) {
  auto res = open_and_configure_driver(task.initial_config);
  if (!res.has_value()) {
    transition_state(HardwareState::Error, format_hardware_error(res.error()));
    task.promise.set_value(std::unexpected(std::move(res.error())));
    return;
  }
  worker_config_revision_ = 1;
  transition_state(HardwareState::Idle);
  task.promise.set_value(std::move(*res));
}

void HardwareWorker::handle_apply_config_task(ApplyConfigTask& task) {
  bool is_rel = false;
  bool is_aborting = false;
  {
    std::scoped_lock lock(queue_mutex_);
    is_rel = released_;
    is_aborting = stopping_ || pending_release_requests_ > 0;
  }
  if (is_rel) {
    fulfill_error(task.promise, HardwareErrorCode::HardwareReleased,
                  "Hardware is currently released");
    return;
  }
  if (is_aborting) {
    fulfill_error(task.promise, HardwareErrorCode::CaptureAborted,
                  "HardwareWorker is releasing or stopping");
    return;
  }
  if (task.not_after.has_value() &&
      std::chrono::steady_clock::now() >= *task.not_after) {
    fulfill_error(task.promise, HardwareErrorCode::QueueFull,
                  "Configuration change expired while hardware was busy");
    return;
  }

  auto validated =
      validate_config_against_capabilities(task.config, worker_capabilities_);
  if (!validated.has_value()) {
    task.promise.set_value(std::unexpected(std::move(validated.error())));
    return;
  }

  // Set first: a failed apply leaves the driver in an unknown state, so the
  // next capture restores the active config.
  driver_config_is_temporary_ = true;
  auto res = driver_->apply_config(*validated);
  if (!res.has_value()) {
    task.promise.set_value(std::unexpected(std::move(res.error())));
    return;
  }

  worker_active_config_ = *res;
  ++worker_config_revision_;
  driver_config_is_temporary_ = false;
  return_to_resting_state();
  task.promise.set_value(std::move(*res));
}

void HardwareWorker::handle_block_capture_task(
    BlockCaptureTask& task, const std::stop_token& stop_token) {
  bool is_rel = false;
  bool is_aborting = false;
  {
    std::scoped_lock lock(queue_mutex_);
    is_rel = released_;
    is_aborting = stopping_ || stop_token.stop_requested() ||
                  pending_release_requests_ > 0;
  }
  if (is_rel) {
    fulfill_error(task.promise, HardwareErrorCode::HardwareReleased,
                  "Hardware is currently released");
    return;
  }
  if (is_aborting) {
    fulfill_error(task.promise, HardwareErrorCode::CaptureAborted,
                  "Hardware capture aborted by pending release or stop");
    return;
  }
  // Checked again here: a change may have been applied while this waited.
  if (task.expected_config_revision.has_value() &&
      *task.expected_config_revision != worker_config_revision_) {
    fulfill_error(task.promise, HardwareErrorCode::ConfigRevisionMismatch,
                  "Expected config_revision " +
                      std::to_string(*task.expected_config_revision) +
                      " but active is " +
                      std::to_string(worker_config_revision_));
    return;
  }

  const auto configured = configure_for_capture(
      task.config_override.has_value() ? &*task.config_override : nullptr);
  if (!configured.has_value()) {
    task.promise.set_value(std::unexpected(configured.error()));
    return;
  }

  auto capture_res = run_capture_with_watchdog(task.target, task.timeout_ms,
                                               stop_token, /*preview=*/nullptr);

  return_to_resting_state();

  if (!capture_res.has_value()) {
    task.promise.set_value(std::unexpected(std::move(capture_res.error())));
    return;
  }

  capture_res->config_revision = worker_config_revision_;
  task.promise.set_value(*capture_res);
}

void HardwareWorker::handle_preview_capture_task(
    PreviewCaptureTask& task, const std::stop_token& stop_token) {
  bool is_rel = false;
  bool is_aborting = false;
  {
    std::scoped_lock lock(queue_mutex_);
    is_rel = released_;
    is_aborting = stopping_ || stop_token.stop_requested() ||
                  pending_release_requests_ > 0;
  }
  if (is_rel) {
    fulfill_error(task.promise, HardwareErrorCode::HardwareReleased,
                  "Hardware is currently released");
    return;
  }
  if (is_aborting) {
    fulfill_error(
        task.promise, HardwareErrorCode::CaptureAborted,
        "Hardware preview capture aborted by pending release or stop");
    return;
  }

  if (task.not_after.has_value() &&
      std::chrono::steady_clock::now() >= *task.not_after) {
    task.promise.set_value(std::unexpected(
        make_worker_error(HardwareErrorCode::CaptureAborted,
                          "Preview expired while hardware was busy")));
    return;
  }

  std::optional<AcquisitionConfig> preview_cfg;
  if (task.num_samples.has_value() &&
      *task.num_samples != worker_active_config_.num_samples) {
    preview_cfg = worker_active_config_;
    preview_cfg->num_samples = *task.num_samples;
  }
  const auto configured =
      configure_for_capture(preview_cfg.has_value() ? &*preview_cfg : nullptr);
  if (!configured.has_value()) {
    task.promise.set_value(std::unexpected(configured.error()));
    return;
  }

  // Added here, because only this thread knows the config of this preview.
  std::uint32_t wait_ms = task.timeout_ms;
  if (worker_active_config_.trigger.mode == TriggerMode::Auto) {
    wait_ms += worker_active_config_.trigger.auto_trigger_ms;
  }
  auto capture_res =
      run_capture_with_watchdog(task.target, wait_ms, stop_token, &task);
  {
    std::scoped_lock lock(queue_mutex_, watchdog_mutex_);
    // A preview that waits for its trigger, or made way for newer work, is
    // still running. One that was aborted or failed must not keep the state up.
    const bool running =
        !stream_ended_locked(task.stream_id) &&
        (capture_res.has_value() || preview_preempted_ ||
         capture_res.error().code == HardwareErrorCode::CaptureTimeout);
    previewing_stream_ = task.stream_id;
    previewing_until_ = running
                            ? std::chrono::steady_clock::now() + kPreviewLinger
                            : std::chrono::steady_clock::time_point{};
  }

  return_to_resting_state();

  if (!capture_res.has_value()) {
    task.promise.set_value(std::unexpected(std::move(capture_res.error())));
    return;
  }

  capture_res->config_revision = worker_config_revision_;
  task.promise.set_value(*capture_res);
}

void HardwareWorker::handle_release_task(ReleaseTask& task) {
  HardwareResult<void> close_res;
  {
    std::scoped_lock wd_lock(watchdog_mutex_);
    if (driver_->is_open()) {
      close_res = driver_->close();
    }
  }
  if (!close_res.has_value()) {
    {
      std::scoped_lock lock(queue_mutex_);
      if (pending_release_requests_ > 0) {
        --pending_release_requests_;
      }
    }
    task.promise.set_value(std::unexpected(std::move(close_res.error())));
    return;
  }

  bool state_changed = false;
  {
    std::scoped_lock lock(queue_mutex_);
    if (pending_release_requests_ > 0) {
      --pending_release_requests_;
    }
    released_ = true;
    previewing_until_ = {};
    state_changed = set_state_locked(HardwareState::Released);
  }
  if (state_changed) {
    notify_state_change(HardwareState::Released, "hardware released");
  }
  task.promise.set_value({});
}

void HardwareWorker::handle_acquire_task(AcquireTask& task) {
  bool already_acquired = false;
  {
    std::scoped_lock lock(queue_mutex_);
    already_acquired = !released_ && driver_->is_open();
  }
  if (already_acquired) {
    task.promise.set_value(WorkerAcquireResult{
        .capabilities = worker_capabilities_,
        .active_config = worker_active_config_,
        .profile_load_error = std::nullopt,
    });
    return;
  }

  auto open_res = open_and_configure_driver(task.config_to_restore);
  if (!open_res.has_value()) {
    task.promise.set_value(std::unexpected(std::move(open_res.error())));
    return;
  }

  bool state_changed = false;
  {
    std::scoped_lock lock(queue_mutex_);
    released_ = false;
    state_changed = set_state_locked(HardwareState::Idle);
  }
  if (state_changed) {
    notify_state_change(HardwareState::Idle, "hardware acquired");
  }
  task.promise.set_value(WorkerAcquireResult{
      .capabilities = std::move(open_res->capabilities),
      .active_config = std::move(open_res->active_config),
      .profile_load_error = std::move(open_res->profile_load_error),
  });
}

void HardwareWorker::handle_task(WorkerTask& task,
                                 const std::stop_token& stop_token) {
  std::visit(
      [this, &stop_token](auto& item) {
        using T = std::decay_t<decltype(item)>;
        if constexpr (std::is_same_v<T, InitTask>) {
          handle_init_task(item);
        } else if constexpr (std::is_same_v<T, ApplyConfigTask>) {
          handle_apply_config_task(item);
        } else if constexpr (std::is_same_v<T, BlockCaptureTask>) {
          handle_block_capture_task(item, stop_token);
        } else if constexpr (std::is_same_v<T, PreviewCaptureTask>) {
          handle_preview_capture_task(item, stop_token);
        } else if constexpr (std::is_same_v<T, ReleaseTask>) {
          handle_release_task(item);
        } else if constexpr (std::is_same_v<T, AcquireTask>) {
          handle_acquire_task(item);
        }
      },
      task);
}

std::optional<HardwareWorker::WorkerTask> HardwareWorker::wait_for_next_task(
    const std::stop_token& stop_token) {
  bool preview_ended = false;
  std::optional<WorkerTask> next;
  {
    std::unique_lock lock(queue_mutex_);
    const auto has_work = [this]() { return !queue_.empty() || stopping_; };
    if (state_.load(std::memory_order_relaxed) == HardwareState::Previewing) {
      // Woken early when the live view ends, which clears previewing_until_.
      const auto until = previewing_until_;
      queue_cv_.wait_until(lock, stop_token, until, [&]() {
        return has_work() || previewing_until_ != until;
      });
      if (!has_work() && !stop_token.stop_requested() &&
          std::chrono::steady_clock::now() >= previewing_until_) {
        preview_ended = set_state_locked(HardwareState::Idle);
      }
    } else {
      queue_cv_.wait(lock, stop_token, has_work);
    }
    if (!stop_token.stop_requested() && !stopping_ && !queue_.empty()) {
      next.emplace(std::move(queue_.front()));
      queue_.pop_front();
    }
  }
  if (preview_ended) {
    notify_state_change(HardwareState::Idle);
  }
  return next;
}

void HardwareWorker::worker_loop(const std::stop_token& stop_token) {
  while (!stop_token.stop_requested()) {
    auto next_task = wait_for_next_task(stop_token);
    if (next_task.has_value()) {
      handle_task(*next_task, stop_token);
    } else {
      std::scoped_lock lock(queue_mutex_);
      if (stopping_) {
        break;
      }
    }
  }

  // Close driver strictly on the single-owner worker thread before exit,
  // serialized under watchdog_mutex_ against any concurrent abort_capture().
  {
    std::scoped_lock wd_lock(watchdog_mutex_);
    if (driver_ && driver_->is_open()) {
      discard_close_result(driver_->close());
    }
  }
  fail_pending_tasks(HardwareErrorCode::CaptureAborted,
                     "HardwareWorker shut down before task could execute");
}

void HardwareWorker::watchdog_loop(const std::stop_token& stop_token) {
  const auto poll_step =
      custom_clock_provided_ ? kCustomClockPollStep : kSteadyClockPollStep;
  const auto idle_tick =
      custom_clock_provided_ ? kCustomClockIdleTick : kSteadyClockIdleTick;

  while (!stop_token.stop_requested()) {
    {
      std::unique_lock lock(watchdog_mutex_);
      if (!watchdog_armed_) {
        watchdog_cv_.wait_for(lock, stop_token, idle_tick,
                              [this]() { return watchdog_armed_; });
        if (stop_token.stop_requested()) {
          break;
        }
      }

      if (watchdog_armed_) {
        const auto now = config_.clock_now();
        if (now >= watchdog_deadline_) {
          watchdog_fired_ = true;
          watchdog_armed_ = false;
          abort_active_capture_locked();
        } else {
          const auto remaining =
              std::chrono::duration_cast<std::chrono::milliseconds>(
                  watchdog_deadline_ - now);
          const auto sleep_dur = std::max(std::chrono::milliseconds{1},
                                          std::min(remaining, poll_step));
          watchdog_cv_.wait_for(lock, stop_token, sleep_dur,
                                [this]() { return !watchdog_armed_; });
        }
      }
    }

    if (!stop_token.stop_requested() && config_.on_tick) {
      config_.on_tick();
    }
  }
}

}  // namespace ws::systems::hardware::detail
