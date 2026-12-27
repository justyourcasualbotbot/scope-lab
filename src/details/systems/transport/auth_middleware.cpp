#include "details/systems/transport/auth_middleware.h"

#include <arpa/inet.h>
#include <openssl/crypto.h>
#include <openssl/rand.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "details/common/string_helpers.h"

namespace ws::details::transport {

namespace {

using ws::details::common::trim_ascii;
using ws::systems::transport::TransportError;
using ws::systems::transport::TransportErrorCode;
using ws::systems::transport::TransportMode;
using ws::systems::transport::TransportResult;
using ws::systems::transport::TransportSettings;

constexpr std::uint32_t kMinWsTicketTtlS = 5;
constexpr std::uint32_t kMaxWsTicketTtlS = 300;
constexpr std::uint64_t kMinMaxRequestBodyBytes = 1024;
constexpr std::size_t kTicketRandomBytes = 32;
constexpr std::size_t kMaxPendingTickets = 1024;

[[nodiscard]] TransportError make_auth_error(TransportErrorCode code,
                                             std::string message) {
  return ws::make_error(code, std::move(message), std::string("transport"));
}

[[nodiscard]] std::string to_ascii_lower(std::string_view sv) {
  std::string out;
  out.reserve(sv.size());
  for (const char ch : sv) {
    if (ch >= 'A' && ch <= 'Z') {
      out.push_back(static_cast<char>(ch - 'A' + 'a'));
    } else {
      out.push_back(ch);
    }
  }
  return out;
}

[[nodiscard]] std::string strip_brackets(std::string_view host) {
  if (host.size() >= 2 && host.front() == '[' && host.back() == ']') {
    return std::string(host.substr(1, host.size() - 2));
  }
  return std::string(host);
}

[[nodiscard]] bool is_loopback_host(std::string_view host) {
  const std::string normalized =
      to_ascii_lower(strip_brackets(trim_ascii(host)));
  return normalized == "127.0.0.1" || normalized == "::1" ||
         normalized == "localhost";
}

[[nodiscard]] bool is_wildcard_bind_host(std::string_view host) {
  const std::string normalized =
      to_ascii_lower(strip_brackets(trim_ascii(host)));
  return normalized == "0.0.0.0" || normalized == "::" || normalized.empty();
}

struct ParsedCidr {
  bool is_ipv6 = false;
  std::array<std::uint8_t, 16> network{};
  std::uint8_t prefix_len = 0;
};

[[nodiscard]] std::optional<ParsedCidr> parse_cidr(std::string_view raw) {
  const std::string_view trimmed = trim_ascii(raw);
  const std::size_t slash = trimmed.find('/');
  if (slash == std::string_view::npos || slash == 0 ||
      slash + 1 >= trimmed.size()) {
    return std::nullopt;
  }
  const std::string addr_str = strip_brackets(trimmed.substr(0, slash));
  const std::string_view prefix_str = trimmed.substr(slash + 1);

  std::uint32_t prefix = 0;
  const char* begin = prefix_str.data();
  const char* end = begin + prefix_str.size();
  const auto [ptr, ec] = std::from_chars(begin, end, prefix);
  if (ec != std::errc{} || ptr != end) {
    return std::nullopt;
  }

  ParsedCidr out;
  std::array<std::uint8_t, 4> v4{};
  if (::inet_pton(AF_INET, addr_str.c_str(), v4.data()) == 1) {
    if (prefix > 32U) {
      return std::nullopt;
    }
    out.is_ipv6 = false;
    out.prefix_len = static_cast<std::uint8_t>(prefix);
    std::memcpy(out.network.data(), v4.data(), 4U);
    return out;
  }

  std::array<std::uint8_t, 16> v6{};
  if (::inet_pton(AF_INET6, addr_str.c_str(), v6.data()) == 1) {
    if (prefix > 128U) {
      return std::nullopt;
    }
    out.is_ipv6 = true;
    out.prefix_len = static_cast<std::uint8_t>(prefix);
    out.network = v6;
    return out;
  }

  return std::nullopt;
}

[[nodiscard]] bool bits_match(const std::uint8_t* lhs, const std::uint8_t* rhs,
                              std::uint8_t prefix_len) noexcept {
  const std::size_t full_bytes = prefix_len / 8U;
  const auto rem_bits = static_cast<std::uint8_t>(prefix_len % 8U);
  for (std::size_t i = 0; i < full_bytes; ++i) {
    if (lhs[i] != rhs[i]) {
      return false;
    }
  }
  if (rem_bits > 0U) {
    const auto mask = static_cast<std::uint8_t>(0xFFU << (8U - rem_bits));
    if ((lhs[full_bytes] & mask) != (rhs[full_bytes] & mask)) {
      return false;
    }
  }
  return true;
}

[[nodiscard]] bool is_ipv4_mapped_v6(
    const std::array<std::uint8_t, 16>& v6) noexcept {
  for (std::size_t i = 0; i < 10; ++i) {
    if (v6[i] != 0U) {
      return false;
    }
  }
  return v6[10] == 0xFFU && v6[11] == 0xFFU;
}

struct ParsedIpAddress {
  bool is_ipv6 = false;
  bool has_mapped_v4 = false;
  std::array<std::uint8_t, 16> v6{};
  std::array<std::uint8_t, 4> v4{};
};

[[nodiscard]] std::optional<ParsedIpAddress> parse_ip_address(
    std::string_view raw) {
  std::string_view trimmed = trim_ascii(raw);
  if (trimmed.empty()) {
    return std::nullopt;
  }
  if (trimmed.front() == '[' && trimmed.back() == ']') {
    trimmed = trimmed.substr(1, trimmed.size() - 2);
  }
  // Strip optional IPv6 scope identifier (e.g. "fe80::1%eth0").
  if (const std::size_t pct = trimmed.find('%');
      pct != std::string_view::npos) {
    trimmed = trimmed.substr(0, pct);
  }
  const std::string addr_str(trimmed);

  ParsedIpAddress out;
  if (::inet_pton(AF_INET, addr_str.c_str(), out.v4.data()) == 1) {
    out.is_ipv6 = false;
    return out;
  }
  if (::inet_pton(AF_INET6, addr_str.c_str(), out.v6.data()) == 1) {
    out.is_ipv6 = true;
    if (is_ipv4_mapped_v6(out.v6)) {
      out.has_mapped_v4 = true;
      std::memcpy(out.v4.data(), out.v6.data() + 12, 4U);
    }
    return out;
  }
  return std::nullopt;
}

[[nodiscard]] bool ip_matches_cidr(const ParsedIpAddress& ip,
                                   const ParsedCidr& cidr) noexcept {
  if (!cidr.is_ipv6) {
    if (!ip.is_ipv6 || ip.has_mapped_v4) {
      return bits_match(ip.v4.data(), cidr.network.data(), cidr.prefix_len);
    }
    return false;
  }
  if (ip.is_ipv6 && !ip.has_mapped_v4) {
    return bits_match(ip.v6.data(), cidr.network.data(), cidr.prefix_len);
  }
  // Allow plain IPv4 and IPv4-mapped IPv6 peers to match only explicit
  // ::ffff:a.b.c.d/prefix (>= 96) CIDRs, never non-mapped IPv6 CIDRs.
  if (cidr.prefix_len < 96U || !is_ipv4_mapped_v6(cidr.network)) {
    return false;
  }
  std::array<std::uint8_t, 16> mapped{};
  mapped[10] = 0xFFU;
  mapped[11] = 0xFFU;
  std::memcpy(mapped.data() + 12, ip.v4.data(), 4U);
  return bits_match(mapped.data(), cidr.network.data(), cidr.prefix_len);
}

struct ParsedHostPort {
  std::string host;  // lowercased, brackets stripped for IPv6
  std::optional<std::uint16_t> port;
};

[[nodiscard]] std::optional<std::uint16_t> parse_port_str(std::string_view sv) {
  if (sv.empty()) {
    return std::nullopt;
  }
  std::uint32_t value = 0;
  const char* begin = sv.data();
  const char* end = begin + sv.size();
  const auto [ptr, ec] = std::from_chars(begin, end, value);
  if (ec != std::errc{} || ptr != end || value == 0U || value > 65535U) {
    return std::nullopt;
  }
  return static_cast<std::uint16_t>(value);
}

[[nodiscard]] std::optional<ParsedHostPort> parse_host_port(
    std::string_view raw) {
  const std::string_view trimmed = trim_ascii(raw);
  if (trimmed.empty()) {
    return std::nullopt;
  }
  // Reject whitespace or path/userinfo injection in Host/Origin authority.
  for (const char ch : trimmed) {
    if (ch <= 0x20 || ch == '/' || ch == '@' || ch == '?' || ch == '#') {
      return std::nullopt;
    }
  }

  ParsedHostPort out;
  if (trimmed.front() == '[') {
    const std::size_t close = trimmed.find(']');
    if (close == std::string_view::npos || close == 1U) {
      return std::nullopt;
    }
    out.host = to_ascii_lower(trimmed.substr(1, close - 1));
    if (close + 1 < trimmed.size()) {
      if (trimmed[close + 1] != ':') {
        return std::nullopt;
      }
      auto parsed_port = parse_port_str(trimmed.substr(close + 2));
      if (!parsed_port.has_value()) {
        return std::nullopt;
      }
      out.port = parsed_port;
    }
    return out;
  }

  const std::size_t first_colon = trimmed.find(':');
  const std::size_t last_colon = trimmed.rfind(':');
  if (first_colon != std::string_view::npos && first_colon == last_colon) {
    if (first_colon == 0U) {
      return std::nullopt;
    }
    auto parsed_port = parse_port_str(trimmed.substr(first_colon + 1));
    if (!parsed_port.has_value()) {
      return std::nullopt;
    }
    out.host = to_ascii_lower(trimmed.substr(0, first_colon));
    out.port = parsed_port;
    return out;
  }
  if (first_colon != std::string_view::npos) {
    // Unbracketed IPv6 literal without port.
    out.host = to_ascii_lower(trimmed);
    return out;
  }

  out.host = to_ascii_lower(trimmed);
  return out;
}

struct ParsedOrigin {
  std::string scheme;  // lowercased ("http" or "https")
  std::string host;    // lowercased, brackets stripped
  std::optional<std::uint16_t> port;

