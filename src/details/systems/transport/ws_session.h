#ifndef SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_WS_SESSION_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_WS_SESSION_H_

#include <systems/transport/transport_types.h>

#include <boost/asio/ssl/stream.hpp>
#include <boost/beast/core/tcp_stream.hpp>
#include <boost/beast/http/message.hpp>
#include <boost/beast/http/string_body.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "details/systems/transport/auth_middleware.h"

namespace ws::details::transport {

struct WsSessionConfig {
  std::string ws_client_id;
  std::string remote_address;
  std::string node_id;
  ws::systems::transport::TransportMode mode =
      ws::systems::transport::TransportMode::Local;
  bool authenticated = false;
  std::uint32_t heartbeat_interval_s = 15;
  std::uint32_t heartbeat_timeout_s = 30;
  ClockNowFn clock_now;
  // Holds this client's place among the TCP connections until the session ends.
  std::shared_ptr<const void> connection_slot;
};

struct WsSessionCallbacks {
  std::function<void(const std::string& ws_client_id,
                     const std::string& remote_address)>
      on_connected;
  std::function<void(const std::string& ws_client_id,
                     const std::string& reason)>
      on_disconnected;
  // This client started or stopped wanting preview frames.
  std::function<void(bool wanted)> on_preview_wanted;
};

// Abstract WebSocket session for /ws/stream (plain TCP or native OpenSSL TLS).
// Implements:
//   - Strict 1-slot drop-oldest binary preview mailbox (zero back-pressure),
//     emptied only as fast as the client confirms previews (PreviewWindow)
//   - Bounded JSON text event queue (drop-oldest on saturation)
//   - Single strand-serialized write pump (never overlapping Beast
//   writes/pings)
//   - RFC 6455 Ping/Pong heartbeats with hot-updatable interval/timeout
//   - Exactly-once disconnect notification
class WsSession {
 public:
  WsSession() = default;
  virtual ~WsSession() = default;

  WsSession(const WsSession&) = delete;
  WsSession& operator=(const WsSession&) = delete;
  WsSession(WsSession&&) = delete;
  WsSession& operator=(WsSession&&) = delete;

  virtual void start(
      boost::beast::http::request<boost::beast::http::string_body>
          upgrade_req) = 0;

  virtual void enqueue_text_event(std::shared_ptr<const std::string> json) = 0;

  virtual void enqueue_preview_frame(
      std::shared_ptr<const std::vector<std::byte>> frame) = 0;

  virtual void update_heartbeat_config(std::uint32_t interval_s,
                                       std::uint32_t timeout_s) = 0;

  virtual void close(std::string reason) = 0;

  [[nodiscard]] virtual std::string ws_client_id() const = 0;

  [[nodiscard]] virtual ws::systems::transport::ClientConnectionSummary
  summary() const = 0;
};

[[nodiscard]] std::shared_ptr<WsSession> create_plain_ws_session(
    boost::beast::tcp_stream&& stream, WsSessionConfig config,
    WsSessionCallbacks callbacks);

[[nodiscard]] std::shared_ptr<WsSession> create_tls_ws_session(
    boost::asio::ssl::stream<boost::beast::tcp_stream>&& stream,
    WsSessionConfig config, WsSessionCallbacks callbacks);

}  // namespace ws::details::transport

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_WS_SESSION_H_
