#include "details/systems/transport/beast_server.h"

#include <openssl/ssl.h>

#include <algorithm>
#include <atomic>
#include <boost/asio/any_io_executor.hpp>
#include <boost/asio/bind_executor.hpp>
#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/address.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/ssl/context.hpp>
#include <boost/asio/ssl/stream.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/strand.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/ssl.hpp>
#include <boost/beast/websocket.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "details/common/string_helpers.h"
#include "details/systems/transport/api_dispatcher_internal.h"
#include "details/systems/transport/api_error_mapper.h"
#include "details/systems/transport/dispatch_worker_pool.h"
#include "details/systems/transport/http_stream_helpers.h"
#include "details/systems/transport/static_asset_handler.h"
#include "details/systems/transport/ws_session.h"

namespace ws::details::transport {

namespace {

namespace asio = boost::asio;
namespace beast = boost::beast;
namespace http = beast::http;
namespace ssl = asio::ssl;
namespace websocket = beast::websocket;
using tcp = asio::ip::tcp;

using ws::details::common::trim_ascii;
using ws::systems::transport::ClientConnectionSummary;
using ws::systems::transport::TransportError;
using ws::systems::transport::TransportErrorCode;
using ws::systems::transport::TransportResult;

constexpr std::size_t kIoWorkerThreads = 4U;
constexpr std::size_t kDispatchWorkerThreads = 12U;
constexpr std::size_t kDispatchQueueCapacity = 128U;
constexpr std::chrono::seconds kHandshakeReadTimeout{30};
constexpr std::chrono::seconds kWriteTimeout{30};

struct StaticRequestParams {
  std::string method;
  std::string raw_path;
  std::string remote_ip;
  std::string host;
  std::string origin;
  std::string authorization;
  std::string corr_id;
};

[[nodiscard]] TransportError make_server_error(TransportErrorCode code,
                                               std::string message) {
  return ws::make_error(code, std::move(message), std::string("transport"));
}

[[nodiscard]] std::string to_lower_ascii(std::string_view sv) {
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

[[nodiscard]] std::pair<std::string_view, std::string_view> split_target(
    std::string_view target) noexcept {
  const std::size_t q = target.find('?');
  if (q == std::string_view::npos) {
    return {target, std::string_view{}};
  }
  return {target.substr(0, q), target.substr(q + 1U)};
}

[[nodiscard]] TransportResult<asio::ip::address> resolve_bind_address(
    std::string_view bind_host) {
  const std::string_view trimmed = trim_ascii(bind_host);
  if (trimmed.empty()) {
    return asio::ip::address_v4::loopback();
  }
  const std::string lower = to_lower_ascii(trimmed);
  if (lower == "localhost") {
    return asio::ip::address_v4::loopback();
  }
  boost::system::error_code ec;
  auto addr = asio::ip::make_address(std::string(trimmed), ec);
  if (ec) {
    return std::unexpected(
        make_server_error(TransportErrorCode::InvalidTransportConfig,
                          "Invalid bind_host address '" + std::string(trimmed) +
                              "': " + ec.message()));
  }
  return addr;
}

[[nodiscard]] TransportResult<std::unique_ptr<tcp::acceptor>> bind_acceptor(
    asio::io_context& ioc, const std::string& bind_host, std::uint16_t port) {
  const auto address = resolve_bind_address(bind_host);
  if (!address.has_value()) {
    return std::unexpected(address.error());
  }
  const tcp::endpoint endpoint(*address, port);
  auto acceptor = std::make_unique<tcp::acceptor>(ioc);
  boost::system::error_code ec;
  const auto fail = [&](std::string_view action) {
    return std::unexpected(make_server_error(
        TransportErrorCode::BindFailed,
        "Failed to " + std::string(action) + " TCP listener on " + bind_host +
            ":" + std::to_string(port) + ": " + ec.message()));
  };
  ec = acceptor->open(endpoint.protocol(), ec);
  if (ec) {
    return fail("open");
  }
  ec = acceptor->set_option(asio::socket_base::reuse_address(true), ec);
  if (ec) {
    return fail("set SO_REUSEADDR on");
  }
  ec = acceptor->bind(endpoint, ec);
  if (ec) {
    return fail("bind");
  }
  return acceptor;
}

[[nodiscard]] TransportResult<std::unique_ptr<ssl::context>> create_tls_context(
    const std::string& cert_path, const std::string& key_path) {
  auto ctx = std::make_unique<ssl::context>(ssl::context::tls_server);
  boost::system::error_code ec;
  ec = ctx->set_options(ssl::context::default_workarounds |
                            ssl::context::no_sslv2 | ssl::context::no_sslv3 |
                            ssl::context::no_tlsv1 | ssl::context::no_tlsv1_1 |
                            ssl::context::single_dh_use,
                        ec);
  if (ec) {
    return std::unexpected(make_server_error(
        TransportErrorCode::InvalidTransportConfig,
        "Failed to configure OpenSSL TLS options: " + ec.message()));
  }

  if (::SSL_CTX_set_min_proto_version(ctx->native_handle(), TLS1_2_VERSION) !=
      1) {
    return std::unexpected(make_server_error(
        TransportErrorCode::InvalidTransportConfig,
        "Failed to enforce TLS 1.2+ minimum protocol version"));
  }

  ec = ctx->use_certificate_chain_file(cert_path, ec);
  if (ec) {
    return std::unexpected(
        make_server_error(TransportErrorCode::BindFailed,
                          "Failed to load TLS certificate chain '" + cert_path +
                              "': " + ec.message()));
  }

  ec = ctx->use_private_key_file(key_path, ssl::context::pem, ec);
  if (ec) {
    return std::unexpected(make_server_error(
        TransportErrorCode::BindFailed,
        "Failed to load TLS private key '" + key_path + "': " + ec.message()));
  }

  if (::SSL_CTX_check_private_key(ctx->native_handle()) != 1) {
    return std::unexpected(
        make_server_error(TransportErrorCode::BindFailed,
                          "TLS private key does not match certificate chain"));
  }

  return ctx;
}

class IHttpConnection {
 public:
  virtual ~IHttpConnection() = default;
  virtual void force_close() = 0;
};

}  // namespace

struct BeastServer::Impl {
  Impl(ApiDispatcher& disp, AuthMiddleware& auth_ref, BeastServerConfig cfg,
       BeastServerCallbacks cbs)
      : dispatcher(disp),
        auth(auth_ref),
        config(std::move(cfg)),
        callbacks(std::move(cbs)),
        heartbeat_interval_s(
            std::max<std::uint32_t>(1U, config.ws_heartbeat_interval_s)),
        heartbeat_timeout_s(
            std::max<std::uint32_t>(2U, config.ws_heartbeat_timeout_s)),
        max_request_body_bytes(config.max_request_body_bytes) {}

