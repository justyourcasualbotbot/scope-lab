#ifndef SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_BEAST_SERVER_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_BEAST_SERVER_H_

#include <systems/transport/transport_types.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "details/systems/transport/api_dispatcher.h"
#include "details/systems/transport/auth_middleware.h"
#include "details/systems/transport/connection_limits.h"
#include "details/systems/transport/refused_request_log.h"

namespace ws::details::transport {

struct BeastServerConfig {
  std::string node_id;
  ws::systems::transport::TransportMode mode =
      ws::systems::transport::TransportMode::Local;
  std::string bind_host{"127.0.0.1"};
  std::uint16_t http_port = 20700;
  bool tls_enabled = false;
  std::string tls_cert_path;
  std::string tls_key_path;
  bool behind_tls_proxy = false;
  std::filesystem::path ui_dist_dir{"ui/dist"};
  std::uint32_t ws_heartbeat_interval_s = 15;
  std::uint32_t ws_heartbeat_timeout_s = 30;
  std::uint64_t max_request_body_bytes = 1048576;
  ClockNowFn clock_now;
  ConnectionLimits limits;
  std::shared_ptr<RefusedRequestLog> refused_requests =
      std::make_shared<RefusedRequestLog>();
};

struct BeastServerCallbacks {
  std::function<void(const std::string& ws_client_id,
                     const std::string& remote_address)>
      on_ws_client_connected;
  std::function<void(const std::string& ws_client_id,
                     const std::string& reason)>
      on_ws_client_disconnected;
  // preview_client_count() changed. Runs on a dispatch worker, so it may block.
  std::function<void()> on_preview_clients_changed;
};

// Boost.Asio + Boost.Beast + OpenSSL HTTP/HTTPS + WebSocket (/ws/stream) +
// static SPA server. Routes /api/v1/* into ApiDispatcher, upgrades /ws/stream
// through AuthMiddleware::authorize_ws_upgrade, streams /raw chunks directly,
// and fans out preview frames and JSON events to connected WS clients.
class BeastServer {
 public:
  BeastServer(ApiDispatcher& dispatcher, AuthMiddleware& auth,
              BeastServerConfig config, BeastServerCallbacks callbacks = {});
  ~BeastServer();

  BeastServer(const BeastServer&) = delete;
  BeastServer& operator=(const BeastServer&) = delete;
  BeastServer(BeastServer&&) = delete;
  BeastServer& operator=(BeastServer&&) = delete;

  // Fails with BindFailed when another process already listens on the port.
  [[nodiscard]] static ws::systems::transport::TransportResult<void>
  check_port_free(const std::string& bind_host, std::uint16_t port);

  [[nodiscard]] ws::systems::transport::TransportResult<void> start();
  // Makes every response from now on the last one of its connection. Call this
  // before releasing blocked handlers, so their responses survive stop().
  void begin_stop() noexcept;
  void stop();

  [[nodiscard]] bool is_running() const noexcept;
  [[nodiscard]] std::uint16_t bound_port() const noexcept;
  [[nodiscard]] bool tls_enabled() const noexcept;

  void broadcast_text_event(
      const std::shared_ptr<const std::string>& json_text);
  // Number of WS clients that asked for preview frames.
  [[nodiscard]] std::size_t preview_client_count() const noexcept;

  void broadcast_preview_frame(
      const std::shared_ptr<const std::vector<std::byte>>& frame);

  void update_heartbeat_config(std::uint32_t interval_s,
                               std::uint32_t timeout_s);
  void set_max_request_body_bytes(std::uint64_t max_bytes);
  // Ends the WebSockets that allowed_cidrs no longer lets in. Call after the
  // list changed.
  void close_disallowed_clients();

  [[nodiscard]] std::size_t active_ws_client_count() const;
  [[nodiscard]] std::vector<ws::systems::transport::ClientConnectionSummary>
  client_summaries() const;
  [[nodiscard]] std::uint64_t total_http_requests() const noexcept;
  // TCP connections that count against the limits, WebSockets included.
  [[nodiscard]] std::size_t open_connections() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace ws::details::transport

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_BEAST_SERVER_H_