  [[nodiscard]] bool operator==(const ParsedOrigin&) const = default;
};

[[nodiscard]] std::optional<ParsedOrigin> parse_origin(std::string_view raw) {
  const std::string_view trimmed = trim_ascii(raw);
  const std::size_t sep = trimmed.find("://");
  if (sep == std::string_view::npos || sep == 0U) {
    return std::nullopt;
  }
  std::string scheme = to_ascii_lower(trimmed.substr(0, sep));
  if (scheme != "http" && scheme != "https") {
    return std::nullopt;
  }
  std::string_view rest = trimmed.substr(sep + 3U);
  if (!rest.empty() && rest.back() == '/') {
    // Disallow paths in Origin headers per RFC 6454.
    return std::nullopt;
  }
  auto authority = parse_host_port(rest);
  if (!authority.has_value() || authority->host.empty()) {
    return std::nullopt;
  }
  return ParsedOrigin{
      .scheme = std::move(scheme),
      .host = std::move(authority->host),
      .port = authority->port,
  };
}

[[nodiscard]] TransportResult<std::vector<ParsedCidr>> parse_cidr_list(
    const std::vector<std::string>& raw_cidrs) {
  std::vector<ParsedCidr> parsed;
  parsed.reserve(raw_cidrs.size());
  for (const auto& entry : raw_cidrs) {
    auto cidr = parse_cidr(entry);
    if (!cidr.has_value()) {
      return std::unexpected(make_auth_error(
          TransportErrorCode::InvalidTransportConfig,
          "Malformed CIDR entry in allowed_cidrs: '" + entry + "'"));
    }
    parsed.push_back(*cidr);
  }
  return parsed;
}

[[nodiscard]] TransportResult<std::vector<ParsedOrigin>> parse_origin_list(
    const std::vector<std::string>& raw_origins) {
  std::vector<ParsedOrigin> parsed;
  parsed.reserve(raw_origins.size());
  for (const auto& entry : raw_origins) {
    auto origin = parse_origin(entry);
    if (!origin.has_value()) {
      return std::unexpected(make_auth_error(
          TransportErrorCode::InvalidTransportConfig,
          "Malformed Origin entry in allowed_origins: '" + entry + "'"));
    }
    parsed.push_back(std::move(*origin));
  }
  return parsed;
}

[[nodiscard]] bool constant_time_equal(std::string_view lhs,
                                       std::string_view rhs) noexcept {
  if (lhs.size() != rhs.size()) {
    return false;
  }
  if (lhs.empty()) {
    return true;
  }
  return ::CRYPTO_memcmp(lhs.data(), rhs.data(), lhs.size()) == 0;
}

[[nodiscard]] std::string hex_encode(
    const std::array<std::uint8_t, kTicketRandomBytes>& bytes) {
  static constexpr std::array<char, 16> kHexDigits = {
      '0', '1', '2', '3', '4', '5', '6', '7',
      '8', '9', 'a', 'b', 'c', 'd', 'e', 'f',
  };
  std::string out;
  out.reserve(bytes.size() * 2U);
  for (const std::uint8_t byte : bytes) {
    out.push_back(kHexDigits[(byte >> 4U) & 0x0FU]);
    out.push_back(kHexDigits[byte & 0x0FU]);
  }
  return out;
}

struct StoredTicket {
  std::string token;
  std::chrono::steady_clock::time_point expires_at;
};

}  // namespace

struct AuthMiddleware::State {
  TransportMode mode = TransportMode::Local;
  std::string bind_host;
  std::uint16_t configured_http_port = 20700;
  bool tls_enabled = false;
  bool behind_tls_proxy = false;
  std::string api_token;
  ClockNowFn clock_now;
  std::chrono::steady_clock::time_point base_steady;
  std::int64_t base_wall_ns = 0;

