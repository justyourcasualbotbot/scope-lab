#include "details/systems/transport/uds_server.h"

#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <atomic>
#include <boost/asio/any_io_executor.hpp>
#include <boost/asio/bind_executor.hpp>
#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/local/stream_protocol.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/strand.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <cerrno>
#include <chrono>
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
#include "details/systems/transport/dispatch_worker_pool.h"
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
constexpr std::size_t kUdsDispatchWorkerThreads = 8U;
constexpr std::size_t kUdsDispatchQueueCapacity = 64U;
constexpr std::chrono::seconds kUdsReadTimeout{30};
constexpr std::chrono::seconds kUdsWriteTimeout{30};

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

  [[nodiscard]] bool register_conn(std::uint64_t id,
                                   const std::weak_ptr<IUdsConnection>& c) {
    std::scoped_lock lk(conn_mutex);
    if (stopping_conns) {
      return false;
    }
    conns[id] = c;
    return true;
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
        : owner_(owner),
          conn_id_(conn_id),
          strand_(sock.get_executor()),
          socket_(std::move(sock)),
          io_timer_(strand_) {}

    ~UdsConnection() override { owner_.unregister_conn(conn_id_); }

    void start() {
      auto self = this->shared_from_this();
      if (!owner_.register_conn(conn_id_, this->weak_from_this())) {
        closing_.store(true, std::memory_order_release);
        asio::post(strand_,
                   [self = std::move(self)]() { self->close_socket(); });
        return;
      }
      asio::post(strand_, [self = std::move(self)]() { self->do_read(); });
    }

    // Closes the connection, unless a worker still owes it a response: then
    // on_dispatch_complete() sends that response and closes.
    void force_close() override {
      auto self = this->shared_from_this();
      asio::post(strand_, [self = std::move(self)]() {
        if (self->awaiting_dispatch_) {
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

    void arm_io_timeout(std::chrono::seconds dur) {
      const std::uint64_t gen = ++io_timer_gen_;
      io_timer_.expires_after(dur);
      auto self = this->shared_from_this();
      io_timer_.async_wait(asio::bind_executor(
          strand_, [self = std::move(self), gen](beast::error_code ec) {
            if (ec || self->io_timer_gen_ != gen) {
              return;
            }
            self->closing_.store(true, std::memory_order_release);
            self->close_socket();
          }));
    }

    void cancel_io_timeout() {
      ++io_timer_gen_;
      io_timer_.cancel();
    }

    void do_read() {
      if (is_closing()) {
        close_socket();
        return;
      }
      auto& parser = parser_.emplace();
      parser.body_limit(
          owner_.max_request_body_bytes.load(std::memory_order_acquire));
      arm_io_timeout(kUdsReadTimeout);

      auto self = this->shared_from_this();
      http::async_read(
          socket_, buffer_, parser,
          asio::bind_executor(strand_, [self = std::move(self)](
                                           beast::error_code ec, std::size_t) {
            self->cancel_io_timeout();
            self->on_read(ec);
          }));
    }

    void async_write_and_close(http::response<http::string_body> res) {
      if (is_closing()) {
        close_socket();
        return;
      }
      auto self = this->shared_from_this();
      async_write_beast_response(
          socket_, strand_, owner_.dispatch_pool, std::move(res),
          kUdsWriteTimeout,
          [self](std::chrono::seconds dur) { self->arm_io_timeout(dur); },
          [self]() { self->cancel_io_timeout(); },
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
            ec != asio::error::connection_reset && ec != asio::error::eof) {
          async_write_and_close(make_beast_transport_error_response(
              TransportErrorCode::BadRequest,
              "Malformed HTTP request over UDS: " + ec.message(), {}, 11U,
              false));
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
      const bool is_head = (req.method() == http::verb::head);
      const std::string corr_id = resolve_correlation_id(
          beast_header_or_empty(req, "X-Correlation-Id"));

      owner_.total_uds_requests.fetch_add(1U, std::memory_order_relaxed);
      HttpRequest disp_req =
          build_dispatcher_request(req, RequestChannel::Uds, "uds");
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

    void on_dispatch_complete(HttpResponse response, unsigned http_version,
                              bool keep_alive, bool is_head) {
      const bool stopping = owner_.stopping.load(std::memory_order_acquire);
      const bool is_raw = response.raw_stream.has_value();
      if (closing_.load(std::memory_order_acquire) || (stopping && is_raw)) {
        response.raw_stream.reset();
        close_socket();
        return;
      }
      keep_alive = keep_alive && !stopping;
      awaiting_dispatch_ = stopping;  // Shields the last response.
      auto self = this->shared_from_this();
      async_write_http_response(
          socket_, strand_, owner_.dispatch_pool, std::move(response),
          http_version, keep_alive, is_head,
          stopping ? kShutdownWriteTimeout : kUdsWriteTimeout,
          [self](std::chrono::seconds dur) { self->arm_io_timeout(dur); },
          [self]() { self->cancel_io_timeout(); },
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

    void close_socket() {
      cancel_io_timeout();
      boost::system::error_code ec;
      if (socket_.is_open()) {
        ec = socket_.cancel(ec);
        ec = socket_.shutdown(local_stream::socket::shutdown_both, ec);
        ec = socket_.close(ec);
      }
    }

    Impl& owner_;
    std::uint64_t conn_id_ = 0;
    const asio::any_io_executor strand_;
    local_stream::socket socket_;
    asio::steady_timer io_timer_;
    std::uint64_t io_timer_gen_ = 0U;
    beast::flat_buffer buffer_;
    std::optional<http::request_parser<http::string_body>> parser_;
    std::atomic<bool> closing_{false};
    // Strand-only: force_close() must leave the pending response alone.
    bool awaiting_dispatch_ = false;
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
                boost::system::error_code close_ec;
                close_ec = sock.close(close_ec);
                return;
              }
              if (!ec) {
                const std::uint64_t cid =
                    next_conn_id.fetch_add(1U, std::memory_order_relaxed);
                auto conn = std::make_shared<UdsConnection>(*this, cid,
                                                            std::move(sock));
                conn->start();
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
  UdsServerConfig config;

  asio::io_context ioc{static_cast<int>(kUdsWorkerThreads)};
  std::optional<asio::executor_work_guard<asio::io_context::executor_type>>
      work_guard;
  std::optional<asio::strand<asio::io_context::executor_type>> acceptor_strand;
  asio::steady_timer accept_retry_timer{ioc};
  std::unique_ptr<local_stream::acceptor> acceptor;
  std::vector<std::thread> workers;
  DispatchWorkerPool dispatch_pool;

  mutable std::mutex path_mutex;
  std::filesystem::path bound_path;
  bool owns_socket_file = false;

  std::atomic<bool> running{false};
  std::atomic<bool> stopping{false};
  std::atomic<std::uint64_t> max_request_body_bytes{1048576U};
  std::atomic<std::uint64_t> total_uds_requests{0U};
  std::atomic<std::uint64_t> next_conn_id{1U};

  mutable std::mutex conn_mutex;
  bool stopping_conns = false;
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
  {
    std::scoped_lock lk(impl_->conn_mutex);
    impl_->stopping_conns = false;
  }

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
  impl_->dispatch_pool.start(kUdsDispatchWorkerThreads,
                             kUdsDispatchQueueCapacity);
  impl_->running.store(true, std::memory_order_release);

  asio::post(*impl_->acceptor_strand, [this]() { impl_->start_accept(); });

  impl_->workers.reserve(kUdsWorkerThreads);
  for (std::size_t i = 0; i < kUdsWorkerThreads; ++i) {
    impl_->workers.emplace_back(
        [this]() { run_io_context_guarded(impl_->ioc); });
  }
  return {};
}

void UdsServer::begin_stop() noexcept {
  impl_->stopping.store(true, std::memory_order_release);
}

void UdsServer::stop() {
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

  std::vector<std::shared_ptr<IUdsConnection>> active;
  {
    std::scoped_lock lk(impl_->conn_mutex);
    impl_->stopping_conns = true;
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

  impl_->dispatch_pool.stop();
  active.clear();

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
