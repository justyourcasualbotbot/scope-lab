#ifndef SCOPE_LAB_DETAILS_SYSTEMS_ACQUISITION_REQUEST_ID_CACHE_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_ACQUISITION_REQUEST_ID_CACHE_H_

#include <systems/acquisition/acquisition_system.h>
#include <systems/acquisition/acquisition_types.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <future>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace ws::systems::acquisition::detail {

struct RequestIdCacheConfig {
  std::size_t max_entries = 64;
  std::uint32_t ttl_s = 300;
  // Optional monotonic clock provider for deterministic TTL expiry tests.
  // Defaults to std::chrono::steady_clock::now when empty.
  ClockNowFn clock_now;
};

// Thread-safe bounded LRU + TTL cache for RequestCapture request_id
// idempotency, with concurrent in-flight deduplication.
//
// Invariants:
// - Completed entries return a copy with deduplicated = true while within TTL.
// - Concurrent callers sharing an in-flight request_id attach to a
// shared_future
//   that resolves to the same CaptureSummary (with deduplicated = true) or the
//   same AcquisitionError.
// - Failed captures are NEVER cached as completed entries; their error is
//   delivered to any attached in-flight waiters and the slot is removed so
//   subsequent retries execute freshly.
// - Active in-flight entries are never evicted by completed-entry LRU pressure.
// - OwnerStarted carries a move-only RAII OwnerGuard so exceptions or early
//   returns never leave attached waiters deadlocked.
class RequestIdCache final {
 private:
  struct TransparentStringHash {
    using is_transparent = void;

    [[nodiscard]] std::size_t operator()(std::string_view sv) const noexcept {
      return std::hash<std::string_view>{}(sv);
    }

    [[nodiscard]] std::size_t operator()(const std::string& s) const noexcept {
      return std::hash<std::string_view>{}(s);
    }
  };

  struct CompletedEntry {
    std::string request_id;
    CaptureSummary summary;
    std::chrono::steady_clock::time_point completed_at;
  };

  struct InFlightEntry {
    std::uint64_t generation = 0;
    std::promise<AcquisitionResult<CaptureSummary>> promise;
    std::shared_future<AcquisitionResult<CaptureSummary>> future;
  };

  struct State {
    mutable std::mutex mutex;
    std::size_t max_entries = 64;
    std::uint32_t ttl_s = 300;
    ClockNowFn clock_now;
    std::uint64_t next_generation = 1;

    // Front = most recently used, back = least recently used.
    std::list<CompletedEntry> lru_list;
    std::unordered_map<std::string, std::list<CompletedEntry>::iterator,
                       TransparentStringHash, std::equal_to<>>
        completed_index;

    std::unordered_map<std::string, InFlightEntry, TransparentStringHash,
                       std::equal_to<>>
        in_flight;

    [[nodiscard]] std::chrono::steady_clock::time_point now_locked() const {
      if (clock_now) {
        return clock_now();
      }
      return std::chrono::steady_clock::now();
    }

    [[nodiscard]] bool is_expired_locked(
        std::chrono::steady_clock::time_point completed_at,
        std::chrono::steady_clock::time_point now) const noexcept {
      const auto ttl = std::chrono::seconds(ttl_s);
      if (now < completed_at) {
        return false;
      }
      return (now - completed_at) >= ttl;
    }

    void evict_expired_locked(std::chrono::steady_clock::time_point now) {
      for (auto it = lru_list.begin(); it != lru_list.end();) {
        if (is_expired_locked(it->completed_at, now)) {
          completed_index.erase(it->request_id);
          it = lru_list.erase(it);
        } else {
          ++it;
        }
      }
    }

    void complete_success(std::string_view request_id,
                          const CaptureSummary& summary,
                          std::uint64_t expected_generation = 0) {
      std::optional<std::promise<AcquisitionResult<CaptureSummary>>> promise;
      CaptureSummary dedup_copy = summary;
      dedup_copy.deduplicated = true;

      {
        std::scoped_lock lock(mutex);
        const auto now = now_locked();
        evict_expired_locked(now);

        if (auto inflight_it = in_flight.find(request_id);
            inflight_it != in_flight.end()) {
          if (expected_generation != 0U &&
              inflight_it->second.generation != expected_generation) {
            return;
          }
          promise.emplace(std::move(inflight_it->second.promise));
          in_flight.erase(inflight_it);
        } else if (expected_generation != 0U) {
          return;
        }

        if (auto comp_it = completed_index.find(request_id);
            comp_it != completed_index.end()) {
          lru_list.erase(comp_it->second);
          completed_index.erase(comp_it);
        }

        std::string key(request_id);
        lru_list.push_front(CompletedEntry{
            .request_id = key,
            .summary = dedup_copy,
            .completed_at = now,
        });
        completed_index.emplace(std::move(key), lru_list.begin());

        while (lru_list.size() > max_entries) {
          completed_index.erase(lru_list.back().request_id);
          lru_list.pop_back();
        }
      }

      if (promise.has_value()) {
        promise->set_value(
            AcquisitionResult<CaptureSummary>(std::move(dedup_copy)));
      }
    }

