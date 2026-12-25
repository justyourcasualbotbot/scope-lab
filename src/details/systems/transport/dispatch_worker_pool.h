#ifndef SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_DISPATCH_WORKER_POOL_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_DISPATCH_WORKER_POOL_H_

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace ws::details::transport {

// Bounded thread pool used by BeastServer and UdsServer to execute blocking
// ApiDispatcher::dispatch(), static file reads, and /raw stream chunk reads
// off Boost.Asio io_context threads. Rejects excess work when saturated and
// drops unstarted queued tasks on stop() so shutdown never deadlocks.
class DispatchWorkerPool {
 public:
  DispatchWorkerPool() = default;
  ~DispatchWorkerPool();

  DispatchWorkerPool(const DispatchWorkerPool&) = delete;
  DispatchWorkerPool& operator=(const DispatchWorkerPool&) = delete;
  DispatchWorkerPool(DispatchWorkerPool&&) = delete;
  DispatchWorkerPool& operator=(DispatchWorkerPool&&) = delete;

  void start(std::size_t worker_count, std::size_t max_queue_depth);
  void stop();

  // Enqueues a task if the pool is running and not stopping. When
  // allow_over_capacity is false (default for newly arriving HTTP requests),
  // returns false when the pending queue has reached max_queue_depth.
  // When allow_over_capacity is true (used for already-admitted /raw stream
  // chunk continuations), enqueues unless stopping.
  [[nodiscard]] bool try_post(std::move_only_function<void()> task,
                              bool allow_over_capacity = false);

  [[nodiscard]] bool is_running() const noexcept;

 private:
  void worker_loop();

  mutable std::mutex mutex_;
  std::condition_variable cv_;
  std::deque<std::move_only_function<void()>> queue_;
  std::vector<std::thread> workers_;
  std::size_t max_queue_depth_ = 64U;
  bool stopping_ = false;
  std::atomic<bool> running_{false};
};

}  // namespace ws::details::transport

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_DISPATCH_WORKER_POOL_H_
