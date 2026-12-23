#include "details/systems/transport/uds_server.h"

#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <atomic>
#include <boost/asio/bind_executor.hpp>
#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/local/stream_protocol.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/strand.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "details/platform/platform.h"
#include "details/systems/transport/http_stream_helpers.h"

namespace ws::details::transport {

namespace {

namespace asio = boost::asio;
namespace beast = boost::beast;
namespace http = beast::http;
using local_stream = asio::local::stream_protocol;

using ws::systems::transport::TransportError;
using ws::systems::transport::TransportErrorCode;
using ws::systems::transport::TransportResult;

constexpr std::size_t kUdsWorkerThreads = 2U;

[[nodiscard]] TransportError make_uds_error(TransportErrorCode code,
                                            std::string message) {
  return ws::make_error(code, std::move(message), std::string("transport"));
}

// Safely inspects an existing UDS path via ::lstat:
//   - If ENOENT: ready to bind.
//   - If non-socket (regular file, dir, symlink, etc.): REFUSE (never unlink).
//   - If socket: probes with non-blocking AF_UNIX connect(); if active listener
//     exists -> REFUSE; if ECONNREFUSED (stale socket) -> unlink safely.
[[nodiscard]] TransportResult<void> prepare_uds_bind_path(
    const std::filesystem::path& path) {
  const std::string path_str = path.string();
  if (path_str.empty() || path_str.size() >= sizeof(sockaddr_un::sun_path)) {
    return std::unexpected(make_uds_error(
        TransportErrorCode::BindFailed,
        "Resolved UDS path length is invalid for AF_UNIX: '" + path_str + "'"));
  }

  struct ::stat st{};
  if (::lstat(path_str.c_str(), &st) != 0) {
    if (errno == ENOENT) {
      return {};
    }
    return std::unexpected(make_uds_error(TransportErrorCode::BindFailed,
                                          "lstat failed on UDS path '" +
                                              path_str +
                                              "': " + std::strerror(errno)));
  }

  if (!S_ISSOCK(st.st_mode)) {
    return std::unexpected(
        make_uds_error(TransportErrorCode::BindFailed,
                       "Refusing to bind UDS over existing non-socket path: '" +
                           path_str + "'"));
  }

  const int probe_fd =
      ::socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
  if (probe_fd < 0) {
    return std::unexpected(
        make_uds_error(TransportErrorCode::BindFailed,
                       std::string("Failed to create AF_UNIX probe socket: ") +
                           std::strerror(errno)));
  }

  sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  std::memcpy(addr.sun_path, path_str.c_str(), path_str.size() + 1U);

  const int rc = ::connect(probe_fd, reinterpret_cast<const sockaddr*>(&addr),
                           sizeof(addr));
  const int connect_err = (rc == 0) ? 0 : errno;
  ::close(probe_fd);

  if (rc == 0 || connect_err == EINPROGRESS || connect_err == EAGAIN) {
    return std::unexpected(make_uds_error(
        TransportErrorCode::BindFailed,
        "UDS socket path is already actively listened on: '" + path_str + "'"));
  }
  if (connect_err != ECONNREFUSED && connect_err != ENOENT) {
    return std::unexpected(
        make_uds_error(TransportErrorCode::BindFailed,
                       "Refusing to remove existing UDS socket '" + path_str +
                           "': " + std::strerror(connect_err)));
  }

  if (::unlink(path_str.c_str()) != 0 && errno != ENOENT) {
    return std::unexpected(make_uds_error(
        TransportErrorCode::BindFailed, "Failed to unlink stale UDS socket '" +
                                            path_str +
                                            "': " + std::strerror(errno)));
  }
  return {};
}

class IUdsConnection {
 public:
  virtual ~IUdsConnection() = default;
  virtual void force_close() = 0;
};

}  // namespace

struct UdsServer::Impl {
  Impl(ApiDispatcher& disp, UdsServerConfig cfg)
      : dispatcher(disp),
        config(std::move(cfg)),
        max_request_body_bytes(config.max_request_body_bytes) {}

