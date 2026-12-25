#include "cli/cli_client.h"

#include <openssl/ssl.h>
#include <openssl/x509.h>

#include <boost/asio/error.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/address.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/local/stream_protocol.hpp>
#include <boost/asio/ssl/context.hpp>
#include <boost/asio/ssl/host_name_verification.hpp>
#include <boost/asio/ssl/stream.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include "cli/cli_error.h"
#include "cli/cli_profile.h"

namespace ws::cli {

namespace {

namespace asio = boost::asio;
namespace beast = boost::beast;
namespace http = beast::http;
namespace ssl = asio::ssl;
using boost::system::error_code;
using tcp = asio::ip::tcp;
using UnixStream = beast::basic_stream<asio::local::stream_protocol>;

constexpr std::chrono::seconds kConnectTimeout{5};
// A download may take long, but must not stall this long.
constexpr std::chrono::seconds kStallTimeout{30};
constexpr std::size_t kMaxHeaderBytes = 262144;
constexpr std::uint64_t kMaxJsonBytes = 256ULL * 1024U * 1024U;

struct Reply {
  unsigned status = 0;
  std::string body;  // Empty when saved to a file.
};

// Runs one asynchronous operation to completion. Beast applies stream timeouts
// to asynchronous operations only.
template <typename Start>
[[nodiscard]] error_code await(asio::io_context& io, const Start& start) {
  error_code result;
  start([&result](error_code ec, const auto&...) { result = ec; });
  io.restart();
  io.run();
  return result;
}

// Sockets and files report errors in the same category.
[[nodiscard]] bool is_disk_error(const error_code& ec) {
  return ec.category() == boost::system::system_category() &&
         (ec.value() == ENOSPC || ec.value() == EDQUOT || ec.value() == EFBIG ||
          ec.value() == EIO);
}

class Exchange {
 public:
  Exchange(const Connection& connection, const std::string& correlation_id,
           const ApiRequest& request, const std::string* file_path)
      : connection_(connection), request_(request), file_path_(file_path) {
    message_.version(11);
    message_.method_string(request.method);
    message_.target(request.target);
    message_.set(http::field::host, host_header());
    message_.set(http::field::user_agent, "scope-cli/" SCOPED_VERSION);
    message_.set(http::field::connection, "close");
    message_.set("X-Correlation-Id", correlation_id);
    if (!connection.token.empty()) {
      message_.set(http::field::authorization, "Bearer " + connection.token);
    }
    if (request.method != "GET") {
      message_.set(http::field::content_type, "application/json");
      message_.body() = request.body.empty() ? "{}" : request.body;
      message_.prepare_payload();
    }
  }

  [[nodiscard]] CliResult<Reply> run() {
    if (!connection_.unix_path.empty()) {
      return over_unix();
    }
    return connection_.tls ? over_tls() : over_tcp();
  }

 private:
  [[nodiscard]] std::string host_header() const {
    if (!connection_.unix_path.empty()) {
      return "localhost";
    }
    const auto address = connection_.describe();
    return address.substr(address.find("//") + 2U);
  }

  [[nodiscard]] std::unexpected<CliError> connect_failed(
      const std::string& reason) const {
    return cli_error(
        ExitCode::Unreachable, "ConnectionFailed",
        "Cannot connect to " + connection_.describe() + ": " + reason);
  }

  [[nodiscard]] std::unexpected<CliError> exchange_failed(
      const error_code& ec) const {
    if (ec == beast::error::timeout) {
      return cli_error(ExitCode::Unreachable, "RequestTimeout",
                       "No reply from " + connection_.describe() + " in time");
    }
    return cli_error(
        ExitCode::Unreachable, "ConnectionLost",
        "Connection to " + connection_.describe() +
            " failed before the reply was complete: " + ec.message());
  }

  [[nodiscard]] std::unexpected<CliError> write_failed(
      const error_code& ec) const {
    return cli_error(ExitCode::RequestFailed, "FileWriteFailed",
                     "Cannot write " + *file_path_ + ": " + ec.message());
  }