  [[nodiscard]] bool register_http_conn(
      std::uint64_t id, const std::weak_ptr<IHttpConnection>& conn) {
    std::scoped_lock lk(sessions_mutex);
    if (stopping_sessions) {
      return false;
    }
    http_conns[id] = conn;
    return true;
  }

  void unregister_http_conn(std::uint64_t id) {
    std::scoped_lock lk(sessions_mutex);
    http_conns.erase(id);
  }

  [[nodiscard]] bool transition_http_to_ws(std::uint64_t conn_id,
                                           const std::string& client_id,
                                           std::shared_ptr<WsSession> session) {
    std::scoped_lock lk(sessions_mutex);
    http_conns.erase(conn_id);
    if (stopping_sessions) {
      return false;
    }
    ws_sessions[client_id] = std::move(session);
    return true;
  }

  void on_ws_connected(const std::string& ws_client_id,
                       const std::string& remote_address) {
    {
      std::scoped_lock lk(sessions_mutex);
      connected_ws_ids[ws_client_id] = true;
    }
    if (callbacks.on_ws_client_connected) {
      callbacks.on_ws_client_connected(ws_client_id, remote_address);
    }
  }

  void on_ws_disconnected(const std::string& ws_client_id,
                          const std::string& reason) {
    bool was_connected = false;
    {
      std::scoped_lock lk(sessions_mutex);
      ws_sessions.erase(ws_client_id);
      if (const auto it = connected_ws_ids.find(ws_client_id);
          it != connected_ws_ids.end()) {
        was_connected = it->second;
        connected_ws_ids.erase(it);
      }
    }
    if (was_connected && callbacks.on_ws_client_disconnected) {
      callbacks.on_ws_client_disconnected(ws_client_id, reason);
    }
  }

  void on_preview_wanted(bool wanted) {
    if (wanted) {
      preview_clients.fetch_add(1U, std::memory_order_acq_rel);
    } else {
      preview_clients.fetch_sub(1U, std::memory_order_acq_rel);
    }
    // Off the io threads: the callback waits for a bus reply. Rejected only
    // while stopping, when the owner ends the stream itself.
    (void)dispatch_pool.try_post(
        [this]() {
          if (callbacks.on_preview_clients_changed) {
            callbacks.on_preview_clients_changed();
          }
        },
        /*allow_over_capacity=*/true);
  }

  [[nodiscard]] std::string next_ws_client_id() {
    const std::uint64_t seq =
        next_ws_seq.fetch_add(1U, std::memory_order_relaxed);
    return "ws-" + std::to_string(seq);
  }

  [[nodiscard]] HttpResponse serve_static_or_spa(
      const StaticRequestParams& params) const {
    const RequestChannel channel =
        config.tls_enabled ? RequestChannel::Https : RequestChannel::Http;
    const AuthRequestMeta auth_meta{
        .channel = channel,
        .method = params.method,
        .path = params.raw_path,
        .remote_ip = params.remote_ip,
        .host_header = params.host,
        .origin_header = params.origin,
        .authorization_header = params.authorization,
        .is_public_boot_route = true,
    };
    return serve_static_ui_or_spa(auth, auth_meta, config.ui_dist_dir,
                                  params.raw_path, params.corr_id);
  }

