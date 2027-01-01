// Idle, slow and unwanted connections over real sockets: who is turned away,
// how long a silent peer is kept, and that every place is given back.

#include <atomic>
#include <boost/beast/core/flat_buffer.hpp>
#include <boost/beast/websocket.hpp>
#include <catch2/catch_test_macros.hpp>
#include <new>
#include <string>
#include <thread>
#include <vector>

#include "details/systems/transport/http_listener.h"
#include "security/transport_server_fixture.h"

namespace {

using namespace scope_lab::test_support;
namespace websocket = boost::beast::websocket;

constexpr milliseconds kShortHeaderTimeout{500};

[[nodiscard]] dtx::BeastServerConfig tight_limits(std::size_t total,
                                                  std::size_t per_address) {
  dtx::BeastServerConfig cfg;
  cfg.limits.total = total;
  cfg.limits.per_address = per_address;
  cfg.limits.exempt_loopback = false;
  cfg.limits.reserved = 0;
  return cfg;
}

template <typename Stream>
[[nodiscard]] bool closed_at_once(asio::io_context& ioc, Stream& stream) {
  std::string got;
  return read_to_close(ioc, stream, got, milliseconds(2000)) && got.empty();
}

// Silent TCP clients from one address, once the server has taken them all.
void connect_silent(asio::io_context& ioc, const dtx::BeastServer& server,
                    std::vector<tcp::socket>& out, std::size_t count,
                    const char* from = "127.0.0.1") {
  const std::size_t before = server.open_connections();
  for (std::size_t i = 0; i < count; ++i) {
    out.push_back(connect_tcp(ioc, server.bound_port(), from));
  }
  REQUIRE(
      wait_for([&]() { return server.open_connections() == before + count; }));
}

[[nodiscard]] bool is_served(asio::io_context& ioc, std::uint16_t port,
                             const char* from = "127.0.0.1") {
  auto sock = connect_tcp(ioc, port, from);
  return is_complete_reply(exchange(ioc, sock), "404");
}

// Feeds `bytes` one at a time, never finishing, until the server hangs up.
template <typename Stream>
[[nodiscard]] milliseconds drip(asio::io_context& ioc, Stream& stream,
                                Clock::time_point t0, std::string_view bytes) {
  std::string got;
  for (std::size_t i = 0; since(t0) < milliseconds(5000); ++i) {
    boost::system::error_code ignored;
    asio::write(stream, asio::buffer(&bytes[i % bytes.size()], 1U), ignored);
    if (read_to_close(ioc, stream, got, milliseconds(100))) {
      break;
    }
  }
  return since(t0);
}

void check_cut_at_header_deadline(milliseconds lasted) {
  CHECK(lasted >= kShortHeaderTimeout - milliseconds(100));
  CHECK(lasted < kShortHeaderTimeout + milliseconds(1500));
}

constexpr std::string_view kEndlessHeader =
    "GET /api/v1/nope HTTP/1.1\r\nX-Slow: aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";

}  // namespace

TEST_CASE("Connections: silent peers at the limit leave others served",
          "[security][transport]") {
  const ServerFixture fx;
  auto server = fx.serve_tcp(tight_limits(8, 3));
  auto uds = fx.serve_uds({});
  const std::uint16_t port = server->bound_port();
  asio::io_context ioc;
  std::vector<tcp::socket> silent;

  // Per address.
  connect_silent(ioc, *server, silent, 3, "127.0.0.2");
  auto fourth = connect_tcp(ioc, port, "127.0.0.2");
  CHECK(closed_at_once(ioc, fourth));
  const auto t0 = Clock::now();
  CHECK(is_served(ioc, port, "127.0.0.3"));
  CHECK(since(t0) < milliseconds(1000));
  REQUIRE(wait_for([&]() { return server->open_connections() == 3U; }));

  // In total, which the Unix socket does not share.
  connect_silent(ioc, *server, silent, 3, "127.0.0.3");
  connect_silent(ioc, *server, silent, 2, "127.0.0.4");
  auto ninth = connect_tcp(ioc, port, "127.0.0.5");
  CHECK(closed_at_once(ioc, ninth));
  auto local_client = connect_uds(ioc, fx.socket_path());
  CHECK(is_complete_reply(exchange(ioc, local_client), "404"));
  CHECK(server->open_connections() == 8U);

  // Every place comes back.
  silent.clear();
  REQUIRE(wait_for([&]() { return server->open_connections() == 0U; }));
  connect_silent(ioc, *server, silent, 3, "127.0.0.2");
}

