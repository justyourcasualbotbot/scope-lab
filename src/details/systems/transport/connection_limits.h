#ifndef SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_CONNECTION_LIMITS_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_CONNECTION_LIMITS_H_

// How many clients may be connected, so that idle ones cannot use up the file
// descriptors, and what an admin is told about those turned away.

#include <algorithm>
#include <boost/asio/ip/address.hpp>
#include <chrono>
#include <cstddef>
#include <expected>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ws::details::transport {

inline constexpr std::size_t kMaxTcpConnections = 512U;  // HTTP and WebSocket
inline constexpr std::size_t kMaxTcpConnectionsPerAddress = 64U;
inline constexpr std::size_t kMaxUdsConnections = 128U;
// Of the TCP total, kept for peers that are not counted by address.
inline constexpr std::size_t kReservedLoopbackConnections = 64U;
// From accepting a connection to the end of its first request header.
inline constexpr std::chrono::seconds kRequestHeaderTimeout{10};
inline constexpr std::chrono::seconds kRefusalReportInterval{60};

// The defaults are what runs; tests pass smaller ones.
struct ConnectionLimits {
  std::size_t total = kMaxTcpConnections;
  std::size_t per_address = kMaxTcpConnectionsPerAddress;
  // Every client of an SSH tunnel arrives from loopback.
  bool exempt_loopback = true;
  std::chrono::milliseconds header_timeout = kRequestHeaderTimeout;
  std::size_t reserved = kReservedLoopbackConnections;
  std::chrono::milliseconds report_interval = kRefusalReportInterval;
};

// What a peer's connections are counted under. Empty: not limited by address.
[[nodiscard]] inline std::string peer_limit_key(boost::asio::ip::address peer,
                                                bool exempt_loopback) {
  namespace ip = boost::asio::ip;
  if (peer.is_v6() && peer.to_v6().is_v4_mapped()) {
    peer = ip::make_address_v4(ip::v4_mapped, peer.to_v6());
  }
  if (exempt_loopback && peer.is_loopback()) {
    return {};
  }
  return peer.to_string();
}

// A taken place. Dropping the last copy frees it, whichever way a connection
// ends.
using ConnectionSlot = std::shared_ptr<const void>;

class ConnectionLimiter {
 public:
  // Peers counted by address leave `reserved` places to the others.
  ConnectionLimiter(std::size_t total, std::size_t per_address,
                    std::size_t reserved = 0U)
      : total_(total),
        per_address_(per_address),
        counted_total_(total - std::min(reserved, total)) {}

  // The error says which limit is reached. An empty `address` is not counted
  // by address.
  [[nodiscard]] std::expected<ConnectionSlot, std::string_view> acquire(
      std::string address) {
    constexpr std::string_view kFull = "too many connections";
    std::scoped_lock lk(state_->mutex);
    if (state_->open >= total_) {
      return std::unexpected(kFull);
    }
    std::size_t* from_address = nullptr;
    if (!address.empty()) {
      const auto it = state_->by_address.find(address);
      if (it != state_->by_address.end() && it->second >= per_address_) {
        return std::unexpected("too many connections from this address");
      }
      if (state_->counted >= counted_total_) {
        return std::unexpected(kFull);
      }
      from_address = &state_->by_address[address];
    }
    auto place = std::make_shared<Place>(state_, std::move(address));
    ++state_->open;
    if (from_address != nullptr) {
      ++state_->counted;
      ++*from_address;
    }
    return place;
  }

  [[nodiscard]] std::size_t open() const {
    std::scoped_lock lk(state_->mutex);
    return state_->open;
  }

 private:
  struct State {
    std::mutex mutex;
    std::size_t open = 0U;
    std::size_t counted = 0U;  // Those that have an address to count under.
    std::unordered_map<std::string, std::size_t> by_address;
  };

  // Shares the counts, as a connection may outlive the limiter.
  struct Place {
    Place(std::shared_ptr<State> counts, std::string peer)
        : state(std::move(counts)), address(std::move(peer)) {}
    ~Place() {
      std::scoped_lock lk(state->mutex);
      --state->open;
      const auto it = state->by_address.find(address);
      if (it == state->by_address.end()) {
        return;
      }
      --state->counted;
      if (--it->second == 0U) {
        state->by_address.erase(it);
      }
    }
    Place(const Place&) = delete;
    Place& operator=(const Place&) = delete;
    Place(Place&&) = delete;
    Place& operator=(Place&&) = delete;

    std::shared_ptr<State> state;
    std::string address;
  };

  std::size_t total_;
  std::size_t per_address_;
  std::size_t counted_total_;
  std::shared_ptr<State> state_ = std::make_shared<State>();
};

// A refused peer only sees the connection close, so the admin is told. Anyone
// on the network can cause this, so each peer and reason is written once a
// minute, with the number held back in between. Not thread-safe; the accept
// loop is its only caller.
class RefusalLog {
 public:
  using Clock = std::chrono::steady_clock;
  static constexpr std::size_t kPeers = 16U;  // Told apart at one time.

  explicit RefusalLog(
      std::chrono::milliseconds interval = kRefusalReportInterval)
      : interval_(interval) {}

  [[nodiscard]] std::chrono::milliseconds interval() const noexcept {
    return interval_;
  }

  void refused(std::string_view peer, std::string_view reason,
               Clock::time_point now = Clock::now()) {
    report_held(now);
    for (auto& seen : seen_) {
      if (seen.peer == peer && seen.reason == reason) {
        ++seen.held;
        return;
      }
    }
    if (seen_.size() < kPeers) {
      std::cerr << "[transport] closed a new connection from " << peer << ": "
                << reason << '\n';
      seen_.push_back({std::string(peer), std::string(reason), now, 0U});
      return;
    }
    if (others_ == 0U) {
      others_since_ = now;
    }
    ++others_;
  }

  // Writes the counts whose minute is over and forgets quiet peers.
  void report_held(Clock::time_point now) {
    for (auto it = seen_.begin(); it != seen_.end();) {
      if (now - it->written < interval_) {
        ++it;
      } else if (it->held == 0U) {
        it = seen_.erase(it);
      } else {
        write_held(*it);
        it->written = now;
        ++it;
      }
    }
    if (others_ > 0U && now - others_since_ >= interval_) {
      write_others();
    }
  }

  // Writes everything still held back, for the end of the listener.
  void report_all() {
    for (auto& seen : seen_) {
      if (seen.held > 0U) {
        write_held(seen);
      }
    }
    seen_.clear();
    if (others_ > 0U) {
      write_others();
    }
  }

 private:
  struct Seen {
    std::string peer;
    std::string reason;
    Clock::time_point written;
    std::size_t held = 0U;
  };

  static void write_held(Seen& seen) {
    std::cerr << "[transport] closed " << seen.held << " more from "
              << seen.peer << ": " << seen.reason << '\n';
    seen.held = 0U;
  }

  void write_others() {
    std::cerr << "[transport] closed " << others_
              << " more from other addresses\n";
    others_ = 0U;
  }

  std::chrono::milliseconds interval_;
  std::vector<Seen> seen_;
  std::size_t others_ = 0U;
  Clock::time_point others_since_;
};

}  // namespace ws::details::transport

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_CONNECTION_LIMITS_H_