  template <typename StreamT>
  class HttpConnection final
      : public IHttpConnection,
        public std::enable_shared_from_this<HttpConnection<StreamT>> {
   public:
    HttpConnection(Impl& owner, std::uint64_t conn_id, StreamT&& stream,
                   std::string remote_ip)
        : owner_(owner),
          conn_id_(conn_id),
          strand_(beast::get_lowest_layer(stream).get_executor()),
          stream_(std::move(stream)),
          remote_ip_(std::move(remote_ip)) {}

    ~HttpConnection() override { owner_.unregister_http_conn(conn_id_); }

    void start() {
      auto self = this->shared_from_this();
      if (!owner_.register_http_conn(conn_id_, this->weak_from_this())) {
        closing_.store(true, std::memory_order_release);
        asio::post(strand_,
                   [self = std::move(self)]() { self->close_socket(); });
        return;
      }
      asio::post(strand_, [self = std::move(self)]() {
        if constexpr (std::is_same_v<StreamT, ssl::stream<beast::tcp_stream>>) {
          self->do_tls_handshake();
        } else {
          self->do_read();
        }
      });
    }

    // Closes the connection, unless a worker still owes it a response: then
    // on_dispatch_complete() sends that response and closes.
    void force_close() override {
      auto self = this->shared_from_this();
      asio::post(strand_, [self = std::move(self)]() {
        if (self->stream_transferred_ || self->awaiting_dispatch_) {
          return;
        }
        self->closing_.store(true, std::memory_order_release);
        self->close_socket();
      });
    }

   private:
    [[nodiscard]] bool is_closing() const noexcept {
      return closing_.load(std::memory_order_acquire) ||
             owner_.stopping.load(std::memory_order_acquire);
    }

    void do_tls_handshake() {
      if constexpr (std::is_same_v<StreamT, ssl::stream<beast::tcp_stream>>) {
        if (is_closing()) {
          close_socket();
          return;
        }
        beast::get_lowest_layer(stream_).expires_after(kHandshakeReadTimeout);
        auto self = this->shared_from_this();
        stream_.async_handshake(
            ssl::stream_base::server,
            asio::bind_executor(strand_,
                                [self = std::move(self)](beast::error_code ec) {
                                  if (ec || self->is_closing()) {
                                    self->close_socket();
                                    return;
                                  }
                                  self->do_read();
                                }));
      }
    }

    void do_read() {
      if (is_closing()) {
        close_socket();
        return;
      }
      auto& parser = parser_.emplace();
      const std::uint64_t limit =
          owner_.max_request_body_bytes.load(std::memory_order_acquire);
      parser.body_limit(limit);
      beast::get_lowest_layer(stream_).expires_after(kHandshakeReadTimeout);

      auto self = this->shared_from_this();
      http::async_read(
          stream_, buffer_, parser,
          asio::bind_executor(strand_, [self = std::move(self)](
                                           beast::error_code ec, std::size_t) {
            self->on_read(ec);
          }));
    }

    void async_write_and_close(http::response<http::string_body> res) {
      if (is_closing() || stream_transferred_) {
        close_socket();
        return;
      }
      auto self = this->shared_from_this();
      async_write_beast_response(
          stream_, strand_, owner_.dispatch_pool, std::move(res), kWriteTimeout,
          [self](std::chrono::seconds dur) {
            if (!self->stream_transferred_) {
              beast::get_lowest_layer(self->stream_).expires_after(dur);
            }
          },
          [self]() {
            if (!self->stream_transferred_) {
              beast::get_lowest_layer(self->stream_).expires_never();
            }
          },
          [self]() { return self->is_closing(); },
          [self](beast::error_code) { self->close_socket(); });
    }

    void on_read(beast::error_code ec) {
      if (ec == http::error::end_of_stream || is_closing()) {
        close_socket();
        return;
      }
      if (ec == http::error::body_limit) {
        async_write_and_close(make_beast_transport_error_response(
            TransportErrorCode::BadRequest,
            "Request body exceeds max_request_body_bytes", {}, 11U, false));
        return;
      }
      if (ec) {
        if (ec != asio::error::operation_aborted &&
            ec != asio::error::connection_reset && ec != asio::error::eof &&
            ec != beast::error::timeout) {
          async_write_and_close(make_beast_transport_error_response(
              TransportErrorCode::BadRequest,
              "Malformed HTTP request: " + ec.message(), {}, 11U, false));
          return;
        }
        close_socket();
        return;
      }

      if (!parser_.has_value()) {
        close_socket();
        return;
      }
      http::request<http::string_body> req = parser_->release();
      const unsigned http_version = req.version();
      const bool keep_alive = req.keep_alive();
      const auto target_sv = req.target();
      const std::string_view full_target(target_sv.data(), target_sv.size());
      const auto [raw_path, raw_query] = split_target(full_target);
      const std::string corr_id = resolve_correlation_id(
          beast_header_or_empty(req, "X-Correlation-Id"));

      // 1. WebSocket /ws/stream upgrade path
      if (raw_path == "/ws/stream") {
        handle_ws_upgrade(std::move(req), raw_query, corr_id, http_version);
        return;
      }

      owner_.total_http_requests.fetch_add(1U, std::memory_order_relaxed);
      const bool is_head = (req.method() == http::verb::head);

      // 2. REST API /api/v1/* routes -> offload blocking ApiDispatcher onto
      // bounded DispatchWorkerPool (never block io_context threads).
      if (raw_path == "/api/v1" || raw_path.starts_with("/api/v1/") ||
          raw_path.starts_with("/api/")) {
        dispatch_api_request(req, corr_id, http_version, keep_alive, is_head);
        return;
      }

      // 3. Static ui/dist/ serving + SPA fallback -> offload disk I/O onto
      // bounded DispatchWorkerPool.
      if (req.method() == http::verb::get || is_head) {
        dispatch_static_request(req, raw_path, corr_id, http_version,
                                keep_alive, is_head);
        return;
      }

      // 4. Non-GET/HEAD unknown non-API routes (fast in-memory check)
      const RequestChannel ch = owner_.config.tls_enabled
                                    ? RequestChannel::Https
                                    : RequestChannel::Http;
      const auto method_sv = req.method_string();
      const AuthRequestMeta auth_meta{
          .channel = ch,
          .method = std::string_view(method_sv.data(), method_sv.size()),
          .path = raw_path,
          .remote_ip = remote_ip_,
          .host_header = beast_header_or_empty(req, http::field::host),
          .origin_header = beast_header_or_empty(req, http::field::origin),
          .authorization_header =
              beast_header_or_empty(req, http::field::authorization),
          .is_public_boot_route = false,
      };
      HttpResponse response;
      if (auto ok = owner_.auth.authorize_http(auth_meta); !ok.has_value()) {
        response =
            internal::error_response(map_transport_error(ok.error()), corr_id);
      } else {
        response = internal::transport_error_response(
            TransportErrorCode::NotFound,
            "Unknown route: " + std::string(raw_path), corr_id);
      }
      on_dispatch_complete(std::move(response), http_version, keep_alive,
                           is_head);
    }

    void dispatch_api_request(const http::request<http::string_body>& req,
                              std::string_view corr_id, unsigned http_version,
                              bool keep_alive, bool is_head) {
      const RequestChannel ch = owner_.config.tls_enabled
                                    ? RequestChannel::Https
                                    : RequestChannel::Http;
      HttpRequest disp_req = build_dispatcher_request(req, ch, remote_ip_);
      if (is_head) {
        disp_req.method = "GET";
      }
      awaiting_dispatch_ = true;
      auto self = this->shared_from_this();
      const bool posted = owner_.dispatch_pool.try_post(
          [self = std::move(self), disp_req = std::move(disp_req), http_version,
           keep_alive, is_head]() mutable {
            const auto exec = self->strand_;
            if (self->closing_.load(std::memory_order_acquire)) {
              asio::post(exec,
                         [self = std::move(self)]() { self->close_socket(); });
              return;
            }
            HttpResponse resp = self->owner_.dispatcher.dispatch(disp_req);
            asio::post(exec, [self = std::move(self), resp = std::move(resp),
                              http_version, keep_alive, is_head]() mutable {
              self->on_dispatch_complete(std::move(resp), http_version,
                                         keep_alive, is_head);
            });
          });
      if (!posted) {
        awaiting_dispatch_ = false;
        if (is_closing()) {
          close_socket();
          return;
        }
        async_write_and_close(
            make_beast_queue_full_response(corr_id, http_version, false));
      }
    }

    void dispatch_static_request(const http::request<http::string_body>& req,
                                 std::string_view raw_path,
                                 std::string_view corr_id,
                                 unsigned http_version, bool keep_alive,
                                 bool is_head) {
      const auto method_sv = req.method_string();
      StaticRequestParams static_params{
          .method = std::string(method_sv.data(), method_sv.size()),
          .raw_path = std::string(raw_path),
          .remote_ip = remote_ip_,
          .host = std::string(beast_header_or_empty(req, http::field::host)),
          .origin =
              std::string(beast_header_or_empty(req, http::field::origin)),
          .authorization = std::string(
              beast_header_or_empty(req, http::field::authorization)),
          .corr_id = std::string(corr_id),
      };
      auto self = this->shared_from_this();
      const bool posted = owner_.dispatch_pool.try_post(
          [self = std::move(self), params = std::move(static_params),
           http_version, keep_alive, is_head]() mutable {
            const auto exec = self->strand_;
            if (self->is_closing()) {
              asio::post(exec,
                         [self = std::move(self)]() { self->close_socket(); });
              return;
            }
            HttpResponse resp = self->owner_.serve_static_or_spa(params);
            asio::post(exec, [self = std::move(self), resp = std::move(resp),
                              http_version, keep_alive, is_head]() mutable {
              self->on_dispatch_complete(std::move(resp), http_version,
                                         keep_alive, is_head);
            });
          });
      if (!posted) {
        if (is_closing()) {
          close_socket();
          return;
        }
        async_write_and_close(
            make_beast_queue_full_response(corr_id, http_version, false));
      }
    }

    void on_dispatch_complete(HttpResponse response, unsigned http_version,
                              bool keep_alive, bool is_head) {
      const bool stopping = owner_.stopping.load(std::memory_order_acquire);
      const bool is_raw = response.raw_stream.has_value();
      if (closing_.load(std::memory_order_acquire) || stream_transferred_ ||
          (stopping && is_raw)) {
        response.raw_stream.reset();
        close_socket();
        return;
      }
      keep_alive = keep_alive && !stopping;
      awaiting_dispatch_ = stopping;  // Shields the last response.
      auto self = this->shared_from_this();
      async_write_http_response(
          stream_, strand_, owner_.dispatch_pool, std::move(response),
          http_version, keep_alive, is_head,
          stopping ? kShutdownWriteTimeout : kWriteTimeout,
          [self](std::chrono::seconds dur) {
            if (!self->stream_transferred_) {
              beast::get_lowest_layer(self->stream_).expires_after(dur);
            }
          },
          [self]() {
            if (!self->stream_transferred_) {
              beast::get_lowest_layer(self->stream_).expires_never();
            }
          },
          [self, is_raw]() {
            return is_raw ? self->is_closing()
                          : self->closing_.load(std::memory_order_acquire);
          },
          [self, keep_alive](beast::error_code write_ec) {
            if (write_ec || !keep_alive || self->is_closing()) {
              self->close_socket();
              return;
            }
            self->do_read();
          });
    }

    void handle_ws_upgrade(http::request<http::string_body> req,
                           std::string_view raw_query, std::string_view corr_id,
                           unsigned http_version) {
      if (!websocket::is_upgrade(req)) {
        async_write_and_close(make_beast_transport_error_response(
            TransportErrorCode::BadRequest,
            "Expected WebSocket Upgrade headers on /ws/stream", corr_id,
            http_version, false));
        return;
      }

      auto params = internal::parse_query_params(raw_query);
      if (!params.has_value()) {
        async_write_and_close(make_beast_api_error_response(
            map_transport_error(params.error()), corr_id, http_version, false));
        return;
      }

      std::string ticket;
      for (const auto& [key, val] : *params) {
        if (key == "token") {
          async_write_and_close(make_beast_transport_error_response(
              TransportErrorCode::InvalidWsTicket,
              "Query parameter 'token' is forbidden on /ws/stream; use "
              "single-use ?ticket= from POST /api/v1/auth/ws-ticket",
              corr_id, http_version, false));
          return;
        }
        if (key == "ticket") {
          ticket = val;
        }
      }

      const RequestChannel ch = owner_.config.tls_enabled
                                    ? RequestChannel::Https
                                    : RequestChannel::Http;
      const auto method_sv = req.method_string();
      const AuthRequestMeta meta{
          .channel = ch,
          .method = std::string_view(method_sv.data(), method_sv.size()),
          .path = "/ws/stream",
          .remote_ip = remote_ip_,
          .host_header = beast_header_or_empty(req, http::field::host),
          .origin_header = beast_header_or_empty(req, http::field::origin),
          .authorization_header =
              beast_header_or_empty(req, http::field::authorization),
          .is_public_boot_route = false,
      };
      if (auto auth_res = owner_.auth.authorize_ws_upgrade(meta, ticket);
          !auth_res.has_value()) {
        async_write_and_close(
            make_beast_api_error_response(map_transport_error(auth_res.error()),
                                          corr_id, http_version, false));
        return;
      }

      if (is_closing()) {
        close_socket();
        return;
      }

      const std::string client_id = owner_.next_ws_client_id();
      WsSessionConfig ws_cfg{
          .ws_client_id = client_id,
          .remote_address = remote_ip_,
          .node_id = owner_.config.node_id,
          .mode = owner_.config.mode,
          .authenticated = owner_.auth.auth_required(),
          .heartbeat_interval_s =
              owner_.heartbeat_interval_s.load(std::memory_order_acquire),
          .heartbeat_timeout_s =
              owner_.heartbeat_timeout_s.load(std::memory_order_acquire),
          .clock_now = owner_.config.clock_now,
      };
      WsSessionCallbacks ws_cbs{
          .on_connected =
              [&owner = owner_](const std::string& id,
                                const std::string& addr) {
                owner.on_ws_connected(id, addr);
              },
          .on_disconnected =
              [&owner = owner_](const std::string& id,
                                const std::string& reason) {
                owner.on_ws_disconnected(id, reason);
              },
          .on_preview_wanted =
              [&owner = owner_](bool wanted) {
                owner.on_preview_wanted(wanted);
              },
      };

      // Mark stream transferred on strand before moving stream_ so any
      // queued force_close() lambda never touches the moved-from stream_.
      stream_transferred_ = true;

      std::shared_ptr<WsSession> session;
      if constexpr (std::is_same_v<StreamT, ssl::stream<beast::tcp_stream>>) {
        session = create_tls_ws_session(std::move(stream_), std::move(ws_cfg),
                                        std::move(ws_cbs));
      } else {
        session = create_plain_ws_session(std::move(stream_), std::move(ws_cfg),
                                          std::move(ws_cbs));
      }

      // Atomically unregister HTTP conn and register WS session under
      // sessions_mutex so stop() can never miss a session mid-upgrade.
      if (!owner_.transition_http_to_ws(conn_id_, client_id, session)) {
        session->close("shutdown");
        return;
      }
      session->start(std::move(req));
    }

    void close_socket() {
      if (stream_transferred_) {
        return;
      }
      beast::get_lowest_layer(stream_).cancel();
      beast::error_code ec;
      auto& sock = beast::get_lowest_layer(stream_).socket();
      if (sock.is_open()) {
        sock.shutdown(tcp::socket::shutdown_both, ec);
        sock.close(ec);
      }
    }

    Impl& owner_;
    std::uint64_t conn_id_ = 0;
    const asio::any_io_executor strand_;
    StreamT stream_;
    beast::flat_buffer buffer_;
    std::optional<http::request_parser<http::string_body>> parser_;
    std::string remote_ip_;
    std::atomic<bool> closing_{false};
    // Strand-only: force_close() must leave the pending response alone.
    bool awaiting_dispatch_ = false;
    bool stream_transferred_ = false;
  };