  void register_conn(std::uint64_t id, const std::weak_ptr<IUdsConnection>& c) {
    std::scoped_lock lk(conn_mutex);
    conns[id] = c;
  }

  void unregister_conn(std::uint64_t id) {
    std::scoped_lock lk(conn_mutex);
    conns.erase(id);
  }

  class UdsConnection final
      : public IUdsConnection,
        public std::enable_shared_from_this<UdsConnection> {
   public:
    UdsConnection(Impl& owner, std::uint64_t conn_id,
                  local_stream::socket&& sock)
        : owner_(owner), conn_id_(conn_id), socket_(std::move(sock)) {}

    ~UdsConnection() override { owner_.unregister_conn(conn_id_); }

    void start() {
      owner_.register_conn(conn_id_, this->weak_from_this());
      auto self = this->shared_from_this();
      asio::post(socket_.get_executor(),
                 [self = std::move(self)]() { self->do_read(); });
    }

    void force_close() override {
      closing_.store(true, std::memory_order_release);
      auto self = this->shared_from_this();
      asio::post(socket_.get_executor(), [self = std::move(self)]() {
        boost::system::error_code ec;
        if (self->socket_.is_open()) {
          ec = self->socket_.shutdown(local_stream::socket::shutdown_both, ec);
          ec = self->socket_.close(ec);
        }
      });
    }

   private:
    void do_read() {
      if (closing_.load(std::memory_order_acquire) ||
          owner_.stopping.load(std::memory_order_acquire)) {
        return;
      }
      auto& parser = parser_.emplace();
      parser.body_limit(
          owner_.max_request_body_bytes.load(std::memory_order_acquire));

      auto self = this->shared_from_this();
      http::async_read(
          socket_, buffer_, parser,
          [self = std::move(self)](beast::error_code ec, std::size_t) {
            self->on_read(ec);
          });
    }

    void on_read(beast::error_code ec) {
      if (ec == http::error::end_of_stream ||
          closing_.load(std::memory_order_acquire) ||
          owner_.stopping.load(std::memory_order_acquire)) {
        close_socket();
        return;
      }
      if (ec == http::error::body_limit) {
        beast::error_code write_ec;
        auto res = make_beast_transport_error_response(
            TransportErrorCode::BadRequest,
            "Request body exceeds max_request_body_bytes", {}, 11U, false);
        http::write(socket_, res, write_ec);
        close_socket();
        return;
      }
      if (ec) {
        if (ec != asio::error::operation_aborted &&
            ec != asio::error::connection_reset && ec != asio::error::eof) {
          beast::error_code write_ec;
          auto res = make_beast_transport_error_response(
              TransportErrorCode::BadRequest,
              "Malformed HTTP request over UDS: " + ec.message(), {}, 11U,
              false);
          http::write(socket_, res, write_ec);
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
      const bool is_head = (req.method() == http::verb::head);

      owner_.total_uds_requests.fetch_add(1U, std::memory_order_relaxed);
      HttpRequest disp_req =
          build_dispatcher_request(req, RequestChannel::Uds, "uds");
      if (is_head) {
        disp_req.method = "GET";
      }
      HttpResponse response = owner_.dispatcher.dispatch(disp_req);

      const beast::error_code write_ec = write_http_response_sync(
          socket_, std::move(response), http_version, keep_alive, is_head);
      if (write_ec || !keep_alive ||
          owner_.stopping.load(std::memory_order_acquire)) {
        close_socket();
        return;
      }
      do_read();
    }

    void close_socket() noexcept {
      boost::system::error_code ec;
      if (socket_.is_open()) {
        ec = socket_.shutdown(local_stream::socket::shutdown_both, ec);
        ec = socket_.close(ec);
      }
    }

    Impl& owner_;
    std::uint64_t conn_id_ = 0;
    local_stream::socket socket_;
    beast::flat_buffer buffer_;
    std::optional<http::request_parser<http::string_body>> parser_;
    std::atomic<bool> closing_{false};
  };

  void start_accept() {
    if (stopping.load(std::memory_order_acquire) || !acceptor ||
        !acceptor_strand.has_value()) {
      return;
    }
    acceptor->async_accept(
        asio::make_strand(ioc),
        asio::bind_executor(
            *acceptor_strand,
            [this](beast::error_code ec, local_stream::socket sock) {
              if (stopping.load(std::memory_order_acquire)) {
                return;
              }
              if (!ec) {
                const std::uint64_t cid =
                    next_conn_id.fetch_add(1U, std::memory_order_relaxed);
                auto conn = std::make_shared<UdsConnection>(*this, cid,
                                                            std::move(sock));
                conn->start();
              }
              if (!stopping.load(std::memory_order_acquire) &&
                  ec != asio::error::operation_aborted) {
                start_accept();
              }
            }));
  }

  ApiDispatcher& dispatcher;
  UdsServerConfig config;

  asio::io_context ioc{static_cast<int>(kUdsWorkerThreads)};
  std::optional<asio::executor_work_guard<asio::io_context::executor_type>>
      work_guard;
  std::optional<asio::strand<asio::io_context::executor_type>> acceptor_strand;
  std::unique_ptr<local_stream::acceptor> acceptor;
  std::vector<std::thread> workers;

  mutable std::mutex path_mutex;
  std::filesystem::path bound_path;
  bool owns_socket_file = false;

  std::atomic<bool> running{false};
  std::atomic<bool> stopping{false};
  std::atomic<std::uint64_t> max_request_body_bytes{1048576U};
  std::atomic<std::uint64_t> total_uds_requests{0U};
  std::atomic<std::uint64_t> next_conn_id{1U};

  mutable std::mutex conn_mutex;
  std::unordered_map<std::uint64_t, std::weak_ptr<IUdsConnection>> conns;
};

UdsServer::UdsServer(ApiDispatcher& dispatcher, UdsServerConfig config)
    : impl_(std::make_unique<Impl>(dispatcher, std::move(config))) {}

UdsServer::~UdsServer() {
  try {
    stop();
  } catch (...) {
    return;
  }
}

TransportResult<void> UdsServer::start() {
  if (impl_->running.load(std::memory_order_acquire)) {
    return std::unexpected(make_uds_error(TransportErrorCode::BindFailed,
                                          "UdsServer is already running"));
  }

  auto mode_res =
      ws::details::platform::parse_octal_mode(impl_->config.uds_mode);
  if (!mode_res.has_value()) {
    return std::unexpected(
        make_uds_error(TransportErrorCode::InvalidTransportConfig,
                       "Invalid uds_mode '" + impl_->config.uds_mode +
                           "': " + mode_res.error().message));
  }

  auto path_res = ws::details::platform::resolve_default_uds_path(
      impl_->config.preferred_uds_path);
  if (!path_res.has_value()) {
    return std::unexpected(make_uds_error(
        TransportErrorCode::BindFailed,
        "Failed to resolve UDS path: " + path_res.error().message));
  }
  const std::filesystem::path& resolved = *path_res;

  if (auto prep = prepare_uds_bind_path(resolved); !prep.has_value()) {
    return std::unexpected(std::move(prep.error()));
  }

  impl_->ioc.restart();
  impl_->stopping.store(false, std::memory_order_release);

  auto acc = std::make_unique<local_stream::acceptor>(impl_->ioc);
  const local_stream::endpoint ep(resolved.string());
  boost::system::error_code ec;
  ec = acc->open(ep.protocol(), ec);
  if (ec) {
    return std::unexpected(
        make_uds_error(TransportErrorCode::BindFailed,
                       "Failed to open UDS acceptor: " + ec.message()));
  }
  ec = acc->bind(ep, ec);
  if (ec) {
    return std::unexpected(make_uds_error(TransportErrorCode::BindFailed,
                                          "Failed to bind UDS socket '" +
                                              resolved.string() +
                                              "': " + ec.message()));
  }

  if (auto perm =
          ws::details::platform::apply_uds_permissions(resolved, *mode_res);
      !perm.has_value()) {
    boost::system::error_code close_ec;
    close_ec = acc->close(close_ec);
    ::unlink(resolved.c_str());
    return std::unexpected(make_uds_error(
        TransportErrorCode::BindFailed,
        "Failed to apply UDS permissions " + impl_->config.uds_mode + " to '" +
            resolved.string() + "': " + perm.error().message));
  }

  ec = acc->listen(asio::socket_base::max_listen_connections, ec);
  if (ec) {
    boost::system::error_code close_ec;
    close_ec = acc->close(close_ec);
    ::unlink(resolved.c_str());
    return std::unexpected(make_uds_error(TransportErrorCode::BindFailed,
                                          "Failed to listen on UDS socket '" +
                                              resolved.string() +
                                              "': " + ec.message()));
  }

  {
    std::scoped_lock lk(impl_->path_mutex);
    impl_->bound_path = resolved;
    impl_->owns_socket_file = true;
  }

  impl_->acceptor_strand.emplace(asio::make_strand(impl_->ioc));
  impl_->acceptor = std::move(acc);
  impl_->work_guard.emplace(asio::make_work_guard(impl_->ioc));
  impl_->running.store(true, std::memory_order_release);

  asio::post(*impl_->acceptor_strand, [this]() { impl_->start_accept(); });

  impl_->workers.reserve(kUdsWorkerThreads);
  for (std::size_t i = 0; i < kUdsWorkerThreads; ++i) {
    impl_->workers.emplace_back([this]() { impl_->ioc.run(); });
  }
  return {};
}

void UdsServer::stop() {
  if (!impl_->running.exchange(false, std::memory_order_acq_rel)) {
    return;
  }
  impl_->stopping.store(true, std::memory_order_release);

  if (impl_->acceptor != nullptr && impl_->acceptor_strand.has_value()) {
    auto* acc_ptr = impl_->acceptor.get();
    asio::post(*impl_->acceptor_strand, [acc_ptr]() {
      boost::system::error_code ec;
      ec = acc_ptr->cancel(ec);
      ec = acc_ptr->close(ec);
    });
  }

  std::vector<std::shared_ptr<IUdsConnection>> active;
  {
    std::scoped_lock lk(impl_->conn_mutex);
    active.reserve(impl_->conns.size());
    for (const auto& [id, weak] : impl_->conns) {
      if (auto locked = weak.lock()) {
        active.push_back(std::move(locked));
      }
    }
  }
  for (const auto& c : active) {
    c->force_close();
  }

  impl_->work_guard.reset();
  for (auto& t : impl_->workers) {
    if (t.joinable()) {
      t.join();
    }
  }
  impl_->workers.clear();
  impl_->acceptor.reset();

  std::filesystem::path to_unlink;
  {
    std::scoped_lock lk(impl_->path_mutex);
    if (impl_->owns_socket_file) {
      to_unlink = impl_->bound_path;
      impl_->owns_socket_file = false;
    }
  }
  if (!to_unlink.empty()) {
    ::unlink(to_unlink.c_str());
  }
}

bool UdsServer::is_running() const noexcept {
  return impl_->running.load(std::memory_order_acquire);
}

std::filesystem::path UdsServer::resolved_path() const {
  std::scoped_lock lk(impl_->path_mutex);
  return impl_->bound_path;
}

std::uint64_t UdsServer::total_uds_requests() const noexcept {
  return impl_->total_uds_requests.load(std::memory_order_acquire);
}

void UdsServer::set_max_request_body_bytes(std::uint64_t max_bytes) {
  impl_->max_request_body_bytes.store(max_bytes, std::memory_order_release);
}

}  // namespace ws::details::transport
