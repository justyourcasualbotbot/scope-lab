#ifndef SCOPE_LAB_TESTS_SUPPORT_WS_FLOW_FIXTURE_H_
#define SCOPE_LAB_TESTS_SUPPORT_WS_FLOW_FIXTURE_H_

// One WsSession over real sockets, a relay that behaves like a slow tunnel, and
// a client that answers pings only when told to.

#include <poll.h>
#include <sys/socket.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/read.hpp>
#include <boost/asio/strand.hpp>
#include <boost/asio/write.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "details/systems/transport/ws_session.h"

namespace scope_lab::test_support {

namespace asio = boost::asio;
namespace beast = boost::beast;
namespace http = beast::http;
namespace dtx = ws::details::transport;
using tcp = asio::ip::tcp;
using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

[[nodiscard]] inline tcp::endpoint any_loopback_port() {
  return {asio::ip::address_v4::loopback(), 0};
}

// Accepts one client and serves it with a plain WsSession on two threads.
class SessionHost {
 public:
  explicit SessionHost(std::uint32_t heartbeat_interval_s = 15,
                       std::uint32_t heartbeat_timeout_s = 30)
      : interval_s_(heartbeat_interval_s), timeout_s_(heartbeat_timeout_s) {
    for (int i = 0; i < 2; ++i) {
      threads_.emplace_back([this] { ioc_.run(); });
    }
  }

  ~SessionHost() {
    if (session_ != nullptr) {
      session_->close("test_done");
    }
    work_.reset();
    threads_.clear();
  }

  SessionHost(const SessionHost&) = delete;
  SessionHost& operator=(const SessionHost&) = delete;

  [[nodiscard]] tcp::endpoint endpoint() const {
    return acceptor_.local_endpoint();
  }

  // Blocks until the client that is connecting has sent its upgrade request.
  void accept() {
    beast::tcp_stream stream(asio::make_strand(ioc_));
    acceptor_.accept(stream.socket());
    stream.socket().set_option(tcp::no_delay(true));
    beast::flat_buffer buffer;
    http::request<http::string_body> req;
    http::read(stream, buffer, req);
    dtx::WsSessionConfig cfg;
    cfg.ws_client_id = "client";
    cfg.heartbeat_interval_s = interval_s_;
    cfg.heartbeat_timeout_s = timeout_s_;
    dtx::WsSessionCallbacks callbacks;
    callbacks.on_preview_wanted = [this](bool wanted) { wanted_ = wanted; };
    callbacks.on_disconnected = [this](const std::string&,
                                       const std::string& reason) {
      std::scoped_lock lk(mutex_);
      close_reason_ = reason;
    };
    session_ = dtx::create_plain_ws_session(std::move(stream), std::move(cfg),
                                            std::move(callbacks));
    session_->start(std::move(req));
  }

  [[nodiscard]] dtx::WsSession& session() { return *session_; }
  [[nodiscard]] bool preview_wanted() const { return wanted_; }
  [[nodiscard]] std::string close_reason() const {
    std::scoped_lock lk(mutex_);
    return close_reason_;
  }

 private:
  std::uint32_t interval_s_;
  std::uint32_t timeout_s_;
  mutable std::mutex mutex_;
  std::string close_reason_;
  std::atomic<bool> wanted_{false};
  asio::io_context ioc_;
  asio::executor_work_guard<asio::io_context::executor_type> work_{
      ioc_.get_executor()};
  tcp::acceptor acceptor_{ioc_, any_loopback_port()};
  std::shared_ptr<dtx::WsSession> session_;
  std::vector<std::jthread> threads_;
};

template <typename Predicate>
[[nodiscard]] bool wait_until(Predicate&& done,
                              milliseconds limit = milliseconds(5000)) {
  const auto deadline = Clock::now() + limit;
  while (!done()) {
    if (Clock::now() >= deadline) {
      return false;
    }
    std::this_thread::sleep_for(milliseconds(2));
  }
  return true;
}

struct RelayOptions {
  // Towards the client; the way back is never limited.
  std::size_t bytes_per_second = std::numeric_limits<std::size_t>::max();
  milliseconds one_way_delay{0};
  // Like the channel buffer of an SSH tunnel.
  std::size_t buffer_bytes = 2U * 1024U * 1024U;
};

// Forwards one connection, taking bytes from the server as fast as its buffer
// allows, whatever the client's side can carry.
class SlowRelay {
 public:
  SlowRelay(tcp::endpoint server, RelayOptions options)
      : options_(options),
        thread_([this, server](std::stop_token stop) { run(stop, server); }) {}

