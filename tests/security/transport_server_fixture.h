#ifndef SCOPE_LAB_TESTS_SECURITY_TRANSPORT_SERVER_FIXTURE_H_
#define SCOPE_LAB_TESTS_SECURITY_TRANSPORT_SERVER_FIXTURE_H_

// Real TCP, TLS and Unix socket servers over a bare bus, and clients for them.
// Unknown API routes answer 404 without any other system.

#include <ws/bus/bus.h>

#include <boost/asio/buffer.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/local/stream_protocol.hpp>
#include <boost/asio/read.hpp>
#include <boost/asio/ssl.hpp>
#include <boost/asio/write.hpp>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <memory>
#include <mutex>
#include <streambuf>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

#include "details/systems/transport/api_dispatcher.h"
#include "details/systems/transport/auth_middleware.h"
#include "details/systems/transport/beast_server.h"
#include "details/systems/transport/uds_server.h"
#include "security/ephemeral_tls_cert.h"

namespace scope_lab::test_support {

namespace asio = boost::asio;
namespace dtx = ws::details::transport;
namespace ssl = asio::ssl;
using tcp = asio::ip::tcp;
using local = asio::local::stream_protocol;
using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

[[nodiscard]] inline milliseconds since(Clock::time_point t0) {
  return std::chrono::duration_cast<milliseconds>(Clock::now() - t0);
}

// Polls until done() holds, for at most 5 s.
template <typename DoneFn>
[[nodiscard]] bool wait_for(const DoneFn& done) {
  const auto t0 = Clock::now();
  while (!done()) {
    if (since(t0) > milliseconds(5000)) {
      return false;
    }
    std::this_thread::sleep_for(milliseconds(5));
  }
  return true;
}

// Takes over std::cerr while in scope. Server threads may write to it.
class CerrCapture : public std::streambuf {
 public:
  CerrCapture() : previous_(std::cerr.rdbuf(this)) {}
  ~CerrCapture() override { std::cerr.rdbuf(previous_); }
  CerrCapture(const CerrCapture&) = delete;
  CerrCapture& operator=(const CerrCapture&) = delete;
  CerrCapture(CerrCapture&&) = delete;
  CerrCapture& operator=(CerrCapture&&) = delete;

  [[nodiscard]] std::string text() {
    std::scoped_lock lk(mutex_);
    return text_;
  }

 protected:
  int_type overflow(int_type ch) override {
    if (!traits_type::eq_int_type(ch, traits_type::eof())) {
      std::scoped_lock lk(mutex_);
      text_.push_back(traits_type::to_char_type(ch));
    }
    return traits_type::not_eof(ch);
  }

  std::streamsize xsputn(const char* data, std::streamsize size) override {
    std::scoped_lock lk(mutex_);
    text_.append(data, static_cast<std::size_t>(size));
    return size;
  }

 private:
  std::mutex mutex_;
  std::string text_;
  std::streambuf* previous_;
};

struct ServerFixture {
  std::filesystem::path root;
  ws::Bus bus;
  std::unique_ptr<dtx::AuthMiddleware> auth;
  std::unique_ptr<dtx::ApiDispatcher> dispatcher;
  EphemeralTlsCertPaths cert;

  explicit ServerFixture(
      ws::systems::transport::TransportSettings settings = {}) {
    std::string tmpl =
        (std::filesystem::temp_directory_path() / "scope_lab_srv_XXXXXX")
            .string();
    REQUIRE(::mkdtemp(tmpl.data()) != nullptr);
    root = tmpl;
    cert = generate_ephemeral_self_signed_cert(root);
    auto created = dtx::AuthMiddleware::create(settings, "", 0);
    REQUIRE(created.has_value());
    auth = std::make_unique<dtx::AuthMiddleware>(std::move(*created));
    dtx::ApiDispatcherConfig cfg;
    cfg.node_id = "fixture";
    dispatcher =
        std::make_unique<dtx::ApiDispatcher>(bus, *auth, std::move(cfg));
  }

  ~ServerFixture() {
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
  }

  ServerFixture(const ServerFixture&) = delete;
  ServerFixture& operator=(const ServerFixture&) = delete;