  [[nodiscard]] CliResult<Reply> over_unix() {
    // The address type throws when the path does not fit.
    if (connection_.unix_path.size() >= sizeof(sockaddr_un::sun_path)) {
      return usage_error("Unix socket path is too long: " +
                         connection_.unix_path);
    }
    UnixStream stream(io_);
    stream.expires_after(kConnectTimeout);
    const asio::local::stream_protocol::endpoint endpoint(
        connection_.unix_path);
    const auto ec = await(io_, [&](auto handler) {
      stream.async_connect(endpoint, std::move(handler));
    });
    return ec ? connect_failed(ec.message()) : transfer(stream, stream);
  }

  [[nodiscard]] CliResult<void> connect_tcp(beast::tcp_stream& stream) {
    error_code ec;
    tcp::resolver resolver(io_);
    const auto addresses =
        resolver.resolve(connection_.host, connection_.port, ec);
    if (ec) {
      return connect_failed(ec.message());
    }
    stream.expires_after(kConnectTimeout);
    ec = await(io_, [&](auto handler) {
      stream.async_connect(addresses, std::move(handler));
    });
    if (ec) {
      return connect_failed(ec.message());
    }
    return {};
  }

  [[nodiscard]] CliResult<Reply> over_tcp() {
    beast::tcp_stream stream(io_);
    if (auto connected = connect_tcp(stream); !connected.has_value()) {
      return std::unexpected(std::move(connected.error()));
    }
    return transfer(stream, stream);
  }

  [[nodiscard]] CliResult<Reply> over_tls() {
    error_code ec;
    ssl::context context(ssl::context::tls_client);
    ::SSL_CTX_set_min_proto_version(context.native_handle(), TLS1_2_VERSION);
    if (connection_.ca_cert.empty()) {
      ec = context.set_default_verify_paths(ec);
    } else {
      ec = context.load_verify_file(connection_.ca_cert, ec);
    }
    if (ec) {
      return cli_error(ExitCode::Usage, "InvalidCliConfig",
                       "Cannot load CA certificates from " +
                           (connection_.ca_cert.empty() ? "the system"
                                                        : connection_.ca_cert) +
                           ": " + ec.message());
    }

    ssl::stream<beast::tcp_stream> stream(io_, context);
    stream.set_verify_mode(ssl::verify_peer);
    stream.set_verify_callback(ssl::host_name_verification(connection_.host));
    [[maybe_unused]] const auto address =
        asio::ip::make_address(connection_.host, ec);
    if (ec) {  // A name, not an IP address: send it as SNI.
      std::string name = connection_.host;
      ::SSL_ctrl(stream.native_handle(), SSL_CTRL_SET_TLSEXT_HOSTNAME,
                 TLSEXT_NAMETYPE_host_name, name.data());
    }
    auto& tcp_layer = beast::get_lowest_layer(stream);
    if (auto connected = connect_tcp(tcp_layer); !connected.has_value()) {
      return std::unexpected(std::move(connected.error()));
    }
    ec = await(io_, [&](auto handler) {
      stream.async_handshake(ssl::stream_base::client, std::move(handler));
    });
    if (ec) {
      const long verify = ::SSL_get_verify_result(stream.native_handle());
      return cli_error(
          ExitCode::Unreachable, "TlsFailed",
          "TLS handshake with " + connection_.describe() + " failed: " +
              (verify == X509_V_OK
                   ? ec.message()
                   : std::string(::X509_verify_cert_error_string(verify)) +
                         ". For a self-signed certificate pass --ca-cert or "
                         "set tls_ca_cert in the profile"));
    }
    return transfer(stream, tcp_layer);
  }

