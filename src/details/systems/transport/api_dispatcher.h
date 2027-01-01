#ifndef SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_API_DISPATCHER_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_API_DISPATCHER_H_

#include <systems/acquisition/acquisition_types.h>
#include <systems/transport/transport_types.h>
#include <ws/bus/bus.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>

#include "details/systems/transport/auth_middleware.h"

namespace ws::details::transport {

struct HttpRequest {
  RequestChannel channel = RequestChannel::Http;
  std::string method;
  std::string target;  // e.g. "/api/v1/captures/cap-1/envelope?bins=1200"
  std::string remote_ip;
  std::string host_header;
  std::string origin_header;
  std::string authorization_header;
  std::string correlation_id_header;
  std::string content_type_header;
  std::string body;
  // Set when the server hands the request over, before it waits for a worker.
  std::chrono::steady_clock::time_point received_at =
      std::chrono::steady_clock::now();
};

struct HttpResponse {
  std::uint16_t status = 200;
  std::string content_type{"application/json"};
  std::string correlation_id;
  std::string body;
  std::optional<ws::systems::acquisition::RawCaptureStreamInfo> raw_stream =
      std::nullopt;
  // Only static UI files may be cached; see static_asset_handler.
  std::string cache_control{"no-store"};
  // ApiError.code of a refusal, for the log.
  // NOLINTNEXTLINE(readability-redundant-member-init): lets callers omit it.
  std::string error_code = {};
};

struct ApiDispatcherConfig {
  std::string node_id;
  std::string version{"0.1.0"};
  std::uint64_t max_request_body_bytes = 1048576;
  std::chrono::milliseconds metadata_timeout{5000};
  std::chrono::milliseconds analysis_timeout{15000};
  // A capture that has not started within this time of arriving is withdrawn,
  // so a client that was told it failed never has it run later.
  std::chrono::milliseconds capture_start_timeout{5000};
  // Captures block a server worker while they wait. Keep this below the worker
  // count of either server so other routes always have a free worker.
  std::size_t max_waiting_captures = 4;
  ClockNowFn clock_now;
  std::function<std::string()> app_status_json_provider;
  std::function<std::size_t()> active_ws_clients_provider;
};

// Transport-agnostic HTTP/UDS REST API v1 dispatcher mapping all
// /api/v1/* endpoints onto ws::Bus commands with AuthMiddleware enforcement,
// strict JSON schema validation, structured upstream error preservation, and
// zero socket dependencies.
class ApiDispatcher {
 public:
  ApiDispatcher(ws::Bus& bus, AuthMiddleware& auth,
                ApiDispatcherConfig config = {});

  ApiDispatcher(const ApiDispatcher&) = delete;
  ApiDispatcher& operator=(const ApiDispatcher&) = delete;
  ApiDispatcher(ApiDispatcher&&) = delete;
  ApiDispatcher& operator=(ApiDispatcher&&) = delete;

  [[nodiscard]] HttpResponse dispatch(const HttpRequest& req);

  // Makes handlers blocked on a capture withdraw or abort it and return, so the
  // servers can join their workers promptly. end_shutdown() re-arms the
  // dispatcher for a later restart.
  void begin_shutdown() noexcept;
  void end_shutdown() noexcept;

  void set_max_request_body_bytes(std::uint64_t max_bytes);
  [[nodiscard]] std::uint64_t max_request_body_bytes() const;
  [[nodiscard]] std::string node_id() const;