  [[nodiscard]] std::unique_ptr<dtx::BeastServer> serve_tcp(
      dtx::BeastServerConfig cfg, bool tls = false) const {
    cfg.node_id = "fixture";
    cfg.http_port = 0;
    cfg.ui_dist_dir = root;
    cfg.tls_enabled = tls;
    cfg.tls_cert_path = cert.cert_path.string();
    cfg.tls_key_path = cert.key_path.string();
    auto server =
        std::make_unique<dtx::BeastServer>(*dispatcher, *auth, std::move(cfg));
    REQUIRE(server->start().has_value());
    auth->set_bound_http_port(server->bound_port());
    return server;
  }

  [[nodiscard]] std::filesystem::path socket_path() const {
    return root / "s.sock";
  }

  [[nodiscard]] std::unique_ptr<dtx::UdsServer> serve_uds(
      dtx::UdsServerConfig cfg) const {
    cfg.preferred_uds_path = socket_path();
    auto server = std::make_unique<dtx::UdsServer>(*dispatcher, std::move(cfg));
    REQUIRE(server->start().has_value());
    return server;
  }
};

[[nodiscard]] inline tcp::endpoint loopback(std::uint16_t port) {
  return {asio::ip::address_v4::loopback(), port};
}

// `from` picks the client's own loopback address: each counts as one peer.
[[nodiscard]] inline tcp::socket connect_tcp(asio::io_context& ioc,
                                             std::uint16_t port,
                                             const char* from = "127.0.0.1") {
  tcp::socket sock(ioc, tcp::v4());
  sock.bind({asio::ip::make_address_v4(from), 0});
  sock.connect(loopback(port));
  return sock;
}

[[nodiscard]] inline local::socket connect_uds(
    asio::io_context& ioc, const std::filesystem::path& path) {
  local::socket sock(ioc);
  sock.connect(local::endpoint(path.string()));
  return sock;
}

[[nodiscard]] inline ssl::context client_tls_context() {
  ssl::context ctx(ssl::context::tls_client);
  ctx.set_verify_mode(ssl::verify_none);
  return ctx;
}

// Everything the peer sends until it closes. False when it stays open.
template <typename Stream>
[[nodiscard]] bool read_to_close(asio::io_context& ioc, Stream& stream,
                                 std::string& out,
                                 milliseconds limit = milliseconds(5000)) {
  bool closed = false;
  asio::async_read(stream, asio::dynamic_buffer(out),
                   [&closed](const boost::system::error_code& ec, std::size_t) {
                     closed = ec != asio::error::operation_aborted;
                   });
  ioc.restart();
  ioc.run_for(limit);
  if (!closed) {
    stream.lowest_layer().cancel();
    ioc.restart();
    ioc.run();
  }
  return closed;
}

[[nodiscard]] inline std::string get_request(std::string_view target,
                                             std::string_view extra = {}) {
  return "GET " + std::string(target) + " HTTP/1.1\r\nHost: 127.0.0.1\r\n" +
         std::string(extra) + "\r\n";
}

// Sends a request that closes the connection and returns the whole reply.
template <typename Stream>
[[nodiscard]] std::string exchange(asio::io_context& ioc, Stream& stream) {
  asio::write(stream, asio::buffer(get_request("/api/v1/nope",
                                               "Connection: close\r\n")));
  std::string reply;
  (void)read_to_close(ioc, stream, reply);
  return reply;
}

// True when the status line and the announced body both arrived.
[[nodiscard]] inline bool is_complete_reply(std::string_view reply,
                                            std::string_view status) {
  const auto body = reply.find("\r\n\r\n");
  const auto length = reply.find("Content-Length: ");
  if (!reply.starts_with("HTTP/1.1 " + std::string(status)) ||
      body == std::string_view::npos || length == std::string_view::npos) {
    return false;
  }
  return reply.size() - body - 4U ==
         std::stoul(std::string(reply.substr(length + 16U, 10U)));
}

}  // namespace scope_lab::test_support

#endif  // SCOPE_LAB_TESTS_SECURITY_TRANSPORT_SERVER_FIXTURE_H_
