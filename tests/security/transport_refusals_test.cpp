// What the log says about refused peers: every peer and reason, at a bounded
// rate, with nothing held back for good.

#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <string>
#include <vector>

#include "security/transport_server_fixture.h"

namespace {

using namespace scope_lab::test_support;
using std::chrono::seconds;

[[nodiscard]] std::string first(std::string_view peer, std::string_view why) {
  return "[transport] closed a new connection from " + std::string(peer) +
         ": " + std::string(why) + "\n";
}

[[nodiscard]] std::string more(int count, std::string_view peer,
                               std::string_view why) {
  return "[transport] closed " + std::to_string(count) + " more from " +
         std::string(peer) + ": " + std::string(why) + "\n";
}

// Connects from `from` and returns once the server has closed the connection.
void be_refused(asio::io_context& ioc, std::uint16_t port, const char* from) {
  auto sock = connect_tcp(ioc, port, from);
  std::string got;
  CHECK(read_to_close(ioc, sock, got, milliseconds(2000)));
}

}  // namespace

TEST_CASE("Refusals: each peer and reason is reported",
          "[security][transport]") {
  CerrCapture log;
  dtx::RefusalLog refusals;
  const auto t0 = Clock::now();
  refusals.refused("a", "why", t0);
  refusals.refused("a", "why", t0 + seconds(1));
  refusals.refused("b", "why", t0 + seconds(2));
  refusals.refused("a", "other", t0 + seconds(3));
  CHECK(log.text() ==
        first("a", "why") + first("b", "why") + first("a", "other"));
}

TEST_CASE("Refusals: what was held back is counted after a minute",
          "[security][transport]") {
  CerrCapture log;
  dtx::RefusalLog refusals;
  const auto t0 = Clock::now();
  refusals.refused("a", "why", t0);
  refusals.refused("a", "why", t0 + seconds(30));
  refusals.refused("a", "why", t0 + seconds(59));
  refusals.report_held(t0 + seconds(59));
  CHECK(log.text() == first("a", "why"));
  refusals.report_held(t0 + seconds(60));
  std::string expected = first("a", "why") + more(2, "a", "why");
  CHECK(log.text() == expected);

  // A quiet peer is forgotten and reported afresh.
  refusals.report_held(t0 + seconds(120));
  refusals.refused("a", "why", t0 + seconds(121));
  expected += first("a", "why");
  CHECK(log.text() == expected);

  // The end of the listener writes the rest, once.
  refusals.refused("a", "why", t0 + seconds(122));
  refusals.report_all();
  refusals.report_all();
  CHECK(log.text() == expected + more(1, "a", "why"));
}

TEST_CASE("Refusals: a full table gives one summary line a minute",
          "[security][transport]") {
  CerrCapture log;
  dtx::RefusalLog refusals;
  const auto t0 = Clock::now();
  std::string expected;
  for (int i = 0; i < 16; ++i) {
    const std::string peer = "p" + std::to_string(i);
    refusals.refused(peer, "why", t0);
    expected += first(peer, "why");
  }
  refusals.refused("x", "why", t0 + seconds(1));
  refusals.refused("y", "why", t0 + seconds(2));
  CHECK(log.text() == expected);
  refusals.report_held(t0 + seconds(61));
  expected += "[transport] closed 2 more from other addresses\n";
  CHECK(log.text() == expected);
  // The quiet ones have left room.
  refusals.refused("x", "why", t0 + seconds(62));
  CHECK(log.text() == expected + first("x", "why"));
}

TEST_CASE("Refusals: the log tells the two limits apart",
          "[security][transport]") {
  const ServerFixture fx;
  CerrCapture log;
  dtx::BeastServerConfig cfg;
  cfg.limits.total = 2;
  cfg.limits.per_address = 1;
  cfg.limits.exempt_loopback = false;
  cfg.limits.reserved = 0;
  auto server = fx.serve_tcp(cfg);
  asio::io_context ioc;
  auto one = connect_tcp(ioc, server->bound_port(), "127.0.0.2");
  be_refused(ioc, server->bound_port(), "127.0.0.2");
  auto two = connect_tcp(ioc, server->bound_port(), "127.0.0.3");
  REQUIRE(wait_for([&]() { return server->open_connections() == 2U; }));
  be_refused(ioc, server->bound_port(), "127.0.0.4");
  be_refused(ioc, server->bound_port(), "127.0.0.4");
  server->stop();
  CHECK(log.text() ==
        first("127.0.0.2", "too many connections from this address") +
            first("127.0.0.4", "too many connections") +
            more(1, "127.0.0.4", "too many connections"));
}

TEST_CASE("Refusals: held counts are written without a further refusal",
          "[security][transport]") {
  ws::systems::transport::TransportSettings settings;
  settings.allowed_cidrs = {"10.0.0.0/8"};
  const ServerFixture fx(settings);
  CerrCapture log;
  dtx::BeastServerConfig cfg;
  cfg.limits.report_interval = milliseconds(300);
  auto server = fx.serve_tcp(cfg);
  asio::io_context ioc;
  for (int i = 0; i < 3; ++i) {
    be_refused(ioc, server->bound_port(), "127.0.0.1");
  }
  CHECK(wait_for([&]() {
    return log.text().contains(more(2, "127.0.0.1", "not in allowed_cidrs"));
  }));
}

TEST_CASE("Refusals: a network outside allowed_cidrs is closed unread",
          "[security][transport]") {
  ws::systems::transport::TransportSettings settings;
  settings.allowed_cidrs = {"10.0.0.0/8"};
  const ServerFixture fx(settings);
  CerrCapture log;
  auto plain = fx.serve_tcp({});
  auto secure = fx.serve_tcp({}, /*tls=*/true);
  auto uds = fx.serve_uds({});
  asio::io_context ioc;
  // Nothing is sent, not even a TLS hello.
  for (const auto* server : {plain.get(), secure.get()}) {
    for (int i = 0; i < 3; ++i) {
      be_refused(ioc, server->bound_port(), "127.0.0.1");
    }
    CHECK(server->open_connections() == 0U);
  }
  auto local_client = connect_uds(ioc, fx.socket_path());
  CHECK(is_complete_reply(exchange(ioc, local_client), "404"));
  plain->stop();
  secure->stop();
  const std::string report = first("127.0.0.1", "not in allowed_cidrs");
  const std::string rest = more(2, "127.0.0.1", "not in allowed_cidrs");
  CHECK(log.text() == report + report + rest + rest);
}