  // timeouts is the layer that owns the socket and its deadline.
  template <typename Stream, typename Timeouts>
  [[nodiscard]] CliResult<Reply> transfer(Stream& stream, Timeouts& timeouts) {
    timeouts.expires_after(request_.timeout);
    auto ec = await(io_, [&](auto handler) {
      http::async_write(stream, message_, std::move(handler));
    });
    if (ec) {
      return exchange_failed(ec);
    }
    beast::flat_buffer buffer(kMaxHeaderBytes);
    http::response_parser<http::empty_body> header;
    header.body_limit(boost::none);
    ec = await(io_, [&](auto handler) {
      http::async_read_header(stream, buffer, header, std::move(handler));
    });
    if (ec) {
      return exchange_failed(ec);
    }
    const unsigned status = header.get().result_int();
    if (file_path_ != nullptr && status == 200U) {
      return save(stream, timeouts, buffer, std::move(header));
    }

    http::response_parser<http::string_body> parser(std::move(header));
    parser.body_limit(kMaxJsonBytes);
    ec = await(io_, [&](auto handler) {
      http::async_read(stream, buffer, parser, std::move(handler));
    });
    if (ec) {
      return exchange_failed(ec);
    }
    return Reply{.status = status, .body = std::move(parser.get().body())};
  }

  template <typename Stream, typename Timeouts>
  [[nodiscard]] CliResult<Reply> save(
      Stream& stream, Timeouts& timeouts, beast::flat_buffer& buffer,
      http::response_parser<http::empty_body>&& header) {
    http::response_parser<http::file_body> parser(std::move(header));
    parser.body_limit(boost::none);
    if (!parser.content_length().has_value() && !parser.chunked()) {
      // Without a length, a broken connection looks like the end of the file.
      return cli_error(ExitCode::RequestFailed, "InvalidResponse",
                       connection_.describe() +
                           " sent a file without its length. Is this scoped?");
    }
    error_code ec;
    parser.get().body().open(file_path_->c_str(), beast::file_mode::write, ec);
    if (ec) {
      return write_failed(ec);
    }
    while (!parser.is_done()) {
      timeouts.expires_after(kStallTimeout);
      ec = await(io_, [&](auto handler) {
        http::async_read_some(stream, buffer, parser, std::move(handler));
      });
      if (is_disk_error(ec)) {
        return write_failed(ec);
      }
      if (ec) {
        return exchange_failed(ec);
      }
    }
    return Reply{.status = 200U, .body = {}};
  }

  const Connection& connection_;
  const ApiRequest& request_;
  const std::string* file_path_;
  asio::io_context io_{1};
  http::request<http::string_body> message_;
};

[[nodiscard]] CliResult<Reply> checked(CliResult<Reply> reply) {
  if (!reply.has_value() || reply->status == 200U) {
    return reply;
  }
  auto error = nlohmann::json::parse(reply->body, nullptr, false);
  if (!error.is_object() || !error.contains("code")) {
    return cli_error(ExitCode::RequestFailed, "InvalidResponse",
                     "The server answered HTTP " +
                         std::to_string(reply->status) +
                         " without an error object. Is this scoped?");
  }
  return std::unexpected(
      CliError{.exit_code = ExitCode::RequestFailed, .body = std::move(error)});
}

}  // namespace

CliResult<std::string> ApiClient::send(const ApiRequest& request) const {
  auto reply =
      checked(Exchange(connection_, correlation_id_, request, nullptr).run());
  if (!reply.has_value()) {
    return std::unexpected(std::move(reply.error()));
  }
  if (!nlohmann::json::accept(reply->body)) {
    return cli_error(
        ExitCode::RequestFailed, "InvalidResponse",
        connection_.describe() + " did not answer with JSON. Is this scoped?");
  }
  return std::move(reply->body);
}

CliResult<void> ApiClient::download(const std::string& target,
                                    const std::string& file_path) const {
  const ApiRequest request{.target = target, .timeout = kStallTimeout};
  auto reply = checked(
      Exchange(connection_, correlation_id_, request, &file_path).run());
  if (!reply.has_value()) {
    return std::unexpected(std::move(reply.error()));
  }
  return {};
}

}  // namespace ws::cli