  void start_accept() {
    if (stopping.load(std::memory_order_acquire) || !acceptor ||
        !acceptor_strand.has_value()) {
      return;
    }
    acceptor->async_accept(
        asio::make_strand(ioc),
        asio::bind_executor(*acceptor_strand, [this](beast::error_code ec,
                                                     tcp::socket socket) {
          if (stopping.load(std::memory_order_acquire)) {
            boost::system::error_code close_ec;
            close_ec = socket.close(close_ec);
            return;
          }
          if (!ec) {
            boost::system::error_code ep_ec;
            const auto ep = socket.remote_endpoint(ep_ec);
            if (ep_ec) {
              // Fail closed: never synthesize a loopback IP on endpoint error.
              boost::system::error_code close_ec;
              close_ec = socket.close(close_ec);
            } else {
              // Nagle's algorithm would send small preview frames in clumps.
              // The connection still works without this, so errors are ignored.
              boost::system::error_code nodelay_ec;
              nodelay_ec = socket.set_option(tcp::no_delay(true), nodelay_ec);
              const std::string remote_ip = ep.address().to_string();
              const std::uint64_t cid =
                  next_conn_id.fetch_add(1U, std::memory_order_relaxed);
              if (config.tls_enabled && tls_ctx != nullptr) {
                ssl::stream<beast::tcp_stream> tls_stream(
                    beast::tcp_stream(std::move(socket)), *tls_ctx);
                auto conn = std::make_shared<
                    HttpConnection<ssl::stream<beast::tcp_stream>>>(
                    *this, cid, std::move(tls_stream), remote_ip);
                conn->start();
              } else {
                beast::tcp_stream plain_stream(std::move(socket));
                auto conn = std::make_shared<HttpConnection<beast::tcp_stream>>(
                    *this, cid, std::move(plain_stream), remote_ip);
                conn->start();
              }
            }
          }
          if (stopping.load(std::memory_order_acquire) ||
              ec == asio::error::operation_aborted) {
            return;
          }
          if (ec && ec != asio::error::connection_aborted) {
            schedule_accept_retry();
            return;
          }
          start_accept();
        }));
  }