    void complete_failure(std::string_view request_id,
                          const AcquisitionError& error,
                          std::uint64_t expected_generation = 0) {
      std::optional<std::promise<AcquisitionResult<CaptureSummary>>> promise;

      {
        std::scoped_lock lock(mutex);
        auto inflight_it = in_flight.find(request_id);
        if (inflight_it == in_flight.end()) {
          return;
        }
        if (expected_generation != 0U &&
            inflight_it->second.generation != expected_generation) {
          return;
        }
        promise.emplace(std::move(inflight_it->second.promise));
        in_flight.erase(inflight_it);
      }

      if (promise.has_value()) {
        promise->set_value(std::unexpected(error));
      }
    }

    void cancel_all(const AcquisitionError& error) {
      std::vector<std::promise<AcquisitionResult<CaptureSummary>>> promises;
      {
        std::scoped_lock lock(mutex);
        promises.reserve(in_flight.size());
        for (auto& [key, entry] : in_flight) {
          promises.push_back(std::move(entry.promise));
        }
        in_flight.clear();
      }

      for (auto& promise : promises) {
        promise.set_value(std::unexpected(error));
      }
    }
  };

 public:
  // Move-only RAII guard held by the OwnerStarted caller. If destroyed without
  // completing (e.g., via exception or early return), it automatically fails
  // the in-flight entry so attached waiters are never left hung.
  class OwnerGuard final {
   public:
    OwnerGuard() noexcept = default;

    OwnerGuard(std::weak_ptr<State> state, std::string request_id,
               std::uint64_t generation) noexcept
        : state_(std::move(state)),
          request_id_(std::move(request_id)),
          generation_(generation),
          active_(generation != 0U) {}

    OwnerGuard(const OwnerGuard&) = delete;
    OwnerGuard& operator=(const OwnerGuard&) = delete;

    OwnerGuard(OwnerGuard&& other) noexcept
        : state_(std::move(other.state_)),
          request_id_(std::move(other.request_id_)),
          generation_(std::exchange(other.generation_, 0U)),
          active_(std::exchange(other.active_, false)) {}

    OwnerGuard& operator=(OwnerGuard&& other) noexcept {
      if (this == &other) {
        return *this;
      }
      abandon_if_active();
      state_ = std::move(other.state_);
      request_id_ = std::move(other.request_id_);
      generation_ = std::exchange(other.generation_, 0U);
      active_ = std::exchange(other.active_, false);
      return *this;
    }

    ~OwnerGuard() { abandon_if_active(); }

    void complete_success(const CaptureSummary& summary) {
      if (!active_) {
        return;
      }
      active_ = false;
      if (auto state = state_.lock()) {
        state->complete_success(request_id_, summary, generation_);
      }
    }

    void complete_failure(const AcquisitionError& error) {
      if (!active_) {
        return;
      }
      active_ = false;
      if (auto state = state_.lock()) {
        state->complete_failure(request_id_, error, generation_);
      }
    }

    void dismiss() noexcept { active_ = false; }

    [[nodiscard]] bool active() const noexcept { return active_; }
    [[nodiscard]] std::string_view request_id() const noexcept {
      return request_id_;
    }

   private:
    void abandon_if_active() noexcept {
      if (!active_) {
        return;
      }
      active_ = false;
      try {
        if (auto state = state_.lock()) {
          state->complete_failure(
              request_id_,
              ws::make_error(AcquisitionErrorCode::CaptureNotFound,
                             std::string("In-flight capture owner abandoned "
                                         "request before completion"),
                             std::string("acquisition")),
              generation_);
        }
      } catch (...) {  // NOLINT(bugprone-empty-catch)
        // Destructor path must never throw.
      }
    }

    std::weak_ptr<State> state_;
    std::string request_id_;
    std::uint64_t generation_ = 0;
    bool active_ = false;
  };

  struct CachedHit {
    CaptureSummary summary;
  };

