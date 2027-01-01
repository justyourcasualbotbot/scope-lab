#ifndef SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_CONNECTION_REGISTRY_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_CONNECTION_REGISTRY_H_

// What one listener shares with its connections.

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

#include "details/systems/transport/connection_limits.h"
#include "details/systems/transport/dispatch_worker_pool.h"
#include "details/systems/transport/refused_request_log.h"

namespace ws::details::transport {

class IHttpConnection {
 public:
  virtual ~IHttpConnection() = default;
  virtual void force_close() = 0;
};

// The live connections of one listener, so that stop() can reach them.
class ConnectionRegistry {
 public:
  void open() {
    std::scoped_lock lk(mutex_);
    closed_ = false;
  }

  [[nodiscard]] bool add(const IHttpConnection* key,
                         std::weak_ptr<IHttpConnection> conn) {
    std::scoped_lock lk(mutex_);
    if (closed_) {
      return false;
    }
    conns_[key] = std::move(conn);
    return true;
  }

  void remove(const IHttpConnection* key) {
    std::scoped_lock lk(mutex_);
    conns_.erase(key);
  }

  // Takes a connection out and runs `adopt` for its new owner in the same step,
  // so close() cannot fall between. False once closed.
  template <typename AdoptFn>
  [[nodiscard]] bool hand_over(const IHttpConnection* key,
                               const AdoptFn& adopt) {
    std::scoped_lock lk(mutex_);
    conns_.erase(key);
    if (closed_) {
      return false;
    }
    adopt();
    return true;
  }

  // Refuses new connections and returns the live ones.
  [[nodiscard]] std::vector<std::shared_ptr<IHttpConnection>> close() {
    std::scoped_lock lk(mutex_);
    closed_ = true;
    std::vector<std::shared_ptr<IHttpConnection>> live;
    live.reserve(conns_.size());
    for (const auto& [key, weak] : conns_) {
      if (auto conn = weak.lock()) {
        live.push_back(std::move(conn));
      }
    }
    return live;
  }

 private:
  std::mutex mutex_;
  bool closed_ = false;
  std::unordered_map<const IHttpConnection*, std::weak_ptr<IHttpConnection>>
      conns_;
};

// What the connections of one listener share.
struct ListenerState {
  DispatchWorkerPool dispatch_pool;
  ConnectionRegistry connections;
  std::atomic<bool> stopping{false};
  std::atomic<std::uint64_t> max_request_body_bytes{1048576U};
  std::atomic<std::uint64_t> total_requests{0U};
  std::chrono::milliseconds header_timeout{kRequestHeaderTimeout};
  // One log for all listeners of a daemon, so that its limit holds for all.
  std::shared_ptr<RefusedRequestLog> refused_requests =
      std::make_shared<RefusedRequestLog>();
};

}  // namespace ws::details::transport

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_CONNECTION_REGISTRY_H_