 private:
  [[nodiscard]] HttpResponse handle_get_status(std::string_view corr_id,
                                               ws::CorrelationId bus_corr);
  [[nodiscard]] HttpResponse handle_get_capabilities(
      std::string_view corr_id, ws::CorrelationId bus_corr);
  [[nodiscard]] HttpResponse handle_get_config(std::string_view corr_id,
                                               ws::CorrelationId bus_corr);
  [[nodiscard]] HttpResponse handle_put_config(std::string_view query,
                                               std::string_view body,
                                               std::string_view corr_id,
                                               ws::CorrelationId bus_corr);
  [[nodiscard]] HttpResponse handle_post_capture(
      std::string_view body, std::string_view corr_id,
      ws::CorrelationId bus_corr,
      std::chrono::steady_clock::time_point received_at);
  [[nodiscard]] HttpResponse handle_post_capture_cancel(
      std::string_view body, std::string_view corr_id,
      ws::CorrelationId bus_corr);
  [[nodiscard]] ws::systems::acquisition::CaptureResult await_capture(
      const ws::systems::acquisition::CaptureSubmission& submission,
      std::optional<std::uint32_t> timeout_ms, ws::CorrelationId bus_corr,
      std::chrono::steady_clock::time_point start_deadline);
  [[nodiscard]] HttpResponse handle_get_captures(std::string_view query,
                                                 std::string_view corr_id,
                                                 ws::CorrelationId bus_corr);
  [[nodiscard]] HttpResponse handle_get_capture_metadata(
      std::string_view raw_id, std::string_view corr_id,
      ws::CorrelationId bus_corr);
  [[nodiscard]] HttpResponse handle_get_capture_envelope(
      std::string_view raw_id, std::string_view query, std::string_view corr_id,
      ws::CorrelationId bus_corr);
  [[nodiscard]] HttpResponse handle_get_capture_raw(std::string_view raw_id,
                                                    std::string_view query,
                                                    std::string_view corr_id,
                                                    ws::CorrelationId bus_corr);
  [[nodiscard]] HttpResponse handle_post_analyze(std::string_view body,
                                                 std::string_view corr_id,
                                                 ws::CorrelationId bus_corr);
  [[nodiscard]] HttpResponse handle_get_lock(std::string_view corr_id,
                                             ws::CorrelationId bus_corr);
  [[nodiscard]] HttpResponse handle_post_lock(std::string_view body,
                                              std::string_view corr_id,
                                              ws::CorrelationId bus_corr);
  [[nodiscard]] HttpResponse handle_post_lock_force_release(
      std::string_view body, std::string_view corr_id,
      ws::CorrelationId bus_corr);
  [[nodiscard]] HttpResponse handle_post_hardware_release(
      std::string_view body, std::string_view corr_id,
      ws::CorrelationId bus_corr);
  [[nodiscard]] HttpResponse handle_post_hardware_acquire(
      std::string_view body, std::string_view corr_id,
      ws::CorrelationId bus_corr);
  [[nodiscard]] HttpResponse handle_get_ui_config(std::string_view corr_id,
                                                  ws::CorrelationId bus_corr);
  [[nodiscard]] HttpResponse handle_get_settings_profiles(
      std::string_view corr_id, ws::CorrelationId bus_corr);
  [[nodiscard]] HttpResponse handle_post_settings_profile_use(
      std::string_view body, std::string_view corr_id,
      ws::CorrelationId bus_corr);
  [[nodiscard]] HttpResponse handle_post_settings_profile_save(
      std::string_view body, std::string_view corr_id,
      ws::CorrelationId bus_corr);
  [[nodiscard]] HttpResponse handle_post_settings_profile_delete(
      std::string_view body, std::string_view corr_id,
      ws::CorrelationId bus_corr);
  template <typename Request>
  [[nodiscard]] HttpResponse change_settings_profiles(
      ws::systems::transport::TransportResult<Request> request,
      std::string_view corr_id, ws::CorrelationId bus_corr);
  [[nodiscard]] HttpResponse handle_post_ws_ticket(std::string_view body,
                                                   std::string_view corr_id);
  [[nodiscard]] HttpResponse dispatch_capture_or_core_route(
      std::string_view method, std::string_view path, std::string_view query,
      std::string_view body, std::string_view corr_id,
      ws::CorrelationId bus_corr,
      std::chrono::steady_clock::time_point received_at);

  [[nodiscard]] std::chrono::steady_clock::time_point now() const;

  ws::Bus& bus_;
  AuthMiddleware& auth_;
  ApiDispatcherConfig config_;
  std::string resolved_node_id_;
  std::chrono::steady_clock::time_point started_at_;
  mutable std::mutex config_mutex_;
  std::atomic<bool> shutting_down_{false};
  std::atomic<std::size_t> waiting_captures_{0};
};

}  // namespace ws::details::transport

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_API_DISPATCHER_H_
