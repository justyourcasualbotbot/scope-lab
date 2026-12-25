#include "details/systems/transport/dispatch_worker_pool.h"

#include <algorithm>
#include <cstddef>
#include <deque>
#include <exception>
#include <functional>
#include <iostream>
#include <mutex>
#include <thread>
#include <utility>

namespace ws::details::transport {

DispatchWorkerPool::~DispatchWorkerPool() {
  try {
    stop();
  } catch (...) {
    return;
  }
}

void DispatchWorkerPool::start(std::size_t worker_count,
                               std::size_t max_queue_depth) {
  const std::size_t safe_workers = std::max<std::size_t>(1U, worker_count);
  const std::size_t safe_depth = std::max<std::size_t>(1U, max_queue_depth);

  std::scoped_lock lk(mutex_);
  if (running_.load(std::memory_order_acquire)) {
    return;
  }
  queue_.clear();
  workers_.clear();
  max_queue_depth_ = safe_depth;
  stopping_ = false;
  running_.store(true, std::memory_order_release);
  workers_.reserve(safe_workers);
  for (std::size_t i = 0; i < safe_workers; ++i) {
    workers_.emplace_back([this]() { worker_loop(); });
  }
}

void DispatchWorkerPool::stop() {
  std::deque<std::move_only_function<void()>> dropped;
  std::vector<std::thread> to_join;
  {
    std::scoped_lock lk(mutex_);
    if (!running_.load(std::memory_order_acquire) && workers_.empty()) {
      stopping_ = true;
      queue_.swap(dropped);
      return;
    }
    stopping_ = true;
    running_.store(false, std::memory_order_release);
    queue_.swap(dropped);
    to_join.swap(workers_);
  }
  cv_.notify_all();
  dropped.clear();
  for (auto& t : to_join) {
    if (t.joinable()) {
      t.join();
    }
  }
}

bool DispatchWorkerPool::try_post(std::move_only_function<void()> task,
                                  bool allow_over_capacity) {
  if (!task) {
    return false;
  }
  {
    std::scoped_lock lk(mutex_);
    if (stopping_ || !running_.load(std::memory_order_acquire)) {
      return false;
    }
    if (!allow_over_capacity && queue_.size() >= max_queue_depth_) {
      return false;
    }
    queue_.push_back(std::move(task));
  }
  cv_.notify_one();
  return true;
}

bool DispatchWorkerPool::is_running() const noexcept {
  return running_.load(std::memory_order_acquire);
}

void DispatchWorkerPool::worker_loop() {
  while (true) {
    std::move_only_function<void()> task;
    {
      std::unique_lock lk(mutex_);
      cv_.wait(lk, [this]() { return stopping_ || !queue_.empty(); });
      if (stopping_) {
        break;
      }
      task = std::move(queue_.front());
      queue_.pop_front();
    }
    if (task) {
      try {
        task();
      } catch (const std::exception& ex) {
        std::cerr << "[transport] dispatch worker caught exception: "
                  << ex.what() << '\n';
      } catch (...) {
        std::cerr << "[transport] dispatch worker caught unknown exception\n";
      }
    }
  }
}

}  // namespace ws::details::transport