TEST_CASE("Connections: loopback and proxied peers have no address limit",
          "[security][transport]") {
  const ServerFixture fx;
  asio::io_context ioc;

  auto exempt_cfg = tight_limits(16, 1);
  exempt_cfg.limits.exempt_loopback = true;
  auto tunnel = fx.serve_tcp(exempt_cfg);
  std::vector<tcp::socket> from_tunnel;
  connect_silent(ioc, *tunnel, from_tunnel, 3);
  CHECK(is_served(ioc, tunnel->bound_port()));

  auto proxy_cfg = tight_limits(16, 1);
  proxy_cfg.behind_tls_proxy = true;
  proxy_cfg.limits.reserved = 15;  // Nothing is reserved behind a proxy.
  auto proxied = fx.serve_tcp(proxy_cfg);
  std::vector<tcp::socket> from_proxy;
  connect_silent(ioc, *proxied, from_proxy, 3, "127.0.0.2");
  CHECK(is_served(ioc, proxied->bound_port(), "127.0.0.2"));
}

TEST_CASE("Connections: counted peers leave places for loopback",
          "[security][transport]") {
  CHECK(dtx::ConnectionLimits{}.reserved == 64U);
  // A peer without an address to count under is loopback.
  dtx::ConnectionLimiter limiter(8, 3, 4);
  std::vector<dtx::ConnectionSlot> held;
  const auto take = [&](const char* peer) {
    auto slot = limiter.acquire(peer);
    if (slot.has_value()) {
      held.push_back(std::move(*slot));
    }
    return slot.has_value();
  };
  for (const char* peer : {"10.0.0.1", "10.0.0.1", "10.0.0.1", "10.0.0.2"}) {
    CHECK(take(peer));
  }
  CHECK(!take("10.0.0.2"));
  CHECK(!take("10.0.0.3"));
  for (int i = 0; i < 4; ++i) {
    CHECK(take(""));
  }
  CHECK(!take(""));
  held.clear();
  CHECK(limiter.open() == 0U);
  CHECK(take("10.0.0.3"));
}

TEST_CASE("Connections: the server keeps the reserved places free",
          "[security][transport]") {
  const ServerFixture fx;
  auto cfg = tight_limits(8, 3);
  cfg.limits.reserved = 4;
  auto server = fx.serve_tcp(cfg);
  asio::io_context ioc;
  std::vector<tcp::socket> silent;
  connect_silent(ioc, *server, silent, 3, "127.0.0.2");
  connect_silent(ioc, *server, silent, 1, "127.0.0.3");
  auto fifth = connect_tcp(ioc, server->bound_port(), "127.0.0.4");
  CHECK(closed_at_once(ioc, fifth));
}

TEST_CASE("Connections: a failure while accepting does not end accepting",
          "[security][transport]") {
  CerrCapture log;
  std::atomic<int> accepted{0};
  dtx::HttpListener<tcp> listener;
  listener.prepare();
  auto acceptor = std::make_unique<tcp::acceptor>(listener.io(), loopback(0));
  const std::uint16_t port = acceptor->local_endpoint().port();
  listener.serve(std::move(acceptor), {}, [&accepted](const tcp::socket&) {
    if (++accepted == 1) {
      throw std::bad_alloc();
    }
  });
  asio::io_context ioc;
  auto first = connect_tcp(ioc, port);
  auto second = connect_tcp(ioc, port);
  CHECK(wait_for([&]() { return accepted.load() == 2; }));
  CHECK(listener.stop());
  CHECK(log.text().contains("could not serve a new connection"));
}