  mutable std::mutex mutex;
  std::uint16_t bound_http_port = 0;
  std::uint32_t ws_ticket_ttl_s = 30;
  std::vector<ParsedCidr> allowed_cidrs;
  std::vector<ParsedOrigin> allowed_origins;
  std::vector<StoredTicket> tickets;

  [[nodiscard]] std::chrono::steady_clock::time_point now() const {
    return clock_now ? clock_now() : std::chrono::steady_clock::now();
  }

  [[nodiscard]] bool auth_required_unlocked() const noexcept {
    return mode == TransportMode::Lan || !api_token.empty();
  }

  void purge_expired_tickets_locked(
      std::chrono::steady_clock::time_point now_tp) {
    std::erase_if(tickets, [now_tp](const StoredTicket& entry) {
      return now_tp >= entry.expires_at;
    });
  }

  [[nodiscard]] TransportResult<void> check_cidr_locked(
      std::string_view remote_ip) const {
    if (allowed_cidrs.empty()) {
      return {};
    }
    const auto parsed_ip = parse_ip_address(remote_ip);
    if (!parsed_ip.has_value()) {
      return std::unexpected(
          make_auth_error(TransportErrorCode::ForbiddenCidr,
                          "Peer IP address is missing or invalid for CIDR "
                          "allowlist check"));
    }
    for (const auto& cidr : allowed_cidrs) {
      if (ip_matches_cidr(*parsed_ip, cidr)) {
        return {};
      }
    }
    return std::unexpected(make_auth_error(
        TransportErrorCode::ForbiddenCidr,
        "Peer IP '" + std::string(remote_ip) + "' is outside allowed_cidrs"));
  }

