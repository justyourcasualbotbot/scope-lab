// Refused and announced uploads over real sockets: the answer must arrive even
// while the client is still sending, within bounds.

#include <boost/asio/read_until.hpp>
#include <catch2/catch_test_macros.hpp>
#include <string>
#include <thread>

#include "security/transport_server_fixture.h"

namespace {

using namespace scope_lab::test_support;

constexpr std::size_t kLimit = 4096U;
constexpr std::size_t kHugeBody = std::size_t{8} * 1024U * 1024U;
constexpr int kRepeats = 20;

[[nodiscard]] std::string post_header(std::string_view extra) {
  return "POST /api/v1/nope HTTP/1.1\r\nHost: 127.0.0.1\r\n" +
         std::string(extra) + "\r\n";
}

[[nodiscard]] std::string sized_upload() {
  return post_header("Content-Length: " + std::to_string(kHugeBody) + "\r\n") +
         std::string(kHugeBody, 'x');
}

// No announced length: the limit is only met while reading the body.
[[nodiscard]] std::string chunked_upload() {
  return post_header("Transfer-Encoding: chunked\r\n") + "800000\r\n" +
         std::string(kHugeBody, 'x') + "\r\n0\r\n\r\n";
}

[[nodiscard]] std::string malformed_upload() {
  return "POST /x HTTP/9.9\r\nbroken\r\n\r\n" + std::string(kHugeBody, 'x');
}

// Sends everything before reading, as simple clients do.
template <typename Stream>
void check_refused(asio::io_context& ioc, Stream& stream,
                   const std::string& request) {
  boost::system::error_code sent = asio::error::timed_out;
  asio::async_write(
      stream, asio::buffer(request),
      [&sent](const boost::system::error_code& ec, std::size_t) { sent = ec; });
  ioc.restart();
  ioc.run_for(std::chrono::seconds(10));
  REQUIRE(sent.message() == "Success");
  std::string reply;
  CHECK(read_to_close(ioc, stream, reply));
  CAPTURE(reply);
  REQUIRE(is_complete_reply(reply, "400"));
}

[[nodiscard]] dtx::BeastServerConfig small_tcp_limit() {
  dtx::BeastServerConfig cfg;
  cfg.max_request_body_bytes = kLimit;
  return cfg;
}

[[nodiscard]] dtx::UdsServerConfig small_uds_limit() {
  dtx::UdsServerConfig cfg;
  cfg.max_request_body_bytes = kLimit;
  return cfg;
}

}  // namespace

TEST_CASE("Uploads: a refused upload gets its complete 400 over TCP",
          "[security][transport]") {
  const ServerFixture fx;
  auto server = fx.serve_tcp(small_tcp_limit());
  for (const auto& request :
       {sized_upload(), chunked_upload(), malformed_upload()}) {
    for (int i = 0; i < kRepeats; ++i) {
      asio::io_context ioc;
      auto sock = connect_tcp(ioc, server->bound_port());
      check_refused(ioc, sock, request);
    }
  }
}

TEST_CASE("Uploads: a refused upload gets its complete 400 over TLS",
          "[security][transport]") {
  const ServerFixture fx;
  auto server = fx.serve_tcp(small_tcp_limit(), /*tls=*/true);
  auto tls = client_tls_context();
  for (const auto& request : {sized_upload(), chunked_upload()}) {
    for (int i = 0; i < kRepeats; ++i) {
      asio::io_context ioc;
      ssl::stream<tcp::socket> stream(connect_tcp(ioc, server->bound_port()),
                                      tls);
      stream.handshake(ssl::stream_base::client);
      check_refused(ioc, stream, request);
    }
  }
}

TEST_CASE("Uploads: a refused upload gets its complete 400 over UDS",
          "[security][transport]") {
  const ServerFixture fx;
  auto server = fx.serve_uds(small_uds_limit());
  for (const auto& request : {sized_upload(), chunked_upload()}) {
    for (int i = 0; i < kRepeats; ++i) {
      asio::io_context ioc;
      auto sock = connect_uds(ioc, fx.socket_path());
      check_refused(ioc, sock, request);
    }
  }
}

TEST_CASE("Uploads: Expect 100-continue is answered before the body",
          "[security][transport]") {
  const ServerFixture fx;
  auto server = fx.serve_tcp(small_tcp_limit());
  asio::io_context ioc;

  auto accepted = connect_tcp(ioc, server->bound_port());
  asio::write(accepted, asio::buffer(post_header("Content-Length: 2\r\n"
                                                 "Expect: 100-continue\r\n"
                                                 "Connection: close\r\n")));
  std::string interim;
  asio::read_until(accepted, asio::dynamic_buffer(interim), "\r\n\r\n");
  CHECK(interim == "HTTP/1.1 100 Continue\r\n\r\n");
  asio::write(accepted, asio::buffer(std::string("{}")));
  std::string reply;
  CHECK(read_to_close(ioc, accepted, reply));
  CHECK(is_complete_reply(reply, "404"));

  // Too long: refused from the header alone, with no invitation to send.
  auto refused = connect_tcp(ioc, server->bound_port());
  asio::write(refused, asio::buffer(post_header("Content-Length: 1000000\r\n"
                                                "Expect: 100-continue\r\n")));
  std::string answer;
  CHECK(read_to_close(ioc, refused, answer));
  CHECK(is_complete_reply(answer, "400"));
}

TEST_CASE("Uploads: reading a refused upload is bounded",
          "[security][transport]") {
  const ServerFixture fx;
  auto server = fx.serve_tcp(small_tcp_limit());
  asio::io_context ioc;
  const std::string header = post_header("Content-Length: 100000000\r\n");

  // By amount: the client cannot push far past the limit.
  auto greedy = connect_tcp(ioc, server->bound_port());
  asio::write(greedy, asio::buffer(header));
  const std::string block(std::size_t{1} << 20U, 'x');
  boost::system::error_code ec;
  std::size_t sent = 0;
  while (!ec && sent < 64U) {
    asio::write(greedy, asio::buffer(block), ec);
    ++sent;
  }
  CHECK(ec);
  CHECK(sent < 48U);

  // By time: a client that trickles on is cut off.
  auto slow = connect_tcp(ioc, server->bound_port());
  asio::write(slow, asio::buffer(header));
  const auto t0 = Clock::now();
  boost::system::error_code slow_ec;
  while (!slow_ec && since(t0) < milliseconds(6000)) {
    std::this_thread::sleep_for(milliseconds(100));
    asio::write(slow, asio::buffer(std::string("x")), slow_ec);
  }
  CHECK(slow_ec);
  CHECK(since(t0) < milliseconds(4000));
}

TEST_CASE("Uploads: stop() does not wait for a refused upload",
          "[security][transport]") {
  const ServerFixture fx;
  auto server = fx.serve_tcp(small_tcp_limit());
  auto uds = fx.serve_uds(small_uds_limit());
  asio::io_context ioc;
  auto from_tcp = connect_tcp(ioc, server->bound_port());
  auto from_uds = connect_uds(ioc, fx.socket_path());
  const std::string header = post_header("Content-Length: 100000000\r\n");
  asio::write(from_tcp, asio::buffer(header));
  asio::write(from_uds, asio::buffer(header));
  std::string first;
  std::string second;
  asio::read_until(from_tcp, asio::dynamic_buffer(first), "\r\n\r\n");
  asio::read_until(from_uds, asio::dynamic_buffer(second), "\r\n\r\n");

  const auto t0 = Clock::now();
  server->stop();
  uds->stop();
  CHECK(since(t0) < milliseconds(1000));
}
