#ifndef SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_UDS_SERVER_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_UDS_SERVER_H_

#include <systems/transport/transport_types.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

#include "details/systems/transport/api_dispatcher.h"
#include "details/systems/transport/connection_limits.h"
#include "details/systems/transport/refused_request_log.h"

namespace ws::details::transport {

struct UdsServerConfig {
  std::filesystem::path preferred_uds_path{"/run/scoped/scoped.sock"};
  std::string uds_mode{"0660"};
  std::uint64_t max_request_body_bytes = 1048576;
  std::size_t max_connections = kMaxUdsConnections;
  std::chrono::milliseconds header_timeout = kRequestHeaderTimeout;
  std::shared_ptr<RefusedRequestLog> refused_requests =
      std::make_shared<RefusedRequestLog>();
};

// Local Unix Domain Socket (AF_UNIX) HTTP/1.1 server with 0660 POSIX
// permissions. Feeds parsed HTTP/1.1 requests directly into the exact same
// ApiDispatcher (with RequestChannel::Uds and chunked /raw streaming).
class UdsServer {
 public:
  UdsServer(ApiDispatcher& dispatcher, UdsServerConfig config);
  ~UdsServer();

  UdsServer(const UdsServer&) = delete;
  UdsServer& operator=(const UdsServer&) = delete;
  UdsServer(UdsServer&&) = delete;
  UdsServer& operator=(UdsServer&&) = delete;

  [[nodiscard]] ws::systems::transport::TransportResult<void> start();
  // Makes every response from now on the last one of its connection. Call this
  // before releasing blocked handlers, so their responses survive stop().
  void begin_stop() noexcept;
  void stop();

  [[nodiscard]] bool is_running() const noexcept;
  [[nodiscard]] std::filesystem::path resolved_path() const;
  [[nodiscard]] std::uint64_t total_uds_requests() const noexcept;
  [[nodiscard]] std::size_t open_connections() const;
  void set_max_request_body_bytes(std::uint64_t max_bytes);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace ws::details::transport

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_UDS_SERVER_H_