  [[nodiscard]] tcp::endpoint endpoint() const {
    return acceptor_.local_endpoint();
  }

 private:
  struct Chunk {
    Clock::time_point due;
    std::vector<char> bytes;
    std::size_t sent = 0;
  };

  struct Direction {
    int from;
    int to;
    std::size_t rate;
    std::deque<Chunk> chunks;
    std::size_t buffered = 0;
    double budget = 0.0;
  };

  // Returns false when a side has closed.
  [[nodiscard]] bool take(Direction& dir) const {
    while (dir.buffered < options_.buffer_bytes) {
      std::array<char, 16384> buf{};
      const ssize_t n = ::recv(dir.from, buf.data(), buf.size(), 0);
      if (n <= 0) {
        return n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK);
      }
      dir.buffered += static_cast<std::size_t>(n);
      dir.chunks.push_back({Clock::now() + options_.one_way_delay,
                            {buf.begin(), buf.begin() + n}});
    }
    return true;
  }

  [[nodiscard]] static bool give(Direction& dir, double seconds) {
    const double rate = static_cast<double>(dir.rate);
    // Unused budget is capped, so an idle link does not save up a burst.
    dir.budget = std::min(dir.budget + (rate * seconds), rate * 0.05);
    while (!dir.chunks.empty() && dir.chunks.front().due <= Clock::now() &&
           dir.budget >= 1.0) {
      Chunk& chunk = dir.chunks.front();
      const std::size_t left = chunk.bytes.size() - chunk.sent;
      const std::size_t want = dir.budget < static_cast<double>(left)
                                   ? static_cast<std::size_t>(dir.budget)
                                   : left;
      const ssize_t n =
          ::send(dir.to, chunk.bytes.data() + chunk.sent, want, MSG_NOSIGNAL);
      if (n <= 0) {
        return n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK);
      }
      chunk.sent += static_cast<std::size_t>(n);
      dir.buffered -= static_cast<std::size_t>(n);
      dir.budget -= static_cast<double>(n);
      if (chunk.sent == chunk.bytes.size()) {
        dir.chunks.pop_front();
      }
    }
    return true;
  }

  void run(const std::stop_token& stop, const tcp::endpoint& server) {
    tcp::socket client(ioc_);
    tcp::socket upstream(ioc_);
    beast::error_code ec;
    acceptor_.accept(client, ec);
    if (!ec) {
      upstream.connect(server, ec);
    }
    if (ec) {
      return;
    }
    client.set_option(tcp::no_delay(true));
    upstream.set_option(tcp::no_delay(true));
    client.native_non_blocking(true);
    upstream.native_non_blocking(true);
    const int c = client.native_handle();
    const int u = upstream.native_handle();
    Direction down{
        .from = u, .to = c, .rate = options_.bytes_per_second, .chunks = {}};
    Direction up{.from = c,
                 .to = u,
                 .rate = std::numeric_limits<std::size_t>::max(),
                 .chunks = {}};
    auto last = Clock::now();
    while (!stop.stop_requested()) {
      const auto now = Clock::now();
      const double elapsed = std::chrono::duration<double>(now - last).count();
      last = now;
      if (!take(down) || !take(up) || !give(down, elapsed) ||
          !give(up, elapsed)) {
        return;
      }
      std::this_thread::sleep_for(milliseconds(1));
    }
  }

  RelayOptions options_;
  asio::io_context ioc_;
  tcp::acceptor acceptor_{ioc_, any_loopback_port()};
  std::jthread thread_;
};