  void schedule_accept_retry() {
    if (!acceptor_strand.has_value()) {
      return;
    }
    accept_retry_timer.expires_after(kAcceptRetryDelay);
    accept_retry_timer.async_wait(
        asio::bind_executor(*acceptor_strand, [this](beast::error_code ec) {
          if (!ec) {
            start_accept();
          }
        }));
  }

  ApiDispatcher& dispatcher;
  AuthMiddleware& auth;
  BeastServerConfig config;
  BeastServerCallbacks callbacks;

  asio::io_context ioc{static_cast<int>(kIoWorkerThreads)};
  std::optional<asio::executor_work_guard<asio::io_context::executor_type>>
      work_guard;
  std::optional<asio::strand<asio::io_context::executor_type>> acceptor_strand;
  asio::steady_timer accept_retry_timer{ioc};
  std::unique_ptr<ssl::context> tls_ctx;
  std::unique_ptr<tcp::acceptor> acceptor;
  std::vector<std::thread> workers;
  DispatchWorkerPool dispatch_pool;

  std::atomic<bool> running{false};
  std::atomic<bool> stopping{false};
  std::atomic<std::size_t> preview_clients{0};
  std::atomic<std::uint16_t> bound_port{0U};
  std::atomic<std::uint32_t> heartbeat_interval_s{15U};
  std::atomic<std::uint32_t> heartbeat_timeout_s{30U};
  std::atomic<std::uint64_t> max_request_body_bytes{1048576U};
  std::atomic<std::uint64_t> total_http_requests{0U};
  std::atomic<std::uint64_t> next_conn_id{1U};
  std::atomic<std::uint64_t> next_ws_seq{1U};