TEST_CASE("Connections: an IPv4-mapped peer counts as its IPv4 address",
          "[security][transport]") {
  const auto key = [](const char* text, bool exempt) {
    return dtx::peer_limit_key(asio::ip::make_address(text), exempt);
  };
  CHECK(key("::ffff:192.168.1.5", true) == "192.168.1.5");
  CHECK(key("192.168.1.5", true) == "192.168.1.5");
  CHECK(key("fd00::5", true) == "fd00::5");
  CHECK(key("127.0.0.1", true).empty());
  CHECK(key("127.3.4.5", true).empty());
  CHECK(key("::1", true).empty());
  CHECK(key("::ffff:127.0.0.1", true).empty());
  CHECK(key("127.0.0.1", false) == "127.0.0.1");
}

TEST_CASE("Connections: the Unix socket holds 128 clients",
          "[security][transport]") {
  const ServerFixture fx;
  auto uds = fx.serve_uds({});
  asio::io_context ioc;
  std::vector<local::socket> silent;
  silent.reserve(dtx::kMaxUdsConnections);
  for (std::size_t i = 0; i < dtx::kMaxUdsConnections; ++i) {
    silent.push_back(connect_uds(ioc, fx.socket_path()));
  }
  REQUIRE(wait_for(
      [&]() { return uds->open_connections() == dtx::kMaxUdsConnections; }));
  auto extra = connect_uds(ioc, fx.socket_path());
  CHECK(closed_at_once(ioc, extra));
  silent.pop_back();
  REQUIRE(wait_for([&]() {
    return uds->open_connections() == dtx::kMaxUdsConnections - 1U;
  }));
  auto next = connect_uds(ioc, fx.socket_path());
  CHECK(is_complete_reply(exchange(ioc, next), "404"));
}

TEST_CASE("Connections: allowed_cidrs still applies to kept connections",
          "[security][transport]") {
  const ServerFixture fx;
  auto server = fx.serve_tcp({});
  asio::io_context ioc;
  auto sock = connect_tcp(ioc, server->bound_port());
  const std::string request = get_request("/api/v1/nope");
  asio::write(sock, asio::buffer(request));
  std::string first;
  CHECK_FALSE(read_to_close(ioc, sock, first, milliseconds(300)));
  CHECK(first.starts_with("HTTP/1.1 404"));

  REQUIRE(fx.auth->update_runtime_policy({"10.0.0.0/8"}, {}, 30).has_value());
  asio::write(sock, asio::buffer(request));
  std::string second;
  (void)read_to_close(ioc, sock, second, milliseconds(300));
  CHECK(second.starts_with("HTTP/1.1 403"));
}

TEST_CASE("Connections: a header that drips in is cut off",
          "[security][transport]") {
  const ServerFixture fx;
  dtx::BeastServerConfig cfg;
  cfg.limits.header_timeout = kShortHeaderTimeout;
  auto plain = fx.serve_tcp(cfg);
  auto secure = fx.serve_tcp(cfg, /*tls=*/true);
  dtx::UdsServerConfig uds_cfg;
  uds_cfg.header_timeout = kShortHeaderTimeout;
  auto uds = fx.serve_uds(uds_cfg);
  asio::io_context ioc;

  auto t0 = Clock::now();
  auto over_tcp = connect_tcp(ioc, plain->bound_port());
  check_cut_at_header_deadline(drip(ioc, over_tcp, t0, kEndlessHeader));

  t0 = Clock::now();
  auto over_uds = connect_uds(ioc, fx.socket_path());
  check_cut_at_header_deadline(drip(ioc, over_uds, t0, kEndlessHeader));

  // Inside the TLS handshake: a record that says more is to come.
  t0 = Clock::now();
  auto no_hello = connect_tcp(ioc, secure->bound_port());
  asio::write(no_hello, asio::buffer(std::string("\x16\x03\x01\x02\x00", 5U)));
  check_cut_at_header_deadline(drip(ioc, no_hello, t0, std::string(1U, '\0')));

  // The handshake counts towards the same deadline.
  auto tls = client_tls_context();
  t0 = Clock::now();
  ssl::stream<tcp::socket> stream(connect_tcp(ioc, secure->bound_port()), tls);
  std::this_thread::sleep_for(milliseconds(250));
  stream.handshake(ssl::stream_base::client);
  check_cut_at_header_deadline(drip(ioc, stream, t0, kEndlessHeader));

  CHECK(wait_for([&]() {
    return plain->open_connections() == 0U &&
           secure->open_connections() == 0U && uds->open_connections() == 0U;
  }));
}