struct RawFrame {
  static constexpr std::uint8_t kText = 0x1;
  static constexpr std::uint8_t kBinary = 0x2;
  static constexpr std::uint8_t kPing = 0x9;
  std::uint8_t opcode = 0;
  std::string payload;
};

// Speaks just enough RFC 6455 to leave pings unanswered or to forge pongs.
class RawWsClient {
 public:
  explicit RawWsClient(const tcp::endpoint& server) {
    socket_.connect(server);
    socket_.set_option(tcp::no_delay(true));
    const std::string req =
        "GET /ws/stream HTTP/1.1\r\nHost: 127.0.0.1\r\nUpgrade: websocket\r\n"
        "Connection: Upgrade\r\nSec-WebSocket-Version: 13\r\n"
        "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n";
    asio::write(socket_, asio::buffer(req));
  }

  void finish_handshake() {
    std::string head;
    while (!head.ends_with("\r\n\r\n")) {
      REQUIRE(fill(1, milliseconds(5000)));
      head += take(1);
    }
    REQUIRE(head.starts_with("HTTP/1.1 101"));
  }

  // The next whole frame, or nothing when none starts within `limit`.
  [[nodiscard]] std::optional<RawFrame> read_frame(
      milliseconds limit = milliseconds(5000)) {
    if (!fill(2, limit)) {
      return std::nullopt;
    }
    constexpr milliseconds kRest{5000};
    const std::string head = take(2);
    REQUIRE((byte(head[0]) & 0x80U) != 0U);
    std::size_t size = byte(head[1]) & 0x7FU;
    if (size >= 126U) {
      const std::size_t width = size == 126U ? 2U : 8U;
      REQUIRE(fill(width, kRest));
      size = 0;
      for (const char c : take(width)) {
        size = (size << 8U) | byte(c);
      }
    }
    REQUIRE(fill(size, kRest));
    return RawFrame{
        .opcode = static_cast<std::uint8_t>(byte(head[0]) & 0x0FU),
        .payload = take(size),
    };
  }

  void send_text(std::string_view text) { send(0x81, text); }
  void send_pong(std::string_view payload) { send(0x8A, payload); }

 private:
  [[nodiscard]] static std::uint8_t byte(char c) {
    return static_cast<std::uint8_t>(c);
  }

  // An all-zero mask leaves the payload as it is. Payloads stay below 126.
  void send(std::uint8_t first, std::string_view payload) {
    REQUIRE(payload.size() < 126U);
    std::string out;
    out += static_cast<char>(first);
    out += static_cast<char>(0x80U | payload.size());
    out.append(4, '\0');
    out += payload;
    asio::write(socket_, asio::buffer(out));
  }

  [[nodiscard]] bool fill(std::size_t want, milliseconds limit) {
    const auto deadline = Clock::now() + limit;
    while (buffer_.size() < want) {
      const auto left =
          std::chrono::duration_cast<milliseconds>(deadline - Clock::now());
      pollfd pfd{.fd = socket_.native_handle(), .events = POLLIN, .revents = 0};
      if (left.count() <= 0 ||
          ::poll(&pfd, 1, static_cast<int>(left.count())) <= 0) {
        return false;
      }
      std::array<char, 16384> buf{};
      const ssize_t n = ::recv(pfd.fd, buf.data(), buf.size(), 0);
      if (n <= 0) {
        return false;
      }
      buffer_.append(buf.data(), static_cast<std::size_t>(n));
    }
    return true;
  }

  [[nodiscard]] std::string take(std::size_t count) {
    std::string out = buffer_.substr(0, count);
    buffer_.erase(0, count);
    return out;
  }

  asio::io_context ioc_;
  tcp::socket socket_{ioc_};
  std::string buffer_;
};

}  // namespace scope_lab::test_support

#endif  // SCOPE_LAB_TESTS_SUPPORT_WS_FLOW_FIXTURE_H_
