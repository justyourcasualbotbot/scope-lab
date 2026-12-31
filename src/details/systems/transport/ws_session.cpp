#include "details/systems/transport/ws_session.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <boost/asio/bind_executor.hpp>
#include <boost/asio/buffer.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/strand.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/ssl.hpp>
#include <boost/beast/websocket.hpp>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "details/common/json_helpers.h"
#include "details/systems/transport/api_error_mapper.h"
#include "details/systems/transport/preview_window.h"
#include "details/systems/transport/ws_event_bridge.h"

namespace ws::details::transport {

namespace {

namespace asio = boost::asio;
namespace beast = boost::beast;
namespace http = beast::http;
namespace websocket = beast::websocket;

constexpr std::size_t kMaxTextQueueDepth = 128U;
constexpr std::size_t kMaxClientMessageBytes = 65536U;
constexpr std::uint32_t kMinHeartbeatIntervalS = 1U;
constexpr std::uint32_t kMinHeartbeatTimeoutS = 2U;

template <typename NextLayer>
void close_lowest_socket(websocket::stream<NextLayer>& ws) noexcept {
  beast::error_code ec;
  auto& lowest = beast::get_lowest_layer(ws).socket();
  if (lowest.is_open()) {
    lowest.shutdown(asio::ip::tcp::socket::shutdown_both, ec);
    lowest.close(ec);
  }
}

template <typename NextLayer>
class WsSessionImpl final
    : public WsSession,
      public std::enable_shared_from_this<WsSessionImpl<NextLayer>> {
 public:
  WsSessionImpl(NextLayer&& stream, WsSessionConfig config,
                WsSessionCallbacks callbacks)
      : ws_(std::move(stream)),
        heartbeat_timer_(ws_.get_executor()),
        config_(std::move(config)),
        callbacks_(std::move(callbacks)),
        heartbeat_interval_s_(std::max<std::uint32_t>(
            kMinHeartbeatIntervalS, config_.heartbeat_interval_s)),
        heartbeat_timeout_s_(std::max<std::uint32_t>(
            kMinHeartbeatTimeoutS, config_.heartbeat_timeout_s)) {
    const auto now_tp = steady_now();
    const auto wall_ns = current_wall_timestamp_ns();
    connected_at_ns_ = wall_ns;
    last_pong_steady_ = now_tp;
    last_pong_ns_ = wall_ns;
  }

  ~WsSessionImpl() override { notify_disconnected_once("destroyed"); }

  void start(http::request<http::string_body> upgrade_req) override {
    auto self = this->shared_from_this();
    asio::post(ws_.get_executor(), [self = std::move(self),
                                    req = std::move(upgrade_req)]() mutable {
      self->do_accept(std::move(req));
    });
  }

  void enqueue_text_event(std::shared_ptr<const std::string> json) override {
    if (!json || closing_.load(std::memory_order_acquire)) {
      return;
    }
    bool should_schedule = false;
    {
      std::scoped_lock lk(queue_mutex_);
      if (stopped_ || !accepted_) {
        return;
      }
      if (text_queue_.size() >= kMaxTextQueueDepth) {
        text_queue_.pop_front();
        ++frames_dropped_;
      }
      text_queue_.push_back(std::move(json));
      if (!write_in_flight_) {
        write_in_flight_ = true;
        should_schedule = true;
      }
    }
    if (should_schedule) {
      schedule_write();
    }
  }

  void enqueue_preview_frame(
      std::shared_ptr<const std::vector<std::byte>> frame) override {
    if (!frame || closing_.load(std::memory_order_acquire)) {
      return;
    }
    bool should_schedule = false;
    {
      std::scoped_lock lk(queue_mutex_);
      if (stopped_ || !accepted_ || !preview_enabled_) {
        return;
      }
      if (pending_preview_ != nullptr) {
        ++frames_dropped_;
      }
      pending_preview_ = std::move(frame);
      // Otherwise it waits here until a pong opens the window.
      if (!write_in_flight_ && preview_window_.may_send(steady_now())) {
        write_in_flight_ = true;
        should_schedule = true;
      }
    }
    if (should_schedule) {
      schedule_write();
    }
  }

  void update_heartbeat_config(std::uint32_t interval_s,
                               std::uint32_t timeout_s) override {
    const std::uint32_t safe_interval =
        std::max<std::uint32_t>(kMinHeartbeatIntervalS, interval_s);
    const std::uint32_t safe_timeout =
        std::max<std::uint32_t>(safe_interval + 1U, timeout_s);
    heartbeat_interval_s_.store(safe_interval, std::memory_order_release);
    heartbeat_timeout_s_.store(safe_timeout, std::memory_order_release);
  }

  void close(std::string reason) override {
    closing_.store(true, std::memory_order_release);
    auto self = this->shared_from_this();
    asio::post(ws_.get_executor(),
               [self = std::move(self), r = std::move(reason)]() mutable {
                 self->do_close(std::move(r));
               });
  }

  [[nodiscard]] std::string ws_client_id() const override {
    return config_.ws_client_id;
  }

  [[nodiscard]] ws::systems::transport::ClientConnectionSummary summary()
      const override {
    std::scoped_lock lk(queue_mutex_);
    return ws::systems::transport::ClientConnectionSummary{
        .ws_client_id = config_.ws_client_id,
        .remote_address = config_.remote_address,
        .connected_at_ns = connected_at_ns_,
        .last_pong_ns = last_pong_ns_,
        .frames_sent = frames_sent_,
        .frames_dropped = frames_dropped_,
        .authenticated = config_.authenticated,
    };
  }

 private:
  [[nodiscard]] std::chrono::steady_clock::time_point steady_now() const {
    if (config_.clock_now) {
      return config_.clock_now();
    }
    return std::chrono::steady_clock::now();
  }

  void record_peer_activity() {
    std::scoped_lock lk(queue_mutex_);
    last_pong_steady_ = steady_now();
    last_pong_ns_ = current_wall_timestamp_ns();
  }

  void on_pong(std::string_view payload) {
    bool should_schedule = false;
    {
      std::scoped_lock lk(queue_mutex_);
      const auto now = steady_now();
      last_pong_steady_ = now;
      last_pong_ns_ = current_wall_timestamp_ns();
      preview_window_.on_pong(payload, now);
      if (!stopped_ && !write_in_flight_ && pending_preview_ != nullptr &&
          preview_window_.may_send(now)) {
        write_in_flight_ = true;
        should_schedule = true;
      }
    }
    if (should_schedule) {
      schedule_write();
    }
  }

  void do_accept(const http::request<http::string_body>& upgrade_req) {
    if (closing_.load(std::memory_order_acquire)) {
      do_close("shutdown");
      return;
    }

    beast::get_lowest_layer(ws_).expires_never();
    ws_.set_option(websocket::stream_base::timeout{
        .handshake_timeout = std::chrono::seconds(30),
        .idle_timeout = websocket::stream_base::none(),
        .keep_alive_pings = false,
    });
    ws_.read_message_max(kMaxClientMessageBytes);
    ws_.set_option(
        websocket::stream_base::decorator([](websocket::response_type& res) {
          res.set(http::field::server, "scoped/0.1.0");
        }));

    std::weak_ptr<WsSessionImpl> weak = this->weak_from_this();
    ws_.control_callback([weak = std::move(weak)](websocket::frame_type kind,
                                                  beast::string_view payload) {
      auto locked = weak.lock();
      if (locked == nullptr || kind == websocket::frame_type::close) {
        return;
      }
      if (kind == websocket::frame_type::pong) {
        locked->on_pong(payload);
      } else {
        locked->record_peer_activity();
      }
    });

    auto self = this->shared_from_this();
    ws_.async_accept(upgrade_req,
                     [self = std::move(self)](beast::error_code ec) {
                       self->on_accept(ec);
                     });
  }

  void on_accept(beast::error_code ec) {
    if (ec || closing_.load(std::memory_order_acquire)) {
      do_close(ec ? ec.message() : std::string("shutdown"));
      return;
    }

    record_peer_activity();
    const std::uint32_t hb_int =
        heartbeat_interval_s_.load(std::memory_order_acquire);
    const std::uint32_t hb_to =
        heartbeat_timeout_s_.load(std::memory_order_acquire);
    auto hello = std::make_shared<const std::string>(
        ws::details::common::dump_json_utf8_safe(build_ws_hello_event(
            config_.ws_client_id, config_.node_id, config_.mode, hb_int, hb_to,
            format_bus_correlation_id(0U, "hello"),
            current_wall_timestamp_ns())));

    bool should_schedule = false;
    {
      std::scoped_lock lk(queue_mutex_);
      accepted_ = true;
      text_queue_.push_back(std::move(hello));
      if (!write_in_flight_) {
        write_in_flight_ = true;
        should_schedule = true;
      }
    }

    if (callbacks_.on_connected) {
      callbacks_.on_connected(config_.ws_client_id, config_.remote_address);
    }

    if (should_schedule) {
      do_write();
    }
    arm_heartbeat_timer();
    do_read();
  }

  void arm_heartbeat_timer() {
    if (closing_.load(std::memory_order_acquire)) {
      return;
    }
    const std::uint32_t interval_s =
        heartbeat_interval_s_.load(std::memory_order_acquire);
    heartbeat_timer_.expires_after(std::chrono::seconds(interval_s));
    auto self = this->shared_from_this();
    heartbeat_timer_.async_wait([self = std::move(self)](beast::error_code ec) {
      self->on_heartbeat_timer(ec);
    });
  }

  void on_heartbeat_timer(beast::error_code ec) {
    if (ec || closing_.load(std::memory_order_acquire)) {
      return;
    }

    const std::uint32_t timeout_s =
        heartbeat_timeout_s_.load(std::memory_order_acquire);
    std::chrono::steady_clock::time_point last_pong;
    {
      std::scoped_lock lk(queue_mutex_);
      if (stopped_) {
        return;
      }
      last_pong = last_pong_steady_;
    }

    const auto elapsed = steady_now() - last_pong;
    if (elapsed >= std::chrono::seconds(timeout_s)) {
      do_close("heartbeat_timeout");
      return;
    }

    bool should_schedule = false;
    {
      std::scoped_lock lk(queue_mutex_);
      if (!stopped_) {
        ping_pending_ = true;
        if (!write_in_flight_) {
          write_in_flight_ = true;
          should_schedule = true;
        }
      }
    }
    if (should_schedule) {
      do_write();
    }
    arm_heartbeat_timer();
  }

  void do_read() {
    if (closing_.load(std::memory_order_acquire)) {
      return;
    }
    read_buffer_.consume(read_buffer_.size());
    auto self = this->shared_from_this();
    ws_.async_read(read_buffer_,
                   [self = std::move(self)](beast::error_code ec,
                                            std::size_t bytes_transferred) {
                     self->on_read(ec, bytes_transferred);
                   });
  }

  void on_read(beast::error_code ec, std::size_t /*bytes_transferred*/) {
    if (ec) {
      if (ec == websocket::error::closed) {
        do_close("client_closed");
      } else {
        do_close(ec.message());
      }
      return;
    }
    if (closing_.load(std::memory_order_acquire)) {
      return;
    }

    record_peer_activity();

    if (!ws_.got_text()) {
      enqueue_ws_bad_request(
          "Binary client-to-server WebSocket frames are not supported");
      do_read();
      return;
    }

    const std::string text = beast::buffers_to_string(read_buffer_.data());
    auto parsed = parse_ws_client_message(text);
    if (!parsed.has_value()) {
      enqueue_ws_bad_request(
          parsed.error().message.value_or("Invalid WebSocket client message"));
      do_read();
      return;
    }

    if (parsed->kind == WsClientMessageKind::Ping) {
      enqueue_pong(parsed->client_ts_ms);
    } else if (parsed->preview_enabled.has_value()) {
      set_preview_enabled(*parsed->preview_enabled);
    }

    do_read();
  }

  void set_preview_enabled(bool enabled) {
    {
      std::scoped_lock lk(queue_mutex_);
      if (preview_enabled_ == enabled || (enabled && stopped_)) {
        return;
      }
      preview_enabled_ = enabled;
      if (!enabled) {
        pending_preview_.reset();
      }
    }
    if (callbacks_.on_preview_wanted) {
      callbacks_.on_preview_wanted(enabled);
    }
  }

  // Uses the bounded text queue, so a ping flood cannot grow memory.
  void enqueue_pong(std::uint64_t client_ts_ms) {
    enqueue_text_event(std::make_shared<const std::string>(
        ws::details::common::dump_json_utf8_safe(build_ws_pong_event(
            client_ts_ms, format_bus_correlation_id(0U, "pong"),
            current_wall_timestamp_ns()))));
  }

  void enqueue_ws_bad_request(std::string message) {
    const MappedApiError err = map_transport_error(
        ws::make_error(ws::systems::transport::TransportErrorCode::BadRequest,
                       std::move(message), std::string("transport")));
    auto ev = std::make_shared<const std::string>(
        ws::details::common::dump_json_utf8_safe(
            build_ws_error_event(err, format_bus_correlation_id(0U, "ws-err"),
                                 current_wall_timestamp_ns())));
    enqueue_text_event(std::move(ev));
  }

  void schedule_write() {
    auto self = this->shared_from_this();
    asio::post(ws_.get_executor(),
               [self = std::move(self)]() { self->do_write(); });
  }

  void do_write() {
    if (closing_.load(std::memory_order_acquire)) {
      std::scoped_lock lk(queue_mutex_);
      write_in_flight_ = false;
      return;
    }

    std::optional<std::uint64_t> ping_number;
    std::shared_ptr<const std::string> next_text;
    std::shared_ptr<const std::vector<std::byte>> next_preview;

    {
      std::scoped_lock lk(queue_mutex_);
      if (stopped_) {
        write_in_flight_ = false;
        return;
      }
      if (ping_pending_) {
        ping_pending_ = false;
        ping_number = preview_window_.last_sent();
      } else {
        const bool has_text = !text_queue_.empty();
        const auto now = steady_now();
        const bool has_preview =
            pending_preview_ != nullptr && preview_window_.may_send(now);
        if (has_text && (!has_preview || prefer_text_next_)) {
          next_text = std::move(text_queue_.front());
          text_queue_.pop_front();
          prefer_text_next_ = false;
        } else if (has_preview) {
          next_preview = std::move(pending_preview_);
          preview_window_.on_sent(now);
          prefer_text_next_ = true;
        } else {
          write_in_flight_ = false;
          return;
        }
      }
    }

    auto self = this->shared_from_this();
    if (ping_number.has_value()) {
      // Heartbeat pings carry the number too: a client may answer only the
      // newest of several pings.
      std::array<char, 20> digits{};
      const auto end = std::to_chars(
          digits.data(), digits.data() + digits.size(), *ping_number);
      ws_.async_ping(websocket::ping_data(digits.data(), end.ptr),
                     [self = std::move(self)](beast::error_code ec) {
                       self->on_write_done(ec, false);
                     });
      return;
    }

    if (next_text != nullptr) {
      active_text_ = std::move(next_text);
      ws_.text(true);
      ws_.async_write(
          asio::buffer(active_text_->data(), active_text_->size()),
          [self = std::move(self)](beast::error_code ec, std::size_t) {
            self->on_write_done(ec, true);
          });
      return;
    }

    active_preview_ = std::move(next_preview);
    ws_.binary(true);
    ws_.async_write(
        asio::buffer(active_preview_->data(), active_preview_->size()),
        [self = std::move(self)](beast::error_code ec, std::size_t) {
          self->on_write_done(ec, true);
        });
  }

  void on_write_done(beast::error_code ec, bool count_frame) {
    const bool was_preview = active_preview_ != nullptr;
    active_text_.reset();
    active_preview_.reset();
    if (ec) {
      {
        std::scoped_lock lk(queue_mutex_);
        write_in_flight_ = false;
      }
      do_close(ec.message());
      return;
    }
    if (count_frame) {
      std::scoped_lock lk(queue_mutex_);
      ++frames_sent_;
      ping_pending_ = ping_pending_ || was_preview;
    }
    do_write();
  }

  void do_close(const std::string& reason) {
    closing_.store(true, std::memory_order_release);
    {
      std::scoped_lock lk(queue_mutex_);
      stopped_ = true;
      text_queue_.clear();
      pending_preview_.reset();
      ping_pending_ = false;
    }
    heartbeat_timer_.cancel();
    close_lowest_socket(ws_);
    notify_disconnected_once(reason);
  }

  void notify_disconnected_once(const std::string& reason) {
    if (!disconnected_.exchange(true, std::memory_order_acq_rel)) {
      set_preview_enabled(false);
      if (callbacks_.on_disconnected) {
        callbacks_.on_disconnected(config_.ws_client_id, reason);
      }
    }
  }

  websocket::stream<NextLayer> ws_;
  asio::steady_timer heartbeat_timer_;
  beast::flat_buffer read_buffer_;

  WsSessionConfig config_;
  WsSessionCallbacks callbacks_;

  std::atomic<std::uint32_t> heartbeat_interval_s_{15U};
  std::atomic<std::uint32_t> heartbeat_timeout_s_{30U};
  std::atomic<bool> closing_{false};
  std::atomic<bool> disconnected_{false};

  mutable std::mutex queue_mutex_;
  bool accepted_ = false;
  bool stopped_ = false;
  bool write_in_flight_ = false;
  bool ping_pending_ = false;
  bool preview_enabled_ = false;
  bool prefer_text_next_ = true;
  std::int64_t connected_at_ns_ = 0;
  std::chrono::steady_clock::time_point last_pong_steady_;
  std::int64_t last_pong_ns_ = 0;
  std::uint64_t frames_sent_ = 0;
  std::uint64_t frames_dropped_ = 0;
  std::deque<std::shared_ptr<const std::string>> text_queue_;
  std::shared_ptr<const std::vector<std::byte>> pending_preview_;
  PreviewWindow preview_window_;

  std::shared_ptr<const std::string> active_text_;
  std::shared_ptr<const std::vector<std::byte>> active_preview_;
};

}  // namespace

std::shared_ptr<WsSession> create_plain_ws_session(
    beast::tcp_stream&& stream, WsSessionConfig config,
    WsSessionCallbacks callbacks) {
  return std::make_shared<WsSessionImpl<beast::tcp_stream>>(
      std::move(stream), std::move(config), std::move(callbacks));
}

std::shared_ptr<WsSession> create_tls_ws_session(
    asio::ssl::stream<beast::tcp_stream>&& stream, WsSessionConfig config,
    WsSessionCallbacks callbacks) {
  return std::make_shared<WsSessionImpl<asio::ssl::stream<beast::tcp_stream>>>(
      std::move(stream), std::move(config), std::move(callbacks));
}

}  // namespace ws::details::transport
