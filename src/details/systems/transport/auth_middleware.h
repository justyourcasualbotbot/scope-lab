#ifndef SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_AUTH_MIDDLEWARE_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_AUTH_MIDDLEWARE_H_

#include <systems/transport/transport_types.h>

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace ws::details::transport {

using ClockNowFn = std::function<std::chrono::steady_clock::time_point()>;

enum class RequestChannel : std::uint8_t {
  Uds,
  Http,
  Https,
};

struct AuthRequestMeta {
  RequestChannel channel = RequestChannel::Http;
  std::string_view method;
  std::string_view path;
  std::string_view remote_ip;
  std::string_view host_header;
  std::string_view origin_header;
  std::string_view authorization_header;
  bool is_public_boot_route = false;
  bool require_uds_or_bearer = false;
};

struct WsTicket {
  std::string ticket;
  std::uint32_t expires_in_s = 30;
  std::int64_t expires_at_ns = 0;
  bool single_use = true;

  [[nodiscard]] bool operator==(const WsTicket&) const = default;
};

// Validates TransportSettings + resolved API token with fail-closed startup
// rules (docs/api_projection.md §1):
//   - Rejects TransportMode::RelayClient with UnsupportedTransportMode.
//   - Rejects TransportMode::Lan unless resolved_api_token is non-empty AND
//     either (tls_enabled with cert+key paths) or behind_tls_proxy is set.
//   - Rejects non-loopback bind_host in TransportMode::Local.
//   - Parses and validates every IPv4/IPv6 entry in allowed_cidrs.
//   - Validates ws_ticket_ttl_s, heartbeat bounds, and max_request_body_bytes.
[[nodiscard]] ws::systems::transport::TransportResult<void>
validate_transport_security_config(
    const ws::systems::transport::TransportSettings& settings,
    std::string_view resolved_api_token);

// Transport-agnostic, zero-socket authentication, CIDR, Host/Origin, and
// single-use CSPRNG ws-ticket middleware. Thread-safe across concurrent HTTP
// and WebSocket upgrade calls as well as hot-reload policy updates.
class AuthMiddleware {
 public:
  [[nodiscard]] static ws::systems::transport::TransportResult<AuthMiddleware>
  create(const ws::systems::transport::TransportSettings& settings,
         std::string resolved_api_token, std::uint16_t bound_http_port = 0,
         ClockNowFn clock_now = {});

  ~AuthMiddleware();

  AuthMiddleware(const AuthMiddleware&) = delete;
  AuthMiddleware& operator=(const AuthMiddleware&) = delete;

  AuthMiddleware(AuthMiddleware&&) noexcept;
  AuthMiddleware& operator=(AuthMiddleware&&) noexcept;

  [[nodiscard]] bool auth_required() const noexcept;
  [[nodiscard]] ws::systems::transport::TransportMode mode() const noexcept;
  [[nodiscard]] std::uint16_t bound_http_port() const noexcept;

  // Whether allowed_cidrs lets this TCP peer connect at all.
  [[nodiscard]] bool peer_allowed(std::string_view remote_ip) const;

  // Updates the effective bound port once a listener binds an ephemeral port.
  void set_bound_http_port(std::uint16_t port);

  // Atomically validates and applies hot-swappable runtime security policy.
  [[nodiscard]] ws::systems::transport::TransportResult<void>
  update_runtime_policy(const std::vector<std::string>& allowed_cidrs,
                        const std::vector<std::string>& allowed_origins,
                        std::uint32_t ws_ticket_ttl_s);

  // Authorizes an HTTP/UDS request:
  //   - UDS bypasses CIDR, Host/Origin, and Bearer checks (POSIX 0660).
  //   - TCP enforces CIDR -> Host -> Origin -> Bearer (skipped for public boot
  //     routes such as GET /api/v1/ui-config and static SPA assets).
  [[nodiscard]] ws::systems::transport::TransportResult<void> authorize_http(
      const AuthRequestMeta& req) const;

  // Authorizes a WebSocket upgrade (/ws/stream):
  //   - UDS bypasses TCP checks.
  //   - TCP enforces CIDR -> Host -> Origin -> single-use ?ticket= consumption
  //     when auth_required() is true.
  [[nodiscard]] ws::systems::transport::TransportResult<void>
  authorize_ws_upgrade(const AuthRequestMeta& req, std::string_view ticket);

  // Issues a 32-byte CSPRNG single-use ws-ticket (hex-encoded, 64 chars) with
  // expiry computed from the configured clock and ws_ticket_ttl_s.
  [[nodiscard]] ws::systems::transport::TransportResult<WsTicket>
  issue_ws_ticket();

  // Validates and atomically consumes a single-use ws-ticket. Missing, expired,
  // or replayed tickets fail with TransportErrorCode::InvalidWsTicket.
  [[nodiscard]] ws::systems::transport::TransportResult<void> consume_ws_ticket(
      std::string_view ticket);

 private:
  struct State;
  explicit AuthMiddleware(std::unique_ptr<State> state) noexcept;

  std::unique_ptr<State> state_;
};

}  // namespace ws::details::transport

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_AUTH_MIDDLEWARE_H_