TEST_CASE("Connections: the header deadline ends with the header",
          "[security][transport]") {
  const ServerFixture fx;
  dtx::BeastServerConfig cfg;
  cfg.limits.header_timeout = kShortHeaderTimeout;
  auto server = fx.serve_tcp(cfg);
  asio::io_context ioc;

  // A slow body, then an idle pause before the next request.
  auto sock = connect_tcp(ioc, server->bound_port());
  asio::write(sock, asio::buffer(std::string(
                        "POST /api/v1/nope HTTP/1.1\r\nHost: 127.0.0.1\r\n"
                        "Content-Length: 2\r\n\r\n")));
  std::this_thread::sleep_for(kShortHeaderTimeout + milliseconds(300));
  asio::write(sock, asio::buffer(std::string("{}")));
  std::string first;
  CHECK_FALSE(
      read_to_close(ioc, sock, first, kShortHeaderTimeout + milliseconds(300)));
  CHECK(first.starts_with("HTTP/1.1 404"));
  CHECK(is_complete_reply(exchange(ioc, sock), "404"));
}

TEST_CASE("Connections: WebSockets and failed handshakes give places back",
          "[security][transport]") {
  const ServerFixture fx;
  dtx::BeastServerConfig cfg;
  cfg.limits.total = 2;
  auto server = fx.serve_tcp(cfg);
  auto secure = fx.serve_tcp(cfg, /*tls=*/true);
  const std::uint16_t port = server->bound_port();
  asio::io_context ioc;

  const auto upgrade = [&]() {
    auto client = std::make_unique<websocket::stream<tcp::socket>>(
        connect_tcp(ioc, port));
    client->handshake("127.0.0.1:" + std::to_string(port), "/ws/stream");
    boost::beast::flat_buffer hello;
    client->read(hello);
    return client;
  };
  auto first = upgrade();
  auto second = upgrade();
  CHECK(server->active_ws_client_count() == 2U);
  CHECK(server->open_connections() == 2U);
  auto third = connect_tcp(ioc, port);
  CHECK(closed_at_once(ioc, third));

  first->close(websocket::close_code::normal);
  REQUIRE(wait_for([&]() { return server->open_connections() == 1U; }));
  second.reset();  // Drops the connection without a close handshake.
  REQUIRE(wait_for([&]() { return server->open_connections() == 0U; }));
  CHECK(is_served(ioc, port));

  for (int i = 0; i < 3; ++i) {
    auto not_tls = connect_tcp(ioc, secure->bound_port());
    CHECK(is_served(ioc, port));
    asio::write(not_tls, asio::buffer(get_request("/api/v1/nope")));
    std::string alert;
    CHECK(read_to_close(ioc, not_tls, alert));
  }
  CHECK(wait_for([&]() { return secure->open_connections() == 0U; }));

  auto kept = upgrade();
  server->stop();
  CHECK(wait_for([&]() { return server->open_connections() == 0U; }));
}

TEST_CASE("Connections: stop() is prompt with many idle connections",
          "[security][transport]") {
  const ServerFixture fx;
  auto server = fx.serve_tcp({});
  auto secure = fx.serve_tcp({}, /*tls=*/true);
  auto uds = fx.serve_uds({});
  asio::io_context ioc;
  std::vector<tcp::socket> silent;
  connect_silent(ioc, *server, silent, 100);
  connect_silent(ioc, *secure, silent, 100);
  std::vector<local::socket> silent_local;
  silent_local.reserve(100U);
  for (int i = 0; i < 100; ++i) {
    silent_local.push_back(connect_uds(ioc, fx.socket_path()));
  }
  REQUIRE(wait_for([&]() { return uds->open_connections() == 100U; }));

  const auto t0 = Clock::now();
  server->stop();
  secure->stop();
  uds->stop();
  CHECK(since(t0) < milliseconds(1500));
  CHECK(server->open_connections() == 0U);
  CHECK(secure->open_connections() == 0U);
  CHECK(uds->open_connections() == 0U);
}