  [[nodiscard]] bool is_allowed_host_locked(
      const ParsedHostPort& host_port) const {
    if (mode == TransportMode::Local) {
      if (is_loopback_host(host_port.host)) {
        return true;
      }
    } else if (!is_wildcard_bind_host(bind_host)) {
      if (host_port.host == to_ascii_lower(strip_brackets(bind_host))) {
        return true;
      }
    }
    for (const auto& origin : allowed_origins) {
      if (origin.host == host_port.host) {
        return true;
      }
    }
    if (mode == TransportMode::Lan && is_wildcard_bind_host(bind_host) &&
        allowed_origins.empty()) {
      // Wildcard LAN bind with no explicit origin list still rejects arbitrary
      // DNS names while allowing direct IP literals and loopback.
      return parse_ip_address(host_port.host).has_value() ||
             is_loopback_host(host_port.host);
    }
    return false;
  }

  // Returns the accepted address, which check_origin_locked() relies on.
  [[nodiscard]] TransportResult<ParsedHostPort> check_host_locked(
      std::string_view host_header) const {
    auto parsed = parse_host_port(host_header);
    if (!parsed.has_value() || parsed->host.empty()) {
      return std::unexpected(
          make_auth_error(TransportErrorCode::ForbiddenOrigin,
                          "Missing or malformed Host header on TCP request"));
    }
    if (!is_allowed_host_locked(*parsed)) {
      return std::unexpected(
          make_auth_error(TransportErrorCode::ForbiddenOrigin,
                          "Disallowed Host header: '" +
                              std::string(trim_ascii(host_header)) + "'"));
    }
    return std::move(*parsed);
  }

