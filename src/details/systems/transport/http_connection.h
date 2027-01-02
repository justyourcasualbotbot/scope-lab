#ifndef SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_HTTP_CONNECTION_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_HTTP_CONNECTION_H_

// One HTTP/1.1 connection over any stream (TCP, TLS or Unix socket): reading
// requests, handing them to workers and writing the replies. What a request
// means is up to the server that derives from it.

#include <atomic>
#include <boost/asio/any_io_executor.hpp>
#include <boost/asio/bind_executor.hpp>
#include <boost/asio/buffer.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/write.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "details/systems/transport/connection_limits.h"
#include "details/systems/transport/connection_registry.h"
#include "details/systems/transport/http_stream_helpers.h"

namespace ws::details::transport {

inline constexpr std::chrono::seconds kReadTimeout{30};
inline constexpr std::chrono::seconds kWriteTimeout{30};
// After refusing a request, how much of the rest is read away, and for how
// long.
inline constexpr std::chrono::seconds kLingerTimeout{2};
inline constexpr std::size_t kLingerMaxBytes = std::size_t{16} << 20U;

// What a reply needs to know about its request.
struct ReplyContext {
  unsigned http_version = 11U;
  bool keep_alive = false;
  bool head_only = false;
  std::string correlation_id;
  // For the log.
  std::string method;
  std::string target;
  bool has_token = false;
};

// The request as ApiDispatcher takes it. It never sees HEAD, and takes the
// correlation ID of the reply, which the log uses as well.
[[nodiscard]] inline HttpRequest build_api_request(
    const boost::beast::http::request<boost::beast::http::string_body>& req,
    const ReplyContext& reply, RequestChannel channel, std::string remote_ip) {
  HttpRequest out = build_dispatcher_request(req, channel, std::move(remote_ip),
                                             reply.correlation_id);
  if (req.method() == boost::beast::http::verb::head) {
    out.method = "GET";
  }
  return out;
}

template <typename StreamT>
class HttpConnection
    : public IHttpConnection,
      public std::enable_shared_from_this<HttpConnection<StreamT>> {
 public:
  using Request = boost::beast::http::request<boost::beast::http::string_body>;

  HttpConnection(ListenerState& listener, StreamT&& stream, ConnectionSlot slot)
      : listener_(listener),
        slot_(std::move(slot)),
        strand_(boost::beast::get_lowest_layer(stream).get_executor()),
        stream_(std::move(stream)) {}

  ~HttpConnection() override { listener_.connections.remove(this); }

  HttpConnection(const HttpConnection&) = delete;
  HttpConnection& operator=(const HttpConnection&) = delete;
  HttpConnection(HttpConnection&&) = delete;
  HttpConnection& operator=(HttpConnection&&) = delete;

  void start() {
    auto self = this->shared_from_this();
    if (!listener_.connections.add(this, this->weak_from_this())) {
      closing_.store(true, std::memory_order_release);
      boost::asio::post(strand_,
                        [self = std::move(self)]() { self->close_socket(); });
      return;
    }
    boost::asio::post(strand_, [self = std::move(self)]() {
      // One deadline for everything up to the first request header, which
      // bytes dripping in cannot push back.
      boost::beast::get_lowest_layer(self->stream_)
          .expires_after(self->listener_.header_timeout);
      self->begin();
    });
  }

  // Closes the connection, unless a worker still owes it a response: then
  // respond() sends that response and closes.
  void force_close() override {
    auto self = this->shared_from_this();
    boost::asio::post(strand_, [self = std::move(self)]() {
      if (self->stream_transferred_ || self->awaiting_dispatch_) {
        return;
      }
      self->closing_.store(true, std::memory_order_release);
      self->close_socket();
    });
  }

 protected:
  // The first step on the strand. TLS shakes hands before reading.
  virtual void begin() { do_read(); }

  // A complete request arrived. Runs on the strand.
  virtual void handle_request(Request req, ReplyContext reply) = 0;

  // Says where a malformed request came from.
  [[nodiscard]] virtual std::string_view malformed_message() const {
    return "Malformed HTTP request: ";
  }

  [[nodiscard]] bool is_closing() const noexcept {
    return closing_.load(std::memory_order_acquire) ||
           listener_.stopping.load(std::memory_order_acquire);
  }

  [[nodiscard]] StreamT& stream() noexcept { return stream_; }
  [[nodiscard]] const boost::asio::any_io_executor& strand() const noexcept {
    return strand_;
  }

  // Gives up the stream and its place. The connection must not touch the
  // stream again.
  [[nodiscard]] StreamT&& release_stream() noexcept {
    stream_transferred_ = true;
    return std::move(stream_);
  }
  [[nodiscard]] ConnectionSlot release_slot() noexcept {
    return std::move(slot_);
  }

  void do_read() {
    if (is_closing()) {
      close_socket();
      return;
    }
    auto& parser = parser_.emplace();
    parser.body_limit(
        listener_.max_request_body_bytes.load(std::memory_order_acquire));
    // A kept connection may idle this long between requests.
    if (kept_) {
      boost::beast::get_lowest_layer(stream_).expires_after(kReadTimeout);
    }
    kept_ = true;

    auto self = this->shared_from_this();
    boost::beast::http::async_read_header(
        stream_, buffer_, parser,
        boost::asio::bind_executor(
            strand_, [self = std::move(self), &parser](
                         boost::beast::error_code ec, std::size_t) {
              self->on_header(ec, parser);
            }));
  }

  // Refuses a request and ends the connection. `unread_input` says that the
  // request was not read to its end.
  void refuse_and_close(const MappedApiError& error, const ReplyContext& reply,
                        bool unread_input = false) {
    log_refusal(error.http_status, error.code, reply);
    write_last(make_beast_api_error_response(error, reply.correlation_id,
                                             reply.http_version, false),
               unread_input);
  }

  // Builds the response on a dispatch worker and sends it. When the response
  // is `owed`, stop() leaves the connection open until it is out.
  template <typename MakeResponseFn>
  void respond_from_worker(MakeResponseFn make_response,
                           const ReplyContext& reply, bool owed) {
    awaiting_dispatch_ = owed;
    auto self = this->shared_from_this();
    const bool posted = listener_.dispatch_pool.try_post(
        [self = std::move(self), make_response = std::move(make_response),
         reply, owed]() mutable {
          const auto exec = self->strand_;
          if (owed ? self->closing_.load(std::memory_order_acquire)
                   : self->is_closing()) {
            boost::asio::post(
                exec, [self = std::move(self)]() { self->close_socket(); });
            return;
          }
          HttpResponse resp = make_response();
          boost::asio::post(exec, [self = std::move(self),
                                   resp = std::move(resp), reply]() mutable {
            self->respond(std::move(resp), reply);
          });
        });
    if (!posted) {
      awaiting_dispatch_ = false;
      if (is_closing()) {
        close_socket();
        return;
      }
      refuse_and_close(dispatch_queue_full_error(), reply);
    }
  }

  // Sends a response and, on a kept connection, reads the next request.
  void respond(HttpResponse response, const ReplyContext& reply) {
    const bool stopping = listener_.stopping.load(std::memory_order_acquire);
    const bool is_raw = response.raw_stream.has_value();
    if (closing_.load(std::memory_order_acquire) || stream_transferred_ ||
        (stopping && is_raw)) {
      response.raw_stream.reset();
      close_socket();
      return;
    }
    log_refusal(response.status, response.error_code, reply);
    const bool keep_alive = reply.keep_alive && !stopping;
    awaiting_dispatch_ = stopping;  // Shields the last response.
    auto self = this->shared_from_this();
    async_write_http_response(
        stream_, strand_, listener_.dispatch_pool, std::move(response),
        reply.http_version, keep_alive, reply.head_only,
        stopping ? kShutdownWriteTimeout : kWriteTimeout, arm_timeout(),
        cancel_timeout(),
        [self, is_raw]() {
          return is_raw ? self->is_closing()
                        : self->closing_.load(std::memory_order_acquire);
        },
        [self, keep_alive](boost::beast::error_code write_ec) {
          if (write_ec || !keep_alive || self->is_closing()) {
            self->close_socket();
            return;
          }
          self->do_read();
        });
  }

  void close_socket() {
    if (stream_transferred_) {
      return;
    }
    auto& layer = boost::beast::get_lowest_layer(stream_);
    layer.cancel();
    auto& sock = layer.socket();
    if (sock.is_open()) {
      boost::beast::error_code ec;
      ec = sock.shutdown(boost::asio::socket_base::shutdown_both, ec);
      ec = sock.close(ec);
    }
  }

 private:
  using Parser =
      boost::beast::http::request_parser<boost::beast::http::string_body>;

  [[nodiscard]] auto arm_timeout() {
    return [self = this->shared_from_this()](std::chrono::seconds dur) {
      boost::beast::get_lowest_layer(self->stream_).expires_after(dur);
    };
  }

  [[nodiscard]] auto cancel_timeout() {
    return [self = this->shared_from_this()]() {
      boost::beast::get_lowest_layer(self->stream_).expires_never();
    };
  }

  // A body that announces too much fails here, before any of it is read.
  void on_header(boost::beast::error_code ec, Parser& parser) {
    if (read_failed(ec, parser)) {
      return;
    }
    boost::beast::get_lowest_layer(stream_).expires_after(kReadTimeout);
    const auto& header = parser.get();
    if (!parser.is_done() && header.version() == 11U &&
        boost::beast::iequals(header[boost::beast::http::field::expect],
                              "100-continue")) {
      send_continue(parser);
      return;
    }
    read_body(parser);
  }

  // Such a client waits for this before it sends the body.
  void send_continue(Parser& parser) {
    static constexpr std::string_view kContinue =
        "HTTP/1.1 100 Continue\r\n\r\n";
    auto self = this->shared_from_this();
    boost::asio::async_write(
        stream_, boost::asio::buffer(kContinue.data(), kContinue.size()),
        boost::asio::bind_executor(
            strand_, [self = std::move(self), &parser](
                         boost::beast::error_code ec, std::size_t) {
              if (ec) {
                self->close_socket();
                return;
              }
              self->read_body(parser);
            }));
  }

  void read_body(Parser& parser) {
    if (parser.is_done()) {
      on_request(parser);
      return;
    }
    auto self = this->shared_from_this();
    boost::beast::http::async_read(
        stream_, buffer_, parser,
        boost::asio::bind_executor(
            strand_, [self = std::move(self), &parser](
                         boost::beast::error_code ec, std::size_t) {
              if (!self->read_failed(ec, parser)) {
                self->on_request(parser);
              }
            }));
  }

  // True when the request cannot be served; it is then answered or closed.
  [[nodiscard]] bool read_failed(boost::beast::error_code ec,
                                 const Parser& parser) {
    namespace http = boost::beast::http;
    namespace error = boost::asio::error;
    const bool peer_gone = ec == http::error::end_of_stream ||
                           ec == error::operation_aborted ||
                           ec == error::connection_reset || ec == error::eof ||
                           ec == boost::beast::error::timeout;
    if (is_closing() || peer_gone) {
      close_socket();
    } else if (ec == http::error::body_limit) {
      refuse_unread(parser, "Request body exceeds max_request_body_bytes");
    } else if (ec) {
      refuse_unread(parser, std::string(malformed_message()) + ec.message());
    } else {
      return false;
    }
    return true;
  }

  void on_request(Parser& parser) {
    Request req = parser.release();
    ReplyContext reply = reply_context(req);
    handle_request(std::move(req), std::move(reply));
  }

  [[nodiscard]] static ReplyContext reply_context(const Request& req) {
    const auto method = req.method_string();
    const auto target = req.target();
    return {
        .http_version = req.version(),
        .keep_alive = req.keep_alive(),
        .head_only = req.method() == boost::beast::http::verb::head,
        .correlation_id = resolve_correlation_id(
            beast_header_or_empty(req, "X-Correlation-Id")),
        .method = std::string(method.data(), method.size()),
        .target = std::string(target.data(), target.size()),
        .has_token = req.contains(boost::beast::http::field::authorization),
    };
  }

  // The parser still holds whatever it understood before it gave up.
  void refuse_unread(const Parser& parser, std::string message) {
    ReplyContext reply = reply_context(parser.get());
    reply.http_version = 11U;
    refuse_and_close(
        transport_error(ws::systems::transport::TransportErrorCode::BadRequest,
                        std::move(message)),
        reply, /*unread_input=*/true);
  }

  // A page that was just opened asks without a token until the user enters one.
  // That is normal use, not worth a line.
  void log_refusal(std::uint16_t status, std::string_view code,
                   const ReplyContext& reply) {
    constexpr std::uint16_t kUnauthorized = 401U;
    const bool asks_for_token = status == kUnauthorized && !reply.has_token &&
                                !reply.target.starts_with("/ws/");
    if (status < 400U || asks_for_token) {
      return;
    }
    listener_.refused_requests->refused({
        .correlation_id = reply.correlation_id,
        .method = reply.method,
        .target = reply.target,
        .status = status,
        .error_code = code,
    });
  }

  void write_last(
      boost::beast::http::response<boost::beast::http::string_body> res,
      bool unread_input) {
    if (is_closing() || stream_transferred_) {
      close_socket();
      return;
    }
    auto self = this->shared_from_this();
    async_write_beast_response(
        stream_, strand_, listener_.dispatch_pool, std::move(res),
        kWriteTimeout, arm_timeout(), cancel_timeout(),
        [self]() { return self->is_closing(); },
        [self, unread_input](boost::beast::error_code ec) {
          if (!ec && unread_input && !self->is_closing()) {
            self->linger();
            return;
          }
          self->close_socket();
        });
  }

  // Closing with unread input resets the connection, which can destroy the
  // response on its way. So end our side and read the rest away. stop() closes
  // such a connection like any other.
  void linger() {
    auto& layer = boost::beast::get_lowest_layer(stream_);
    boost::beast::error_code ec;
    ec = layer.socket().shutdown(boost::asio::socket_base::shutdown_send, ec);
    layer.expires_after(kLingerTimeout);
    discard_input(0U);
  }

  void discard_input(std::size_t discarded) {
    constexpr std::size_t kChunk = 65536U;
    buffer_.clear();
    auto self = this->shared_from_this();
    // Below TLS: the bytes are thrown away, so there is nothing to decrypt.
    boost::beast::get_lowest_layer(stream_).async_read_some(
        buffer_.prepare(kChunk),
        boost::asio::bind_executor(strand_, [self = std::move(self), discarded](
                                                boost::beast::error_code ec,
                                                std::size_t n) {
          if (ec || self->is_closing() || discarded + n >= kLingerMaxBytes) {
            self->close_socket();
            return;
          }
          self->discard_input(discarded + n);
        }));
  }

  ListenerState& listener_;
  ConnectionSlot slot_;  // Before the stream, so it is freed after it.
  const boost::asio::any_io_executor strand_;
  StreamT stream_;
  boost::beast::flat_buffer buffer_;
  std::optional<Parser> parser_;  // One for each request.
  std::atomic<bool> closing_{false};
  // Strand-only: force_close() must leave the pending response alone.
  bool awaiting_dispatch_ = false;
  bool stream_transferred_ = false;
  bool kept_ = false;
};

}  // namespace ws::details::transport

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_HTTP_CONNECTION_H_