  struct AttachInFlight {
    std::shared_future<AcquisitionResult<CaptureSummary>> future;
  };

  struct OwnerStarted {
    std::string request_id;
    OwnerGuard guard;
  };

  using BeginResult = std::variant<CachedHit, AttachInFlight, OwnerStarted>;

  explicit RequestIdCache(RequestIdCacheConfig config = {})
      : state_(std::make_shared<State>()) {
    state_->max_entries = std::max<std::size_t>(1U, config.max_entries);
    state_->ttl_s = config.ttl_s;
    state_->clock_now = std::move(config.clock_now);
  }

  ~RequestIdCache() {
    if (state_ != nullptr) {
      state_->cancel_all(ws::make_error(
          AcquisitionErrorCode::CaptureNotFound,
          std::string("RequestIdCache destroyed while request was in flight"),
          std::string("acquisition")));
    }
  }

  RequestIdCache(const RequestIdCache&) = delete;
  RequestIdCache& operator=(const RequestIdCache&) = delete;
  RequestIdCache(RequestIdCache&&) = delete;
  RequestIdCache& operator=(RequestIdCache&&) = delete;

  // Looks up request_id in the completed LRU+TTL cache or active in-flight
  // table. If absent (or expired), registers the caller as the owner of a new
  // in-flight execution and returns OwnerStarted with an RAII OwnerGuard.
  [[nodiscard]] BeginResult begin_or_attach(std::string_view request_id) {
    std::scoped_lock lock(state_->mutex);
    const auto now = state_->now_locked();
    state_->evict_expired_locked(now);

    if (auto comp_it = state_->completed_index.find(request_id);
        comp_it != state_->completed_index.end()) {
      state_->lru_list.splice(state_->lru_list.begin(), state_->lru_list,
                              comp_it->second);
      CaptureSummary copy = comp_it->second->summary;
      copy.deduplicated = true;
      return CachedHit{.summary = std::move(copy)};
    }

    if (auto inflight_it = state_->in_flight.find(request_id);
        inflight_it != state_->in_flight.end()) {
      return AttachInFlight{.future = inflight_it->second.future};
    }

    InFlightEntry entry;
    entry.generation = state_->next_generation++;
    entry.future = entry.promise.get_future().share();

    std::string key(request_id);
    const std::uint64_t generation = entry.generation;
    state_->in_flight.emplace(key, std::move(entry));

    return OwnerStarted{
        .request_id = key,
        .guard = OwnerGuard(state_, std::move(key), generation),
    };
  }

  // Marks an in-flight request_id as succeeded, caches the summary with
  // deduplicated = true (subject to max_entries LRU eviction), and resolves
  // any attached waiters with the deduplicated CaptureSummary.
  void complete_success(std::string_view request_id,
                        const CaptureSummary& summary) {
    state_->complete_success(request_id, summary);
  }

  // Marks an in-flight request_id as failed, delivering the error to any
  // attached waiters and removing the entry WITHOUT caching the failure.
  void complete_failure(std::string_view request_id,
                        const AcquisitionError& error) {
    state_->complete_failure(request_id, error);
  }

  // Fails and removes all active in-flight entries so shutdown never deadlocks
  // attached waiters.
  void cancel_all(const AcquisitionError& error) { state_->cancel_all(error); }

  // Hot-updates TTL for completed entries (takes effect immediately on next
  // lookup/eviction).
  void set_ttl_s(std::uint32_t ttl_s) {
    std::scoped_lock lock(state_->mutex);
    state_->ttl_s = ttl_s;
  }

  [[nodiscard]] std::uint32_t ttl_s() const {
    std::scoped_lock lock(state_->mutex);
    return state_->ttl_s;
  }

  [[nodiscard]] std::size_t max_entries() const noexcept {
    return state_->max_entries;
  }

  [[nodiscard]] std::size_t completed_count() const {
    std::scoped_lock lock(state_->mutex);
    state_->evict_expired_locked(state_->now_locked());
    return state_->lru_list.size();
  }

  [[nodiscard]] std::size_t in_flight_count() const {
    std::scoped_lock lock(state_->mutex);
    return state_->in_flight.size();
  }

  void clear_completed() {
    std::scoped_lock lock(state_->mutex);
    state_->lru_list.clear();
    state_->completed_index.clear();
  }

 private:
  std::shared_ptr<State> state_;
};

}  // namespace ws::systems::acquisition::detail

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_ACQUISITION_REQUEST_ID_CACHE_H_