  // True when the page came from the very address this request was sent to, for
  // example through a forwarded port. Only safe with a Host that passed
  // check_host_locked(): DNS rebinding makes a foreign page look same-origin.
  // Host names no scheme, so it follows from how browsers reach this daemon.
  [[nodiscard]] bool is_same_origin(const ParsedOrigin& origin,
                                    const ParsedHostPort& accepted_host) const {
    const bool https = tls_enabled || behind_tls_proxy;
    const std::uint16_t default_port = https ? 443U : 80U;
    return origin.scheme == (https ? "https" : "http") &&
           origin.host == accepted_host.host &&
           origin.port.value_or(default_port) ==
               accepted_host.port.value_or(default_port);
  }

  [[nodiscard]] bool matches_ephemeral_local_origin_locked(
      const ParsedOrigin& origin) const {
    if (mode != TransportMode::Local || bound_http_port == 0U) {
      return false;
    }
    const std::string_view expected_scheme = tls_enabled ? "https" : "http";
    if (origin.scheme != expected_scheme || !is_loopback_host(origin.host)) {
      return false;
    }
    if (!origin.port.has_value() || *origin.port != bound_http_port) {
      return false;
    }
    return configured_http_port == 0U ||
           configured_http_port == bound_http_port;
  }

  [[nodiscard]] TransportResult<void> check_origin_locked(
      std::string_view origin_header,
      const ParsedHostPort& accepted_host) const {
    const std::string_view trimmed = trim_ascii(origin_header);
    if (trimmed.empty()) {
      return {};
    }
    const auto parsed = parse_origin(trimmed);
    if (!parsed.has_value()) {
      return std::unexpected(make_auth_error(
          TransportErrorCode::ForbiddenOrigin,
          "Malformed Origin header: '" + std::string(trimmed) + "'"));
    }
    for (const auto& allowed : allowed_origins) {
      if (allowed == *parsed) {
        return {};
      }
    }
    if (is_same_origin(*parsed, accepted_host) ||
        matches_ephemeral_local_origin_locked(*parsed)) {
      return {};
    }
    return std::unexpected(make_auth_error(
        TransportErrorCode::ForbiddenOrigin,
        "Origin '" + std::string(trimmed) + "' is not in allowed_origins"));
  }

