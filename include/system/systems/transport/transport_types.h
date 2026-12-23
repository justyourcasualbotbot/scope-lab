#ifndef SCOPE_LAB_SYSTEM_SYSTEMS_TRANSPORT_TRANSPORT_TYPES_H_
#define SCOPE_LAB_SYSTEM_SYSTEMS_TRANSPORT_TRANSPORT_TYPES_H_

#include <ws/error/error.h>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ws::systems::transport {

// Transport domain error codes (1:1 with schemas/common.schema.json and
// docs/api_projection.md §5.5).
enum class TransportErrorCode : std::uint8_t {
  PortmapCollision,
  InvalidTransportConfig,
  UnsupportedTransportMode,
  BindFailed,
  Unauthorized,
  InvalidWsTicket,
  ForbiddenCidr,
  ForbiddenOrigin,
  BadRequest,
  RequestTimeout,
  NotFound,
};

using TransportError = ws::Error<TransportErrorCode>;

template <typename T>
using TransportResult = std::expected<T, TransportError>;

[[nodiscard]] constexpr std::string_view to_string(
    TransportErrorCode code) noexcept {
  switch (code) {
    case TransportErrorCode::PortmapCollision:
      return "PortmapCollision";
    case TransportErrorCode::InvalidTransportConfig:
      return "InvalidTransportConfig";
    case TransportErrorCode::UnsupportedTransportMode:
      return "UnsupportedTransportMode";
    case TransportErrorCode::BindFailed:
      return "BindFailed";
    case TransportErrorCode::Unauthorized:
      return "Unauthorized";
    case TransportErrorCode::InvalidWsTicket:
      return "InvalidWsTicket";
    case TransportErrorCode::ForbiddenCidr:
      return "ForbiddenCidr";
    case TransportErrorCode::ForbiddenOrigin:
      return "ForbiddenOrigin";
    case TransportErrorCode::BadRequest:
      return "BadRequest";
    case TransportErrorCode::RequestTimeout:
      return "RequestTimeout";
    case TransportErrorCode::NotFound:
      return "NotFound";
  }
  return "UnknownTransportErrorCode";
}

[[nodiscard]] inline std::string format_transport_error(
    const TransportError& error) {
  return ws::format_error(
      error, [](TransportErrorCode code) { return to_string(code); });
}

// Canonical 3-level wire error severity matching schemas/common.schema.json
// ApiError.severity ("recoverable" | "degraded" | "fatal").
enum class ApiErrorSeverity : std::uint8_t {
  Recoverable,
  Degraded,
  Fatal,
};

[[nodiscard]] constexpr std::string_view to_string(
    ApiErrorSeverity severity) noexcept {
  switch (severity) {
    case ApiErrorSeverity::Recoverable:
      return "recoverable";
    case ApiErrorSeverity::Degraded:
      return "degraded";
    case ApiErrorSeverity::Fatal:
      return "fatal";
  }
  return "unknown";
}

[[nodiscard]] constexpr ApiErrorSeverity transport_error_severity(
    TransportErrorCode code) noexcept {
  switch (code) {
    case TransportErrorCode::PortmapCollision:
    case TransportErrorCode::InvalidTransportConfig:
    case TransportErrorCode::UnsupportedTransportMode:
    case TransportErrorCode::BindFailed:
      return ApiErrorSeverity::Fatal;
    case TransportErrorCode::Unauthorized:
    case TransportErrorCode::InvalidWsTicket:
    case TransportErrorCode::ForbiddenCidr:
    case TransportErrorCode::ForbiddenOrigin:
    case TransportErrorCode::BadRequest:
    case TransportErrorCode::RequestTimeout:
    case TransportErrorCode::NotFound:
      return ApiErrorSeverity::Recoverable;
  }
  return ApiErrorSeverity::Fatal;
}

// HTTP status code mapping for TransportErrorCode per docs/api_projection.md
// §5.5. Returns 0 for non-HTTP fatal startup/lifecycle errors
// (PortmapCollision, InvalidTransportConfig, UnsupportedTransportMode,
// BindFailed).
[[nodiscard]] constexpr std::uint16_t transport_error_http_status(
    TransportErrorCode code) noexcept {
  switch (code) {
    case TransportErrorCode::PortmapCollision:
    case TransportErrorCode::InvalidTransportConfig:
    case TransportErrorCode::UnsupportedTransportMode:
    case TransportErrorCode::BindFailed:
      return 0;
    case TransportErrorCode::Unauthorized:
    case TransportErrorCode::InvalidWsTicket:
      return 401;
    case TransportErrorCode::ForbiddenCidr:
    case TransportErrorCode::ForbiddenOrigin:
      return 403;
    case TransportErrorCode::BadRequest:
      return 400;
    case TransportErrorCode::RequestTimeout:
      return 504;
    case TransportErrorCode::NotFound:
      return 404;
  }
  return 500;
}

