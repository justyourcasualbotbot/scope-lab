#include "details/systems/transport/beast_server.h"

#include <openssl/ssl.h>

#include <algorithm>
#include <atomic>
#include <boost/asio/bind_executor.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/address.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ssl/context.hpp>
#include <boost/asio/ssl/stream.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/ssl.hpp>
#include <boost/beast/websocket.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "details/common/string_helpers.h"
#include "details/systems/transport/api_dispatcher_internal.h"
#include "details/systems/transport/api_error_mapper.h"
#include "details/systems/transport/http_connection.h"
#include "details/systems/transport/http_listener.h"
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
            std::max<std::uint32_t>(2U, config.ws_heartbeat_timeout_s)) {
    listener.max_request_body_bytes.store(config.max_request_body_bytes,
                                          std::memory_order_release);
    listener.header_timeout = config.limits.header_timeout;
    listener.refusals = RefusalLog(config.limits.report_interval);
  }

  [[nodiscard]] RequestChannel channel() const noexcept {
    return config.tls_enabled ? RequestChannel::Https : RequestChannel::Http;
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
    (void)listener.dispatch_pool.try_post(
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
    const AuthRequestMeta auth_meta{
        .channel = channel(),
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

  [[nodiscard]] std::vector<std::shared_ptr<WsSession>> session_snapshot()
      const {
    std::scoped_lock lk(sessions_mutex);
    std::vector<std::shared_ptr<WsSession>> snapshot;
    snapshot.reserve(ws_sessions.size());
    for (const auto& [id, sess] : ws_sessions) {
      if (sess != nullptr) {
        snapshot.push_back(sess);
      }
    }
    return snapshot;
  }

  template <typename StreamT>
  class Connection final : public HttpConnection<StreamT> {
    static constexpr bool kTls =
        std::is_same_v<StreamT, ssl::stream<beast::tcp_stream>>;
    using Base = HttpConnection<StreamT>;
    using Request = typename Base::Request;

   public:
    Connection(Impl& owner, StreamT&& stream, ConnectionSlot slot,
               std::string remote_ip)
        : Base(owner.listener, std::move(stream), std::move(slot)),
          owner_(owner),
          remote_ip_(std::move(remote_ip)) {}

   private:
    [[nodiscard]] std::shared_ptr<Connection> self_ptr() {
      return std::static_pointer_cast<Connection>(this->shared_from_this());
    }

    void begin() override {
      if constexpr (kTls) {
        if (this->is_closing()) {
          this->close_socket();
          return;
        }
        this->stream().async_handshake(
            ssl::stream_base::server,
            asio::bind_executor(this->strand(),
                                [self = self_ptr()](beast::error_code ec) {
                                  if (ec || self->is_closing()) {
                                    self->close_socket();
                                    return;
                                  }
                                  self->do_read();
                                }));
      } else {
        this->do_read();
      }
    }

    void handle_request(Request req, ReplyContext reply) override {
      const auto target_sv = req.target();
      const std::string_view full_target(target_sv.data(), target_sv.size());
      const auto [raw_path, raw_query] = split_target(full_target);

      // 1. WebSocket /ws/stream upgrade path
      if (raw_path == "/ws/stream") {
        handle_ws_upgrade(std::move(req), raw_query, reply);
        return;
      }

      owner_.listener.total_requests.fetch_add(1U, std::memory_order_relaxed);

      // 2. REST API /api/v1/* routes -> offload blocking ApiDispatcher onto
      // bounded DispatchWorkerPool (never block io_context threads).
      if (raw_path == "/api/v1" || raw_path.starts_with("/api/v1/") ||
          raw_path.starts_with("/api/")) {
        this->respond_from_worker(
            [&dispatcher = owner_.dispatcher,
             disp_req =
                 build_api_request(req, owner_.channel(), remote_ip_)]() {
              return dispatcher.dispatch(disp_req);
            },
            reply, /*owed=*/true);
        return;
      }

      // 3. Static ui/dist/ serving + SPA fallback -> offload disk I/O onto
      // bounded DispatchWorkerPool.
      const auto method_sv = req.method_string();
      const std::string_view method(method_sv.data(), method_sv.size());
      if (req.method() == http::verb::get || reply.head_only) {
        StaticRequestParams params{
            .method = std::string(method),
            .raw_path = std::string(raw_path),
            .remote_ip = remote_ip_,
            .host = std::string(host_header_or_empty(req)),
            .origin =
                std::string(beast_header_or_empty(req, http::field::origin)),
            .authorization = std::string(
                beast_header_or_empty(req, http::field::authorization)),
            .corr_id = reply.correlation_id,
        };
        this->respond_from_worker(
            [&owner = owner_, params = std::move(params)]() {
              return owner.serve_static_or_spa(params);
            },
            reply, /*owed=*/false);
        return;
      }

      // 4. Non-GET/HEAD unknown non-API routes (fast in-memory check)
      const AuthRequestMeta auth_meta{
          .channel = owner_.channel(),
          .method = method,
          .path = raw_path,
          .remote_ip = remote_ip_,
          .host_header = host_header_or_empty(req),
          .origin_header = beast_header_or_empty(req, http::field::origin),
          .authorization_header =
              beast_header_or_empty(req, http::field::authorization),
          .is_public_boot_route = false,
      };
      HttpResponse response;
      if (auto ok = owner_.auth.authorize_http(auth_meta); !ok.has_value()) {
        response = internal::error_response(map_transport_error(ok.error()),
                                            reply.correlation_id);
      } else {
        response = internal::transport_error_response(
            TransportErrorCode::NotFound,
            "Unknown route: " + std::string(raw_path), reply.correlation_id);
      }
      this->respond(std::move(response), reply);
    }

    void handle_ws_upgrade(Request req, std::string_view raw_query,
                           const ReplyContext& reply) {
      const std::string& corr_id = reply.correlation_id;
      const unsigned http_version = reply.http_version;
      if (!websocket::is_upgrade(req)) {
        this->async_write_and_close(make_beast_transport_error_response(
            TransportErrorCode::BadRequest,
            "Expected WebSocket Upgrade headers on /ws/stream", corr_id,
            http_version, false));
        return;
      }

      auto params = internal::parse_query_params(raw_query);
      if (!params.has_value()) {
        this->async_write_and_close(make_beast_api_error_response(
            map_transport_error(params.error()), corr_id, http_version, false));
        return;
      }

      std::string ticket;
      for (const auto& [key, val] : *params) {
        if (key == "token") {
          this->async_write_and_close(make_beast_transport_error_response(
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

      const auto method_sv = req.method_string();
      const AuthRequestMeta meta{
          .channel = owner_.channel(),
          .method = std::string_view(method_sv.data(), method_sv.size()),
          .path = "/ws/stream",
          .remote_ip = remote_ip_,
          .host_header = host_header_or_empty(req),
          .origin_header = beast_header_or_empty(req, http::field::origin),
          .authorization_header =
              beast_header_or_empty(req, http::field::authorization),
          .is_public_boot_route = false,
      };
      if (auto auth_res = owner_.auth.authorize_ws_upgrade(meta, ticket);
          !auth_res.has_value()) {
        this->async_write_and_close(
            make_beast_api_error_response(map_transport_error(auth_res.error()),
                                          corr_id, http_version, false));
        return;
      }

      if (this->is_closing()) {
        this->close_socket();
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
          .connection_slot = this->release_slot(),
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

      std::shared_ptr<WsSession> session;
      if constexpr (kTls) {
        session = create_tls_ws_session(this->release_stream(),
                                        std::move(ws_cfg), std::move(ws_cbs));
      } else {
        session = create_plain_ws_session(this->release_stream(),
                                          std::move(ws_cfg), std::move(ws_cbs));
      }

      // In one step with leaving the registry, so stop() can never miss a
      // session mid-upgrade. The address is checked once more: a change of
      // allowed_cidrs since the check above may not have seen this session.
      if (!owner_.listener.connections.hand_over(
              this,
              [&]() {
                std::scoped_lock lk(owner_.sessions_mutex);
                owner_.ws_sessions[client_id] = session;
              }) ||
          !owner_.auth.peer_allowed(remote_ip_)) {
        session->close("shutdown");
        return;
      }
      session->start(std::move(req));
    }

    Impl& owner_;
    const std::string remote_ip_;
  };

  template <typename StreamT>
  void start_connection(StreamT&& stream, ConnectionSlot slot,
                        const std::string& remote_ip) {
    std::make_shared<Connection<StreamT>>(*this, std::forward<StreamT>(stream),
                                          std::move(slot), remote_ip)
        ->start();
  }

  void on_socket(tcp::socket socket) {
    boost::system::error_code ec;
    const auto ep = socket.remote_endpoint(ec);
    if (ec) {
      // Fail closed: never synthesize a loopback IP on endpoint error. The
      // socket closes as it goes out of scope.
      return;
    }
    const std::string remote_ip = ep.address().to_string();
    // Refused before TLS and before anything is read. Every request is checked
    // again later, as the list can change while running.
    if (!auth.peer_allowed(remote_ip)) {
      listener.refusals.refused(remote_ip, "not in allowed_cidrs");
      return;
    }
    // Behind a proxy, all users share its address.
    auto slot = limiter.acquire(
        config.behind_tls_proxy
            ? std::string{}
            : peer_limit_key(ep.address(), config.limits.exempt_loopback));
    if (!slot.has_value()) {
      listener.refusals.refused(remote_ip, slot.error());
      return;
    }
    // Nagle's algorithm would send small preview frames in clumps. The
    // connection still works without this, so errors are ignored.
    ec = socket.set_option(tcp::no_delay(true), ec);
    if (config.tls_enabled && tls_ctx != nullptr) {
      start_connection(ssl::stream<beast::tcp_stream>(
                           beast::tcp_stream(std::move(socket)), *tls_ctx),
                       std::move(*slot), remote_ip);
    } else {
      start_connection(beast::tcp_stream(std::move(socket)), std::move(*slot),
                       remote_ip);
    }
  }

  ApiDispatcher& dispatcher;
  AuthMiddleware& auth;
  BeastServerConfig config;
  BeastServerCallbacks callbacks;

  std::atomic<std::size_t> preview_clients{0};
  std::atomic<std::uint16_t> bound_port{0U};
  std::atomic<std::uint32_t> heartbeat_interval_s{15U};
  std::atomic<std::uint32_t> heartbeat_timeout_s{30U};
  std::atomic<std::uint64_t> next_ws_seq{1U};

  mutable std::mutex sessions_mutex;
  std::unordered_map<std::string, std::shared_ptr<WsSession>> ws_sessions;
  std::unordered_map<std::string, bool> connected_ws_ids;

  ConnectionLimiter limiter{config.limits.total, config.limits.per_address,
                            config.limits.reserved};

  // Before the listener, whose connections may still use it.
  std::unique_ptr<ssl::context> tls_ctx;
  HttpListener<tcp> listener;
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
  if (impl_->listener.running()) {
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

  impl_->listener.prepare();
  auto bound = bind_acceptor(impl_->listener.io(), impl_->config.bind_host,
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
  impl_->listener.serve(std::move(acc),
                        {.io = kIoWorkerThreads,
                         .workers = kDispatchWorkerThreads,
                         .queue = kDispatchQueueCapacity},
                        [impl = impl_.get()](tcp::socket socket) {
                          impl->on_socket(std::move(socket));
                        });
  return {};
}

void BeastServer::begin_stop() noexcept {
  impl_->listener.stopping.store(true, std::memory_order_release);
}

void BeastServer::stop() {
  // The snapshot must not outlive this step: a session closed mid-handshake
  // holds a 30 s timer until it is destroyed, and stop() would wait for it.
  if (!impl_->listener.stop([this]() {
        for (const auto& sess : impl_->session_snapshot()) {
          sess->close("shutdown");
        }
      })) {
    return;
  }
  // A session still listed would be destroyed after the listener's
  // io_context. Destroyed outside the lock, which its destructor takes.
  std::unordered_map<std::string, std::shared_ptr<WsSession>> left;
  {
    std::scoped_lock lk(impl_->sessions_mutex);
    left.swap(impl_->ws_sessions);
  }
  left.clear();
  impl_->tls_ctx.reset();
  impl_->bound_port.store(0U, std::memory_order_release);
}

bool BeastServer::is_running() const noexcept {
  return impl_->listener.running();
}

std::uint16_t BeastServer::bound_port() const noexcept {
  return impl_->bound_port.load(std::memory_order_acquire);
}

bool BeastServer::tls_enabled() const noexcept {
  return impl_->config.tls_enabled;
}

void BeastServer::broadcast_text_event(
    const std::shared_ptr<const std::string>& json_text) {
  if (!json_text || !impl_->listener.running()) {
    return;
  }
  for (const auto& sess : impl_->session_snapshot()) {
    sess->enqueue_text_event(json_text);
  }
}

std::size_t BeastServer::preview_client_count() const noexcept {
  return impl_->preview_clients.load(std::memory_order_acquire);
}

void BeastServer::broadcast_preview_frame(
    const std::shared_ptr<const std::vector<std::byte>>& frame) {
  if (!frame || !impl_->listener.running()) {
    return;
  }
  for (const auto& sess : impl_->session_snapshot()) {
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
  for (const auto& sess : impl_->session_snapshot()) {
    sess->update_heartbeat_config(safe_interval, safe_timeout);
  }
}

void BeastServer::close_disallowed_clients() {
  for (const auto& sess : impl_->session_snapshot()) {
    if (!impl_->auth.peer_allowed(sess->summary().remote_address)) {
      sess->close("not in allowed_cidrs");
    }
  }
}

void BeastServer::set_max_request_body_bytes(std::uint64_t max_bytes) {
  impl_->listener.max_request_body_bytes.store(max_bytes,
                                               std::memory_order_release);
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

std::size_t BeastServer::open_connections() const {
  return impl_->limiter.open();
}

std::uint64_t BeastServer::total_http_requests() const noexcept {
  return impl_->listener.total_requests.load(std::memory_order_acquire);
}

}  // namespace ws::details::transport