  [[nodiscard]] TransportResult<void> check_bearer_locked(
      std::string_view authorization_header) const {
    constexpr std::string_view kBearerPrefix = "Bearer ";
    if (api_token.empty()) {
      return std::unexpected(make_auth_error(
          TransportErrorCode::Unauthorized,
          "This request needs the local Unix socket, or a daemon started "
          "with SCOPED_API_TOKEN"));
    }
    if (!authorization_header.starts_with(kBearerPrefix)) {
      return std::unexpected(
          make_auth_error(TransportErrorCode::Unauthorized,
                          "Missing or invalid Authorization: Bearer token"));
    }
    const std::string_view presented =
        authorization_header.substr(kBearerPrefix.size());
    if (presented.empty() || !constant_time_equal(presented, api_token)) {
      return std::unexpected(
          make_auth_error(TransportErrorCode::Unauthorized,
                          "Invalid Authorization: Bearer token"));
    }
    return {};
  }
};

TransportResult<void> validate_transport_security_config(
    const TransportSettings& settings, std::string_view resolved_api_token) {
  if (settings.mode == TransportMode::RelayClient) {
    return std::unexpected(make_auth_error(
        TransportErrorCode::UnsupportedTransportMode,
        "Transport mode 'relay_client' is not supported in MVP (use 'local' "
        "or 'lan')"));
  }

  if (settings.ws_ticket_ttl_s < kMinWsTicketTtlS ||
      settings.ws_ticket_ttl_s > kMaxWsTicketTtlS) {
    return std::unexpected(
        make_auth_error(TransportErrorCode::InvalidTransportConfig,
                        "ws_ticket_ttl_s must be in range [5, 300]"));
  }

  if (settings.ws_heartbeat_interval_s < 1U) {
    return std::unexpected(
        make_auth_error(TransportErrorCode::InvalidTransportConfig,
                        "ws_heartbeat_interval_s must be >= 1"));
  }

  if (settings.ws_heartbeat_timeout_s <= settings.ws_heartbeat_interval_s) {
    return std::unexpected(make_auth_error(
        TransportErrorCode::InvalidTransportConfig,
        "ws_heartbeat_timeout_s must be greater than ws_heartbeat_interval_s"));
  }

  if (settings.max_request_body_bytes < kMinMaxRequestBodyBytes) {
    return std::unexpected(
        make_auth_error(TransportErrorCode::InvalidTransportConfig,
                        "max_request_body_bytes must be >= 1024"));
  }

  if (settings.tls_enabled) {
    if (trim_ascii(settings.tls_cert_path).empty() ||
        trim_ascii(settings.tls_key_path).empty()) {
      return std::unexpected(make_auth_error(
          TransportErrorCode::InvalidTransportConfig,
          "tls_enabled requires non-empty tls_cert_path and tls_key_path"));
    }
  }

  if (settings.mode == TransportMode::Local) {
    if (!is_loopback_host(settings.bind_host)) {
      return std::unexpected(make_auth_error(
          TransportErrorCode::InvalidTransportConfig,
          "Transport mode 'local' only allows loopback bind_host "
          "('127.0.0.1', '::1', or 'localhost'); got '" +
              settings.bind_host + "'"));
    }
  } else if (settings.mode == TransportMode::Lan) {
    if (trim_ascii(resolved_api_token).empty()) {
      return std::unexpected(make_auth_error(
          TransportErrorCode::InvalidTransportConfig,
          "Transport mode 'lan' requires an API token: set SCOPED_API_TOKEN"));
    }
    const bool has_tls = settings.tls_enabled &&
                         !trim_ascii(settings.tls_cert_path).empty() &&
                         !trim_ascii(settings.tls_key_path).empty();
    if (!has_tls && !settings.behind_tls_proxy) {
      return std::unexpected(make_auth_error(
          TransportErrorCode::InvalidTransportConfig,
          "Transport mode 'lan' requires either tls_enabled with cert/key "
          "paths or behind_tls_proxy=true (fail-closed)"));
    }
  }

  if (auto cidrs = parse_cidr_list(settings.allowed_cidrs);
      !cidrs.has_value()) {
    return std::unexpected(std::move(cidrs.error()));
  }

  if (auto origins = parse_origin_list(settings.allowed_origins);
      !origins.has_value()) {
    return std::unexpected(std::move(origins.error()));
  }

  return {};
}

AuthMiddleware::AuthMiddleware(std::unique_ptr<State> state) noexcept
    : state_(std::move(state)) {}

AuthMiddleware::~AuthMiddleware() = default;

AuthMiddleware::AuthMiddleware(AuthMiddleware&&) noexcept = default;
AuthMiddleware& AuthMiddleware::operator=(AuthMiddleware&&) noexcept = default;

TransportResult<AuthMiddleware> AuthMiddleware::create(
    const TransportSettings& settings, std::string resolved_api_token,
    std::uint16_t bound_http_port, ClockNowFn clock_now) {
  if (auto valid =
          validate_transport_security_config(settings, resolved_api_token);
      !valid.has_value()) {
    return std::unexpected(std::move(valid.error()));
  }

  auto cidrs = parse_cidr_list(settings.allowed_cidrs);
  if (!cidrs.has_value()) {
    return std::unexpected(std::move(cidrs.error()));
  }
  auto origins = parse_origin_list(settings.allowed_origins);
  if (!origins.has_value()) {
    return std::unexpected(std::move(origins.error()));
  }

  auto state = std::make_unique<State>();
  state->mode = settings.mode;
  state->bind_host = settings.bind_host;
  state->configured_http_port = settings.http_port;
  state->tls_enabled = settings.tls_enabled;
  state->behind_tls_proxy = settings.behind_tls_proxy;
  state->api_token = std::move(resolved_api_token);
  state->clock_now = std::move(clock_now);
  state->base_steady = state->now();
  const auto wall_now = std::chrono::system_clock::now().time_since_epoch();
  state->base_wall_ns = std::max<std::int64_t>(
      0,
      std::chrono::duration_cast<std::chrono::nanoseconds>(wall_now).count());
  state->bound_http_port =
      (bound_http_port != 0U) ? bound_http_port : settings.http_port;
  state->ws_ticket_ttl_s = settings.ws_ticket_ttl_s;
  state->allowed_cidrs = std::move(*cidrs);
  state->allowed_origins = std::move(*origins);

  return AuthMiddleware(std::move(state));
}

bool AuthMiddleware::auth_required() const noexcept {
  return state_ != nullptr && state_->auth_required_unlocked();
}

TransportMode AuthMiddleware::mode() const noexcept {
  return state_ != nullptr ? state_->mode : TransportMode::Local;
}

std::uint16_t AuthMiddleware::bound_http_port() const noexcept {
  if (state_ == nullptr) {
    return 0;
  }
  std::scoped_lock lk(state_->mutex);
  return state_->bound_http_port;
}

bool AuthMiddleware::peer_allowed(std::string_view remote_ip) const {
  if (state_ == nullptr) {
    return false;
  }
  std::scoped_lock lk(state_->mutex);
  return state_->check_cidr_locked(remote_ip).has_value();
}

void AuthMiddleware::set_bound_http_port(std::uint16_t port) {
  if (state_ == nullptr) {
    return;
  }
  std::scoped_lock lk(state_->mutex);
  state_->bound_http_port = port;
}

TransportResult<void> AuthMiddleware::update_runtime_policy(
    const std::vector<std::string>& allowed_cidrs,
    const std::vector<std::string>& allowed_origins,
    std::uint32_t ws_ticket_ttl_s) {
  if (state_ == nullptr) {
    return std::unexpected(
        make_auth_error(TransportErrorCode::InvalidTransportConfig,
                        "AuthMiddleware is moved-from"));
  }
  if (ws_ticket_ttl_s < kMinWsTicketTtlS ||
      ws_ticket_ttl_s > kMaxWsTicketTtlS) {
    return std::unexpected(
        make_auth_error(TransportErrorCode::InvalidTransportConfig,
                        "ws_ticket_ttl_s must be in range [5, 300]"));
  }
  auto parsed_cidrs = parse_cidr_list(allowed_cidrs);
  if (!parsed_cidrs.has_value()) {
    return std::unexpected(std::move(parsed_cidrs.error()));
  }
  auto parsed_origins = parse_origin_list(allowed_origins);
  if (!parsed_origins.has_value()) {
    return std::unexpected(std::move(parsed_origins.error()));
  }

  std::scoped_lock lk(state_->mutex);
  state_->allowed_cidrs = std::move(*parsed_cidrs);
  state_->allowed_origins = std::move(*parsed_origins);
  state_->ws_ticket_ttl_s = ws_ticket_ttl_s;
  return {};
}

TransportResult<void> AuthMiddleware::authorize_http(
    const AuthRequestMeta& req) const {
  if (state_ == nullptr) {
    return std::unexpected(make_auth_error(TransportErrorCode::Unauthorized,
                                           "AuthMiddleware is uninitialized"));
  }
  if (req.channel == RequestChannel::Uds) {
    return {};
  }

  std::scoped_lock lk(state_->mutex);
  if (auto r = state_->check_cidr_locked(req.remote_ip); !r.has_value()) {
    return r;
  }
  const auto host = state_->check_host_locked(req.host_header);
  if (!host.has_value()) {
    return std::unexpected(host.error());
  }
  if (auto r = state_->check_origin_locked(req.origin_header, *host);
      !r.has_value()) {
    return r;
  }
  if (!req.is_public_boot_route &&
      (state_->auth_required_unlocked() || req.require_uds_or_bearer)) {
    return state_->check_bearer_locked(req.authorization_header);
  }
  return {};
}

TransportResult<void> AuthMiddleware::authorize_ws_upgrade(
    const AuthRequestMeta& req, std::string_view ticket) {
  if (state_ == nullptr) {
    return std::unexpected(make_auth_error(TransportErrorCode::Unauthorized,
                                           "AuthMiddleware is uninitialized"));
  }
  if (req.channel == RequestChannel::Uds) {
    return {};
  }

  {
    std::scoped_lock lk(state_->mutex);
    if (auto r = state_->check_cidr_locked(req.remote_ip); !r.has_value()) {
      return r;
    }
    const auto host = state_->check_host_locked(req.host_header);
    if (!host.has_value()) {
      return std::unexpected(host.error());
    }
    if (auto r = state_->check_origin_locked(req.origin_header, *host);
        !r.has_value()) {
      return r;
    }
    if (!state_->auth_required_unlocked()) {
      return {};
    }
  }
  return consume_ws_ticket(ticket);
}

TransportResult<WsTicket> AuthMiddleware::issue_ws_ticket() {
  if (state_ == nullptr) {
    return std::unexpected(make_auth_error(TransportErrorCode::Unauthorized,
                                           "AuthMiddleware is uninitialized"));
  }

  std::array<std::uint8_t, kTicketRandomBytes> raw_bytes{};
  if (::RAND_bytes(raw_bytes.data(), static_cast<int>(raw_bytes.size())) != 1) {
    return std::unexpected(
        make_auth_error(TransportErrorCode::InvalidWsTicket,
                        "Failed to generate CSPRNG bytes for ws-ticket"));
  }
  std::string token = hex_encode(raw_bytes);

  std::scoped_lock lk(state_->mutex);
  const auto now_tp = state_->now();
  state_->purge_expired_tickets_locked(now_tp);

  if (state_->tickets.size() >= kMaxPendingTickets) {
    state_->tickets.erase(state_->tickets.begin());
  }

  const std::uint32_t ttl_s = state_->ws_ticket_ttl_s;
  const auto expires_steady = now_tp + std::chrono::seconds(ttl_s);
  state_->tickets.push_back(StoredTicket{
      .token = token,
      .expires_at = expires_steady,
  });

  const auto elapsed_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                              now_tp - state_->base_steady)
                              .count();
  const std::int64_t safe_elapsed_ns = std::max<std::int64_t>(0, elapsed_ns);
  const std::int64_t ttl_ns =
      static_cast<std::int64_t>(ttl_s) * 1'000'000'000LL;
  const std::int64_t expires_at_ns =
      state_->base_wall_ns + safe_elapsed_ns + ttl_ns;