  mutable std::mutex sessions_mutex;
  bool stopping_sessions = false;
  std::unordered_map<std::uint64_t, std::weak_ptr<IHttpConnection>> http_conns;
  std::unordered_map<std::string, std::shared_ptr<WsSession>> ws_sessions;
  std::unordered_map<std::string, bool> connected_ws_ids;
};

BeastServer::BeastServer(ApiDispatcher& dispatcher, AuthMiddleware& auth,
                         BeastServerConfig config,
                         BeastServerCallbacks callbacks)
    : impl_(std::make_unique<Impl>(dispatcher, auth, std::move(config),
                                   std::move(callbacks))) {}

BeastServer::~BeastServer() {
  try {
    stop();
  } catch (...) {
    return;
  }
}

TransportResult<void> BeastServer::check_port_free(const std::string& bind_host,
                                                   std::uint16_t port) {
  // Binding alone detects a listener and never accepts a client by accident.
  asio::io_context ioc;
  const auto bound = bind_acceptor(ioc, bind_host, port);
  if (!bound.has_value()) {
    return std::unexpected(bound.error());
  }
  return {};
}

TransportResult<void> BeastServer::start() {
  if (impl_->running.load(std::memory_order_acquire)) {
    return std::unexpected(make_server_error(TransportErrorCode::BindFailed,
                                             "BeastServer is already running"));
  }

  if (impl_->config.tls_enabled) {
    auto ctx_res = create_tls_context(impl_->config.tls_cert_path,
                                      impl_->config.tls_key_path);
    if (!ctx_res.has_value()) {
      return std::unexpected(std::move(ctx_res.error()));
    }
    impl_->tls_ctx = std::move(*ctx_res);
  } else {
    impl_->tls_ctx.reset();
  }

  impl_->ioc.restart();
  impl_->stopping.store(false, std::memory_order_release);
  {
    std::scoped_lock lk(impl_->sessions_mutex);
    impl_->stopping_sessions = false;
  }

  auto bound = bind_acceptor(impl_->ioc, impl_->config.bind_host,
                             impl_->config.http_port);
  if (!bound.has_value()) {
    return std::unexpected(std::move(bound.error()));
  }
  auto acc = std::move(*bound);
  boost::system::error_code ec;
  ec = acc->listen(asio::socket_base::max_listen_connections, ec);
  if (ec) {
    return std::unexpected(
        make_server_error(TransportErrorCode::BindFailed,
                          "Failed to listen on TCP acceptor: " + ec.message()));
  }
  const auto local_ep = acc->local_endpoint(ec);
  if (ec) {
    return std::unexpected(
        make_server_error(TransportErrorCode::BindFailed,
                          "Failed to query bound TCP port: " + ec.message()));
  }
  impl_->bound_port.store(local_ep.port(), std::memory_order_release);
  impl_->acceptor_strand.emplace(asio::make_strand(impl_->ioc));
  impl_->acceptor = std::move(acc);
  impl_->work_guard.emplace(asio::make_work_guard(impl_->ioc));
  impl_->dispatch_pool.start(kDispatchWorkerThreads, kDispatchQueueCapacity);
  impl_->running.store(true, std::memory_order_release);

  asio::post(*impl_->acceptor_strand, [this]() { impl_->start_accept(); });

  impl_->workers.reserve(kIoWorkerThreads);
  for (std::size_t i = 0; i < kIoWorkerThreads; ++i) {
    impl_->workers.emplace_back(
        [this]() { run_io_context_guarded(impl_->ioc); });
  }
  return {};
}

void BeastServer::begin_stop() noexcept {
  impl_->stopping.store(true, std::memory_order_release);
}

void BeastServer::stop() {
  if (!impl_->running.exchange(false, std::memory_order_acq_rel)) {
    return;
  }
  impl_->stopping.store(true, std::memory_order_release);

  if (impl_->acceptor != nullptr && impl_->acceptor_strand.has_value()) {
    auto* acc_ptr = impl_->acceptor.get();
    asio::post(*impl_->acceptor_strand, [this, acc_ptr]() {
      impl_->accept_retry_timer.cancel();
      boost::system::error_code ec;
      ec = acc_ptr->cancel(ec);
      ec = acc_ptr->close(ec);
    });
  }

  std::vector<std::shared_ptr<WsSession>> sessions;
  std::vector<std::shared_ptr<IHttpConnection>> conns;
  {
    std::scoped_lock lk(impl_->sessions_mutex);
    impl_->stopping_sessions = true;
    sessions.reserve(impl_->ws_sessions.size());
    for (const auto& [id, sess] : impl_->ws_sessions) {
      if (sess != nullptr) {
        sessions.push_back(sess);
      }
    }
    conns.reserve(impl_->http_conns.size());
    for (const auto& [id, weak] : impl_->http_conns) {
      if (auto locked = weak.lock()) {
        conns.push_back(std::move(locked));
      }
    }
  }
  for (const auto& sess : sessions) {
    sess->close("shutdown");
  }
  for (const auto& conn : conns) {
    conn->force_close();
  }

  // Drain dispatch workers while io_context threads are still running so any
  // completing dispatch task can post cleanup cleanly onto connection strands.
  impl_->dispatch_pool.stop();
  conns.clear();
  sessions.clear();

  impl_->work_guard.reset();
  for (auto& t : impl_->workers) {
    if (t.joinable()) {
      t.join();
    }
  }
  impl_->workers.clear();
  impl_->acceptor.reset();
  impl_->tls_ctx.reset();
  impl_->bound_port.store(0U, std::memory_order_release);
}

bool BeastServer::is_running() const noexcept {
  return impl_->running.load(std::memory_order_acquire);
}

std::uint16_t BeastServer::bound_port() const noexcept {
  return impl_->bound_port.load(std::memory_order_acquire);
}

bool BeastServer::tls_enabled() const noexcept {
  return impl_->config.tls_enabled;
}

void BeastServer::broadcast_text_event(
    const std::shared_ptr<const std::string>& json_text) {
  if (!json_text || !impl_->running.load(std::memory_order_acquire)) {
    return;
  }
  std::vector<std::shared_ptr<WsSession>> snapshot;
  {
    std::scoped_lock lk(impl_->sessions_mutex);
    snapshot.reserve(impl_->ws_sessions.size());
    for (const auto& [id, sess] : impl_->ws_sessions) {
      if (sess != nullptr) {
        snapshot.push_back(sess);
      }
    }
  }
  for (const auto& sess : snapshot) {
    sess->enqueue_text_event(json_text);
  }
}

std::size_t BeastServer::preview_client_count() const noexcept {
  return impl_->preview_clients.load(std::memory_order_acquire);
}

void BeastServer::broadcast_preview_frame(
    const std::shared_ptr<const std::vector<std::byte>>& frame) {
  if (!frame || !impl_->running.load(std::memory_order_acquire)) {
    return;
  }
  std::vector<std::shared_ptr<WsSession>> snapshot;
  {
    std::scoped_lock lk(impl_->sessions_mutex);
    snapshot.reserve(impl_->ws_sessions.size());
    for (const auto& [id, sess] : impl_->ws_sessions) {
      if (sess != nullptr) {
        snapshot.push_back(sess);
      }
    }
  }
  for (const auto& sess : snapshot) {
    sess->enqueue_preview_frame(frame);
  }
}

void BeastServer::update_heartbeat_config(std::uint32_t interval_s,
                                          std::uint32_t timeout_s) {
  const std::uint32_t safe_interval = std::max<std::uint32_t>(1U, interval_s);
  const std::uint32_t safe_timeout =
      std::max<std::uint32_t>(safe_interval + 1U, timeout_s);
  impl_->heartbeat_interval_s.store(safe_interval, std::memory_order_release);
  impl_->heartbeat_timeout_s.store(safe_timeout, std::memory_order_release);

  std::vector<std::shared_ptr<WsSession>> snapshot;
  {
    std::scoped_lock lk(impl_->sessions_mutex);
    snapshot.reserve(impl_->ws_sessions.size());
    for (const auto& [id, sess] : impl_->ws_sessions) {
      if (sess != nullptr) {
        snapshot.push_back(sess);
      }
    }
  }
  for (const auto& sess : snapshot) {
    sess->update_heartbeat_config(safe_interval, safe_timeout);
  }
}

void BeastServer::set_max_request_body_bytes(std::uint64_t max_bytes) {
  impl_->max_request_body_bytes.store(max_bytes, std::memory_order_release);
}

std::size_t BeastServer::active_ws_client_count() const {
  std::scoped_lock lk(impl_->sessions_mutex);
  return impl_->connected_ws_ids.size();
}

std::vector<ClientConnectionSummary> BeastServer::client_summaries() const {
  std::vector<std::shared_ptr<WsSession>> snapshot;
  {
    std::scoped_lock lk(impl_->sessions_mutex);
    snapshot.reserve(impl_->ws_sessions.size());
    for (const auto& [id, sess] : impl_->ws_sessions) {
      if (sess != nullptr && impl_->connected_ws_ids.contains(id)) {
        snapshot.push_back(sess);
      }
    }
  }
  std::vector<ClientConnectionSummary> out;
  out.reserve(snapshot.size());
  for (const auto& sess : snapshot) {
    out.push_back(sess->summary());
  }
  return out;
}

std::uint64_t BeastServer::total_http_requests() const noexcept {
  return impl_->total_http_requests.load(std::memory_order_acquire);
}

}  // namespace ws::details::transport
