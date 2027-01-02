#include "details/systems/transport/uds_server.h"

#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <boost/asio/local/stream_protocol.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/core/basic_stream.hpp>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>

#include "details/platform/platform.h"
#include "details/systems/transport/http_connection.h"
#include "details/systems/transport/http_listener.h"

namespace ws::details::transport {

namespace {

namespace asio = boost::asio;
namespace beast = boost::beast;
using local_stream = asio::local::stream_protocol;

using ws::systems::transport::TransportError;
using ws::systems::transport::TransportErrorCode;
using ws::systems::transport::TransportResult;

constexpr std::size_t kUdsWorkerThreads = 2U;
constexpr std::size_t kUdsDispatchWorkerThreads = 8U;
constexpr std::size_t kUdsDispatchQueueCapacity = 64U;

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

using UdsStream = beast::basic_stream<local_stream>;

}  // namespace

struct UdsServer::Impl {
  Impl(ApiDispatcher& disp, UdsServerConfig cfg)
      : dispatcher(disp), config(std::move(cfg)) {
    listener.max_request_body_bytes.store(config.max_request_body_bytes,
                                          std::memory_order_release);
    listener.header_timeout = config.header_timeout;
    listener.refused_requests = config.refused_requests;
  }

  class Connection final : public HttpConnection<UdsStream> {
   public:
    Connection(Impl& owner, UdsStream&& stream, ConnectionSlot slot)
        : HttpConnection(owner.listener, std::move(stream), std::move(slot)),
          owner_(owner) {}

   private:
    [[nodiscard]] std::string_view malformed_message() const override {
      return "Malformed HTTP request over UDS: ";
    }

    void handle_request(Request req, ReplyContext reply) override {
      owner_.listener.total_requests.fetch_add(1U, std::memory_order_relaxed);
      respond_from_worker(
          [&dispatcher = owner_.dispatcher,
           disp_req =
               build_api_request(req, reply, RequestChannel::Uds, "uds")]() {
            return dispatcher.dispatch(disp_req);
          },
          reply, /*owed=*/true);
    }

    Impl& owner_;
  };

  void on_socket(local_stream::socket socket) {
    auto slot = limiter.acquire({});
    if (!slot.has_value()) {
      listener.refusals.refused("the Unix socket", slot.error());
      return;
    }
    std::make_shared<Connection>(*this, UdsStream(std::move(socket)),
                                 std::move(*slot))
        ->start();
  }

  ApiDispatcher& dispatcher;
  UdsServerConfig config;
  ConnectionLimiter limiter{config.max_connections, config.max_connections};

  mutable std::mutex path_mutex;
  std::filesystem::path bound_path;
  bool owns_socket_file = false;

  HttpListener<local_stream> listener;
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
  if (impl_->listener.running()) {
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

  impl_->listener.prepare();
  auto acc = std::make_unique<local_stream::acceptor>(impl_->listener.io());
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

  impl_->listener.serve(std::move(acc),
                        {.io = kUdsWorkerThreads,
                         .workers = kUdsDispatchWorkerThreads,
                         .queue = kUdsDispatchQueueCapacity},
                        [impl = impl_.get()](local_stream::socket socket) {
                          impl->on_socket(std::move(socket));
                        });
  return {};
}

void UdsServer::begin_stop() noexcept {
  impl_->listener.stopping.store(true, std::memory_order_release);
}

void UdsServer::stop() {
  if (!impl_->listener.stop()) {
    return;
  }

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
  return impl_->listener.running();
}

std::filesystem::path UdsServer::resolved_path() const {
  std::scoped_lock lk(impl_->path_mutex);
  return impl_->bound_path;
}

std::size_t UdsServer::open_connections() const {
  return impl_->limiter.open();
}

std::uint64_t UdsServer::total_uds_requests() const noexcept {
  return impl_->listener.total_requests.load(std::memory_order_acquire);
}

void UdsServer::set_max_request_body_bytes(std::uint64_t max_bytes) {
  impl_->listener.max_request_body_bytes.store(max_bytes,
                                               std::memory_order_release);
}

}  // namespace ws::details::transport