  return WsTicket{
      .ticket = std::move(token),
      .expires_in_s = ttl_s,
      .expires_at_ns = expires_at_ns,
      .single_use = true,
  };
}

TransportResult<void> AuthMiddleware::consume_ws_ticket(
    std::string_view ticket) {
  if (state_ == nullptr) {
    return std::unexpected(make_auth_error(TransportErrorCode::InvalidWsTicket,
                                           "AuthMiddleware is uninitialized"));
  }
  if (ticket.empty()) {
    return std::unexpected(make_auth_error(TransportErrorCode::InvalidWsTicket,
                                           "Missing WebSocket upgrade ticket"));
  }

  std::scoped_lock lk(state_->mutex);
  const auto now_tp = state_->now();
  state_->purge_expired_tickets_locked(now_tp);

  std::optional<std::size_t> matched_index;
  for (std::size_t i = 0; i < state_->tickets.size(); ++i) {
    if (constant_time_equal(state_->tickets[i].token, ticket)) {
      matched_index = i;
    }
  }
  if (!matched_index.has_value()) {
    return std::unexpected(
        make_auth_error(TransportErrorCode::InvalidWsTicket,
                        "WebSocket upgrade ticket is invalid, expired, or "
                        "already consumed"));
  }

  state_->tickets.erase(state_->tickets.begin() +
                        static_cast<std::ptrdiff_t>(*matched_index));
  return {};
}

}  // namespace ws::details::transport