// Transport exposure mode matching schemas/common.schema.json TransportMode.
enum class TransportMode : std::uint8_t {
  Local,
  Lan,
  RelayClient,
};

[[nodiscard]] constexpr std::string_view to_string(
    TransportMode mode) noexcept {
  switch (mode) {
    case TransportMode::Local:
      return "local";
    case TransportMode::Lan:
      return "lan";
    case TransportMode::RelayClient:
      return "relay_client";
  }
  return "unknown";
}

[[nodiscard]] constexpr std::optional<TransportMode> parse_transport_mode(
    std::string_view mode) noexcept {
  if (mode == "local") {
    return TransportMode::Local;
  }
  if (mode == "lan") {
    return TransportMode::Lan;
  }
  if (mode == "relay_client") {
    return TransportMode::RelayClient;
  }
  return std::nullopt;
}

// Active TransportSystem configuration matching all 18 defaults in
// config/systems/transport.json.
struct TransportSettings {
  std::string node_id;
  TransportMode mode = TransportMode::Local;
  std::string bind_host{"127.0.0.1"};
  std::uint16_t http_port = 20700;
  std::string uds_path{"/run/scoped/scoped.sock"};
  std::string uds_mode{"0660"};
  bool tls_enabled = false;
  std::string tls_cert_path;
  std::string tls_key_path;
  bool behind_tls_proxy = false;
  std::string auth_token_env{"SCOPED_API_TOKEN"};
  std::uint32_t ws_ticket_ttl_s = 30;
  std::vector<std::string> allowed_cidrs;
  std::vector<std::string> allowed_origins{
      "http://127.0.0.1:20700",
      "http://localhost:20700",
      "http://127.0.0.1:20710",
      "http://localhost:20710",
  };
  std::uint32_t ws_heartbeat_interval_s = 15;
  std::uint32_t ws_heartbeat_timeout_s = 30;
  std::string ui_dist_dir{"ui/dist"};
  std::uint64_t max_request_body_bytes = 1048576;

  [[nodiscard]] bool operator==(const TransportSettings&) const = default;
};

// Bound listener endpoints and effective security posture reported by
// TransportSystem once started.
struct TransportEndpointInfo {
  std::string node_id;
  TransportMode mode = TransportMode::Local;
  std::string bind_host;
  std::uint16_t bound_http_port = 0;
  bool tcp_listening = false;
  bool tls_enabled = false;
  bool behind_tls_proxy = false;
  bool auth_required = false;
  bool uds_listening = false;
  std::string resolved_uds_path;
  bool portmap_claimed = false;

  [[nodiscard]] bool operator==(const TransportEndpointInfo&) const = default;
};

// Per-WebSocket client telemetry snapshot.
struct ClientConnectionSummary {
  std::string ws_client_id;
  std::string remote_address;
  std::int64_t connected_at_ns = 0;
  std::int64_t last_pong_ns = 0;
  std::uint64_t frames_sent = 0;
  std::uint64_t frames_dropped = 0;
  bool authenticated = false;

  [[nodiscard]] bool operator==(const ClientConnectionSummary&) const = default;
};

// Aggregated live status snapshot for TransportSystem.
struct TransportStatusSnapshot {
  TransportEndpointInfo endpoint;
  std::size_t active_ws_clients = 0;
  std::vector<ClientConnectionSummary> clients;
  std::uint64_t total_http_requests = 0;
  std::uint64_t total_uds_requests = 0;

  [[nodiscard]] bool operator==(const TransportStatusSnapshot&) const = default;
};

// ---------------------------------------------------------------------------
// TransportSystem bus requests (each declares its exact Response type)
// ---------------------------------------------------------------------------

struct GetTransportStatus {
  using Response = TransportStatusSnapshot;

  [[nodiscard]] bool operator==(const GetTransportStatus&) const = default;
};

// ---------------------------------------------------------------------------
// TransportSystem bus events
// ---------------------------------------------------------------------------

struct TransportStarted {
  TransportEndpointInfo endpoint;
  std::int64_t timestamp_ns = 0;

  [[nodiscard]] bool operator==(const TransportStarted&) const = default;
};

struct TransportClientConnected {
  std::string ws_client_id;
  std::string remote_address;
  std::int64_t timestamp_ns = 0;

  [[nodiscard]] bool operator==(const TransportClientConnected&) const =
      default;
};

struct TransportClientDisconnected {
  std::string ws_client_id;
  std::string reason;
  std::int64_t timestamp_ns = 0;

  [[nodiscard]] bool operator==(const TransportClientDisconnected&) const =
      default;
};

}  // namespace ws::systems::transport

#endif  // SCOPE_LAB_SYSTEM_SYSTEMS_TRANSPORT_TRANSPORT_TYPES_H_
