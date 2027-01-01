#include <systems/acquisition/acquisition_types.h>
#include <systems/analysis/analysis_types.h>
#include <systems/config/config_types.h>
#include <systems/hardware/hardware_types.h>
#include <systems/transport/transport_system.h>
#include <systems/transport/transport_types.h>
#include <unistd.h>
#include <ws/config/config_loader.h>

#include <atomic>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <iostream>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "details/common/config_helpers.h"
#include "details/common/json_helpers.h"
#include "details/platform/platform.h"
#include "details/systems/transport/api_dispatcher.h"
#include "details/systems/transport/auth_middleware.h"
#include "details/systems/transport/beast_server.h"
#include "details/systems/transport/refused_request_log.h"
#include "details/systems/transport/transport_config_schema.h"
#include "details/systems/transport/uds_server.h"
#include "details/systems/transport/ws_event_bridge.h"

namespace ws::systems::transport {

namespace {

using ws::details::transport::ApiDispatcher;
using ws::details::transport::ApiDispatcherConfig;
using ws::details::transport::apply_transport_hot_config_diff_item;
using ws::details::transport::AuthMiddleware;
using ws::details::transport::BeastServer;
using ws::details::transport::BeastServerCallbacks;
using ws::details::transport::BeastServerConfig;
using ws::details::transport::current_wall_timestamp_ns;
using ws::details::transport::encode_preview_frame_shared;
using ws::details::transport::extract_transport_settings;
using ws::details::transport::format_bus_correlation_id;
using ws::details::transport::HotConfigRejection;
using ws::details::transport::kPortmapExitNotInstalled;
using ws::details::transport::make_transport_config_schema;
using ws::details::transport::RefusedRequestLog;
using ws::details::transport::resolve_transport_api_token;
using ws::details::transport::run_portmap_execv;
using ws::details::transport::UdsServer;
using ws::details::transport::UdsServerConfig;
using ws::details::transport::validate_transport_security_config;

constexpr std::chrono::milliseconds kPreviewStreamTimeout{2000};
constexpr std::string_view kSystemName = "transport";
constexpr std::string_view kSystemVersion = "0.1.0";
constexpr std::string_view kPortmapAppName = "scope-lab-api";
constexpr std::size_t kControlEndpointCapacity = 128U;
constexpr std::size_t kPreviewEndpointCapacity = 16U;

void discard_stop_drain(const std::shared_ptr<ws::Endpoint>& ep) {
  if (!ep) {
    return;
  }
  const auto res = ep->stop_and_drain();
  if (!res.has_value()) {
    (void)res.error().code;
  }
}

}  // namespace

struct TransportSystem::Impl {
  Impl(ws::Bus& bus_ref, TransportSystemOptions opts)
      : bus(bus_ref),
        options(std::move(opts)),
        schema(make_transport_config_schema()) {}

  ~Impl() {
    const auto res = stop_impl();
    if (!res.has_value()) {
      (void)res.error().code;
    }
  }

  template <typename EventT>
  void publish_event(EventT event, ws::CorrelationId correlation_id =
                                       ws::kNoCorrelationId) const {
    if (bus.is_stopped()) {
      return;
    }
    const ws::MessageContext ctx{
        .correlation_id = correlation_id,
        .source = std::string(kSystemName),
    };
    const auto res = bus.publish(std::move(event), ctx);
    if (!res.has_value()) {
      (void)res.error().code;
    }
  }

  void broadcast_json_event(const nlohmann::json& ev) const {
    std::shared_ptr<BeastServer> srv;
    {
      std::scoped_lock lk(state_mutex);
      srv = beast_server;
    }
    if (srv != nullptr) {
      srv->broadcast_text_event(std::make_shared<const std::string>(
          ws::details::common::dump_json_utf8_safe(ev)));
    }
  }

  void on_ws_client_connected(const std::string& ws_client_id,
                              const std::string& remote_address) const {
    if (stopping.load(std::memory_order_acquire)) {
      return;
    }
    publish_event(TransportClientConnected{
        .ws_client_id = ws_client_id,
        .remote_address = remote_address,
        .timestamp_ns = current_wall_timestamp_ns(),
    });
  }

  void on_ws_client_disconnected(const std::string& ws_client_id,
                                 const std::string& reason) const {
    publish_event(TransportClientDisconnected{
        .ws_client_id = ws_client_id,
        .reason = reason,
        .timestamp_ns = current_wall_timestamp_ns(),
    });
    if (!bus.is_stopped()) {
      ws::CommandOptions cmd_opts;
      cmd_opts.source = std::string(kSystemName);
      const auto res = bus.send_command(
          ws::systems::hardware::NotifyWsClientDisconnected{
              .ws_client_id = ws_client_id,
          },
          std::move(cmd_opts));
      if (!res.has_value()) {
        (void)res.error().code;
      }
    }
  }

  void handle_config_changed(const ws::systems::config::ConfigChanged& ev,
                             ws::CorrelationId corr_id) {
    if (ev.target == ws::systems::config::ConfigTarget::System &&
        ev.system == kSystemName) {
      apply_transport_hot_reload(ev);
    }
    broadcast_json_event(ws::details::transport::build_ws_config_changed_event(
        ev, format_bus_correlation_id(corr_id, "cfg"),
        current_wall_timestamp_ns()));
  }

  void apply_transport_hot_reload(
      const ws::systems::config::ConfigChanged& ev) {
    std::optional<HotConfigRejection> rejection;
    std::optional<TransportSettings> committed;
    std::shared_ptr<BeastServer> srv;
    std::shared_ptr<UdsServer> uds;

    {
      std::scoped_lock lk(state_mutex);
      TransportSettings next = settings;
      bool changed = false;
      for (const auto& diff : ev.diffs) {
        rejection = apply_transport_hot_config_diff_item(diff, next, changed);
        if (rejection.has_value()) {
          break;
        }
      }
      if (!rejection.has_value() && changed) {
        if (next.ws_heartbeat_timeout_s <= next.ws_heartbeat_interval_s) {
          rejection = HotConfigRejection{
              .field_path = "transport.ws_heartbeat_timeout_s",
              .reason =
                  "ws_heartbeat_timeout_s must be greater than "
                  "ws_heartbeat_interval_s",
          };
        } else if (auth != nullptr) {
          auto pol = auth->update_runtime_policy(
              next.allowed_cidrs, next.allowed_origins, next.ws_ticket_ttl_s);
          if (!pol.has_value()) {
            rejection = HotConfigRejection{
                .field_path = "transport",
                .reason = format_transport_error(pol.error()),
            };
          } else {
            settings = next;
            committed = next;
            srv = beast_server;
            uds = uds_server;
          }
        }
      }
    }

    if (rejection.has_value()) {
      publish_event(ws::systems::config::ConfigRejected{
          .target = ws::systems::config::ConfigTarget::System,
          .system = std::string(kSystemName),
          .field_path = std::move(rejection->field_path),
          .reason = std::move(rejection->reason),
      });
      return;
    }

    if (committed.has_value()) {
      if (dispatcher != nullptr) {
        dispatcher->set_max_request_body_bytes(
            committed->max_request_body_bytes);
      }
      if (srv != nullptr) {
        srv->update_heartbeat_config(committed->ws_heartbeat_interval_s,
                                     committed->ws_heartbeat_timeout_s);
        srv->set_max_request_body_bytes(committed->max_request_body_bytes);
        srv->close_disallowed_clients();
      }
      if (uds != nullptr) {
        uds->set_max_request_body_bytes(committed->max_request_body_bytes);
      }
    }
  }

  [[nodiscard]] TransportStatusSnapshot build_status_snapshot() const {
    TransportEndpointInfo ep;
    std::shared_ptr<BeastServer> srv;
    std::shared_ptr<UdsServer> uds;
    {
      std::scoped_lock lk(state_mutex);
      ep = endpoint_info;
      srv = beast_server;
      uds = uds_server;
    }
    TransportStatusSnapshot snap;
    snap.endpoint = std::move(ep);
    if (srv != nullptr) {
      snap.clients = srv->client_summaries();
      snap.active_ws_clients = snap.clients.size();
      snap.total_http_requests = srv->total_http_requests();
    }
    if (uds != nullptr) {
      snap.total_uds_requests = uds->total_uds_requests();
    }
    return snap;
  }

  template <typename EventT, typename BuilderFn>
  [[nodiscard]] std::expected<void, ws::systems::SystemError>
  subscribe_ws_bridge(const std::shared_ptr<ws::Endpoint>& ep,
                      std::vector<ws::RegistrationHandle>& handles,
                      std::string_view corr_prefix, BuilderFn builder) {
    auto res = bus.subscribe<EventT>(
        ep, [this, prefix = std::string(corr_prefix),
             builder](const ws::EventEnvelope<EventT>& env) {
          broadcast_json_event(builder(
              env.payload,
              format_bus_correlation_id(env.meta.correlation_id, prefix),
              current_wall_timestamp_ns()));
        });
    if (!res.has_value()) {
      return ws::unexpected_error(ws::systems::SystemErrorCode::StartFailed,
                                  ws::format_bus_error(res.error()),
                                  "TransportSystem::start");
    }
    handles.push_back(std::move(*res));
    return {};
  }

  // Runs the preview stream while at least one WS client wants it.
  void sync_preview_stream() {
    // Held across the count and the request, so the last change always wins.
    std::scoped_lock stream_lk(preview_stream_mutex);
    std::shared_ptr<BeastServer> srv;
    {
      std::scoped_lock lk(state_mutex);
      srv = beast_server;
    }
    set_preview_stream_locked(srv != nullptr &&
                              srv->preview_client_count() > 0U);
  }

  void set_preview_stream_locked(bool wanted) {
    namespace acq = ws::systems::acquisition;
    if (wanted == preview_streaming) {
      return;
    }
    const ws::CommandOptions opts{.source = std::string(kSystemName)};
    if (wanted) {
      const auto res = bus.send_request<acq::StartPreviewStream::Response>(
          acq::StartPreviewStream{}, opts, kPreviewStreamTimeout);
      // On failure, the next subscription change tries again.
      preview_streaming = res.has_value() && res->has_value();
    } else {
      const auto res = bus.send_request<acq::StopPreviewStream::Response>(
          acq::StopPreviewStream{}, opts, kPreviewStreamTimeout);
      preview_streaming = !res.has_value();
    }
  }

  [[nodiscard]] std::expected<void, ws::systems::SystemError>
  register_bus_handlers(const std::shared_ptr<ws::Endpoint>& ctrl_ep,
                        const std::shared_ptr<ws::Endpoint>& prev_ep,
                        std::vector<ws::RegistrationHandle>& handles) {
    auto add = [&](ws::BusResult<ws::RegistrationHandle> res)
        -> std::expected<void, ws::systems::SystemError> {
      if (!res.has_value()) {
        return ws::unexpected_error(ws::systems::SystemErrorCode::StartFailed,
                                    ws::format_bus_error(res.error()),
                                    "TransportSystem::start");
      }
      handles.push_back(std::move(*res));
      return {};
    };

    if (auto r = add(bus.register_request_handler<GetTransportStatus>(
            ctrl_ep,
            [this](const GetTransportStatus&) -> GetTransportStatus::Response {
              return build_status_snapshot();
            }));
        !r.has_value()) {
      return r;
    }

    if (auto r =
            add(bus.subscribe<ws::systems::acquisition::PreviewEnvelopeReady>(
                prev_ep,
                [this](
                    const ws::systems::acquisition::PreviewEnvelopeReady& ev) {
                  std::shared_ptr<BeastServer> srv;
                  {
                    std::scoped_lock lk(state_mutex);
                    srv = beast_server;
                  }
                  if (srv == nullptr || srv->preview_client_count() == 0U) {
                    return;
                  }
                  auto frame = encode_preview_frame_shared(ev);
                  if (frame.has_value()) {
                    srv->broadcast_preview_frame(*frame);
                  }
                }));
        !r.has_value()) {
      return r;
    }

    if (auto r = add(bus.subscribe<ws::systems::config::ConfigChanged>(
            ctrl_ep,
            [this](const ws::EventEnvelope<ws::systems::config::ConfigChanged>&
                       env) {
              handle_config_changed(env.payload, env.meta.correlation_id);
            }));
        !r.has_value()) {
      return r;
    }

    namespace acq = ws::systems::acquisition;
    namespace an = ws::systems::analysis;
    namespace cfg = ws::systems::config;
    namespace hw = ws::systems::hardware;
    namespace tx = ws::details::transport;

    if (auto r = subscribe_ws_bridge<acq::AgentInspectionRecorded>(
            ctrl_ep, handles, "insp",
            &tx::build_ws_agent_inspection_recorded_event);
        !r.has_value()) {
      return r;
    }
    if (auto r = subscribe_ws_bridge<hw::LeaseChanged>(
            ctrl_ep, handles, "lease", &tx::build_ws_lease_changed_event);
        !r.has_value()) {
      return r;
    }
    if (auto r = subscribe_ws_bridge<hw::HardwareStatusChanged>(
            ctrl_ep, handles, "hw",
            &tx::build_ws_hardware_status_changed_event);
        !r.has_value()) {
      return r;
    }
    if (auto r = subscribe_ws_bridge<hw::HardwareConfigApplied>(
            ctrl_ep, handles, "hwcfg",
            &tx::build_ws_hardware_config_applied_event);
        !r.has_value()) {
      return r;
    }
    if (auto r = subscribe_ws_bridge<hw::HardwareReleasedEvent>(
            ctrl_ep, handles, "hwrel", &tx::build_ws_hardware_released_event);
        !r.has_value()) {
      return r;
    }
    if (auto r = subscribe_ws_bridge<hw::HardwareAcquiredEvent>(
            ctrl_ep, handles, "hwacq", &tx::build_ws_hardware_acquired_event);
        !r.has_value()) {
      return r;
    }
    if (auto r = subscribe_ws_bridge<acq::CaptureReady>(
            ctrl_ep, handles, "cap", &tx::build_ws_capture_ready_event);
        !r.has_value()) {
      return r;
    }
    if (auto r = subscribe_ws_bridge<acq::CapturePersisted>(
            ctrl_ep, handles, "pers", &tx::build_ws_capture_persisted_event);
        !r.has_value()) {
      return r;
    }
    if (auto r = subscribe_ws_bridge<acq::CaptureFailed>(
            ctrl_ep, handles, "caperr", &tx::build_ws_capture_failed_event);
        !r.has_value()) {
      return r;
    }
    if (auto r = subscribe_ws_bridge<an::AnalysisCompleted>(
            ctrl_ep, handles, "an", &tx::build_ws_analysis_completed_event);
        !r.has_value()) {
      return r;
    }
    // Normal field edits on config/ui.json emit both ConfigChanged and
    // UiConfigUpdated; bridge UiConfigUpdated only when diffs is empty
    // (degraded/unknown-key-only reloads) so clients receive exactly one
    // config.changed WS event per reload.
    if (auto r = add(bus.subscribe<cfg::UiConfigUpdated>(
            ctrl_ep,
            [this](const ws::EventEnvelope<cfg::UiConfigUpdated>& env) {
              if (!env.payload.diffs.empty()) {
                return;
              }
              broadcast_json_event(tx::build_ws_ui_config_updated_event(
                  env.payload,
                  format_bus_correlation_id(env.meta.correlation_id, "uicfg"),
                  current_wall_timestamp_ns()));
            }));
        !r.has_value()) {
      return r;
    }
    if (auto r = subscribe_ws_bridge<cfg::ConfigRequiresRestart>(
            ctrl_ep, handles, "restart",
            &tx::build_ws_config_requires_restart_event);
        !r.has_value()) {
      return r;
    }
    if (auto r = subscribe_ws_bridge<cfg::ConfigRejected>(
            ctrl_ep, handles, "cfgrej", &tx::build_ws_config_rejected_event);
        !r.has_value()) {
      return r;
    }
    return subscribe_ws_bridge<cfg::SettingsProfilesChanged>(
        ctrl_ep, handles, "profiles",
        &tx::build_ws_settings_profiles_changed_event);
  }

  [[nodiscard]] std::expected<bool, std::string> claim_portmap_if_enabled(
      const std::string& bind_host, std::uint16_t http_port) const {
    if (!options.enable_portmap || !options.enable_tcp || http_port == 0U) {
      return false;
    }
    // portmap lets a second scoped take over the claim of a running one and
    // then delete it, so a taken port must fail before the registry is touched.
    if (const auto port_free =
            BeastServer::check_port_free(bind_host, http_port);
        !port_free.has_value()) {
      return std::unexpected(format_transport_error(port_free.error()));
    }
    // Release packages do not contain the developer port registry.
    std::error_code ec;
    if (!std::filesystem::exists(options.portmap_script_path, ec)) {
      return false;
    }
    const auto pm =
        run_portmap_execv(options.portmap_script_path,
                          {"claim", "--app", std::string(kPortmapAppName),
                           "--port", std::to_string(http_port), "--pid",
                           std::to_string(::getpid()), "--no-prompt"});
    if (pm.exit_code == 0) {
      return true;
    }
    if (pm.exit_code == kPortmapExitNotInstalled) {
      std::cerr << "[transport] WARNING: portmap is unavailable; port "
                << http_port << " is unregistered";
      if (!pm.output.empty()) {
        std::cerr << " (" << pm.output << ")";
      }
      std::cerr << '\n';
      return false;
    }
    std::string detail = "portmap claim failed for scope-lab-api port " +
                         std::to_string(http_port) + " (exit " +
                         std::to_string(pm.exit_code) + ")";
    if (!pm.output.empty()) {
      detail += ": ";
      detail += pm.output;
    }
    const TransportError err =
        ws::make_error(TransportErrorCode::PortmapCollision, std::move(detail),
                       std::string(kSystemName));
    return std::unexpected(format_transport_error(err));
  }

  void release_portmap_if_claimed(bool was_claimed) const {
    if (!was_claimed) {
      return;
    }
    (void)run_portmap_execv(options.portmap_script_path,
                            {"release", "--app", std::string(kPortmapAppName)});
  }

  auto stop_impl() -> std::expected<void, ws::systems::SystemError> {
    std::vector<ws::RegistrationHandle> handles;
    std::shared_ptr<ws::Endpoint> ctrl_ep;
    std::shared_ptr<ws::Endpoint> prev_ep;
    std::shared_ptr<BeastServer> srv;
    std::shared_ptr<UdsServer> uds;
    bool had_portmap = false;

    {
      std::scoped_lock lk(state_mutex);
      // start() can throw after it published the servers; stop those as well.
      if (!started && beast_server == nullptr && uds_server == nullptr) {
        health = ws::systems::HealthStatus{
            .state = ws::systems::Health::Stopped,
            .detail = std::nullopt,
        };
        return {};
      }
      stopping.store(true, std::memory_order_release);
      handles.swap(bus_handles);
      ctrl_ep = std::move(control_endpoint);
      prev_ep = std::move(preview_endpoint);
      srv = std::move(beast_server);
      uds = std::move(uds_server);
      had_portmap = endpoint_info.portmap_claimed;
      endpoint_info.portmap_claimed = false;
      endpoint_info.tcp_listening = false;
      endpoint_info.uds_listening = false;
      endpoint_info.bound_http_port = 0U;
    }

    for (auto& h : handles) {
      h.unsubscribe();
    }
    discard_stop_drain(prev_ep);
    discard_stop_drain(ctrl_ep);

    // Release dispatch workers blocked on captures so the servers below drain
    // promptly instead of waiting out each capture's trigger timeout.
    if (srv != nullptr) {
      srv->begin_stop();
    }
    if (uds != nullptr) {
      uds->begin_stop();
    }
    if (dispatcher != nullptr) {
      dispatcher->begin_shutdown();
    }
    if (srv != nullptr) {
      srv->stop();
    }
    if (uds != nullptr) {
      uds->stop();
    }
    {
      std::scoped_lock lk(preview_stream_mutex);
      set_preview_stream_locked(false);
      preview_streaming = false;
    }
    release_portmap_if_claimed(had_portmap);

    {
      std::scoped_lock lk(state_mutex);
      started = false;
      stopping.store(false, std::memory_order_release);
      health = ws::systems::HealthStatus{
          .state = ws::systems::Health::Stopped,
          .detail = std::nullopt,
      };
    }
    return {};
  }

  ws::Bus& bus;
  TransportSystemOptions options;
  ws::ConfigSchema schema;

  mutable std::mutex state_mutex;
  bool initialized = false;
  bool started = false;
  std::atomic<bool> stopping{false};
  ws::systems::HealthStatus health{
      .state = ws::systems::Health::Stopped,
      .detail = std::nullopt,
  };
  TransportSettings settings;
  std::string resolved_node_id;
  std::string resolved_api_token;
  TransportEndpointInfo endpoint_info;

  std::unique_ptr<AuthMiddleware> auth;
  std::unique_ptr<ApiDispatcher> dispatcher;
  std::shared_ptr<BeastServer> beast_server;
  std::shared_ptr<UdsServer> uds_server;

  std::shared_ptr<ws::Endpoint> control_endpoint;
  std::shared_ptr<ws::Endpoint> preview_endpoint;

  // Lock order: preview_stream_mutex -> state_mutex.
  std::mutex preview_stream_mutex;
  bool preview_streaming = false;
  std::vector<ws::RegistrationHandle> bus_handles;
};

TransportSystem::TransportSystem(ws::Bus& bus)
    : TransportSystem(bus, TransportSystemOptions{}) {}

TransportSystem::TransportSystem(ws::Bus& bus, TransportSystemOptions options)
    : impl_(std::make_unique<Impl>(bus, std::move(options))) {}

TransportSystem::~TransportSystem() = default;

auto TransportSystem::initialize(std::filesystem::path const& config_path,
                                 std::string_view user_overrides_json)
    -> std::expected<void, ws::systems::SystemError> {
  std::optional<ws::systems::config::ConfigRejected> rejected_event;
  std::optional<ws::systems::SystemError> init_error;

  {
    std::scoped_lock lk(impl_->state_mutex);
    if (impl_->started) {
      return ws::unexpected_error(
          ws::systems::SystemErrorCode::InvalidState,
          "Cannot initialize TransportSystem while running",
          "TransportSystem::initialize");
    }

    auto fail_init = [&](std::string field_path, std::string msg,
                         bool emit_config_rejected) {
      impl_->health = ws::systems::HealthStatus{
          .state = ws::systems::Health::Failed,
          .detail = msg,
      };
      if (emit_config_rejected) {
        rejected_event = ws::systems::config::ConfigRejected{
            .target = ws::systems::config::ConfigTarget::System,
            .system = std::string(kSystemName),
            .field_path = std::move(field_path),
            .reason = msg,
        };
      }
      init_error =
          ws::make_error(ws::systems::SystemErrorCode::InitFailed,
                         std::move(msg), "TransportSystem::initialize");
    };

    auto init_body = [&]() {
      if (config_path.empty()) {
        fail_init(std::string(kSystemName), "config_path must not be empty",
                  true);
        return;
      }

      auto loaded = ws::details::common::load_merged_system_config(
          impl_->schema, config_path, kSystemName,
          impl_->options.tier1_overrides_json, user_overrides_json);
      if (!loaded.has_value()) {
        fail_init(ws::details::common::extract_error_field_path(kSystemName,
                                                                loaded.error()),
                  ws::format_config_error(loaded.error()), true);
        return;
      }

      TransportSettings next = extract_transport_settings(*loaded);
      for (std::string* path :
           {&next.ui_dist_dir, &next.tls_cert_path, &next.tls_key_path}) {
        *path =
            ws::details::common::resolve_from_project_root(config_path, *path)
                .string();
      }
      const std::string node_id = next.node_id.empty()
                                      ? ws::details::platform::default_node_id()
                                      : next.node_id;
      const std::string token =
          resolve_transport_api_token(next, impl_->options.auth_token_override);

      if (auto mode_ok = ws::details::platform::parse_octal_mode(next.uds_mode);
          !mode_ok.has_value()) {
        const TransportError err =
            ws::make_error(TransportErrorCode::InvalidTransportConfig,
                           "Invalid uds_mode '" + next.uds_mode +
                               "': " + mode_ok.error().message,
                           std::string(kSystemName));
        fail_init("transport.uds_mode", format_transport_error(err), false);
        return;
      }

      if (auto sec_ok = validate_transport_security_config(next, token);
          !sec_ok.has_value()) {
        fail_init("transport", format_transport_error(sec_ok.error()), false);
        return;
      }

      auto auth_res = AuthMiddleware::create(next, token, next.http_port,
                                             impl_->options.clock_now);
      if (!auth_res.has_value()) {
        fail_init("transport", format_transport_error(auth_res.error()), false);
        return;
      }

      auto auth_ptr = std::make_unique<AuthMiddleware>(std::move(*auth_res));
      ApiDispatcherConfig disp_cfg{
          .node_id = node_id,
          .version = std::string(kSystemVersion),
          .max_request_body_bytes = next.max_request_body_bytes,
          .clock_now = impl_->options.clock_now,
          .app_status_json_provider = impl_->options.app_status_json_provider,
          .active_ws_clients_provider = [impl_ptr =
                                             impl_.get()]() -> std::size_t {
            std::shared_ptr<BeastServer> srv;
            {
              std::scoped_lock lock(impl_ptr->state_mutex);
              srv = impl_ptr->beast_server;
            }
            return srv != nullptr ? srv->active_ws_client_count() : 0U;
          },
      };
      auto disp_ptr = std::make_unique<ApiDispatcher>(impl_->bus, *auth_ptr,
                                                      std::move(disp_cfg));

      impl_->settings = std::move(next);
      impl_->resolved_node_id = node_id;
      impl_->resolved_api_token = token;
      impl_->auth = std::move(auth_ptr);
      impl_->dispatcher = std::move(disp_ptr);
      impl_->endpoint_info = TransportEndpointInfo{
          .node_id = impl_->resolved_node_id,
          .mode = impl_->settings.mode,
          .bind_host = impl_->settings.bind_host,
          .bound_http_port = 0U,
          .tcp_listening = false,
          .tls_enabled = impl_->settings.tls_enabled,
          .behind_tls_proxy = impl_->settings.behind_tls_proxy,
          .auth_required = impl_->auth->auth_required(),
          .uds_listening = false,
          .resolved_uds_path = {},
          .portmap_claimed = false,
      };
      impl_->initialized = true;
      impl_->health = ws::systems::HealthStatus{
          .state = ws::systems::Health::Stopped,
          .detail = "initialized",
      };
    };

    init_body();
  }

  if (rejected_event.has_value()) {
    impl_->publish_event(std::move(*rejected_event));
  }
  if (init_error.has_value()) {
    return std::unexpected(std::move(*init_error));
  }
  return {};
}

auto TransportSystem::start() -> std::expected<void, ws::systems::SystemError> {
  TransportSettings active_settings;
  std::string node_id;
  {
    std::scoped_lock lk(impl_->state_mutex);
    if (!impl_->initialized) {
      return ws::unexpected_error(
          ws::systems::SystemErrorCode::InvalidState,
          "TransportSystem must be initialized before start",
          "TransportSystem::start");
    }
    if (impl_->started) {
      return ws::unexpected_error(ws::systems::SystemErrorCode::InvalidState,
                                  "TransportSystem is already started",
                                  "TransportSystem::start");
    }
    active_settings = impl_->settings;
    node_id = impl_->resolved_node_id;
  }
  impl_->dispatcher->end_shutdown();

  bool portmap_claimed = false;
  std::shared_ptr<BeastServer> srv;
  std::shared_ptr<UdsServer> uds;
  std::shared_ptr<ws::Endpoint> ctrl_ep;
  std::shared_ptr<ws::Endpoint> prev_ep;
  std::vector<ws::RegistrationHandle> handles;

  auto fail_start =
      [&](std::string msg) -> std::expected<void, ws::systems::SystemError> {
    for (auto& h : handles) {
      h.unsubscribe();
    }
    discard_stop_drain(prev_ep);
    discard_stop_drain(ctrl_ep);
    if (uds != nullptr) {
      uds->stop();
    }
    if (srv != nullptr) {
      srv->stop();
    }
    {
      std::scoped_lock lk(impl_->preview_stream_mutex);
      impl_->set_preview_stream_locked(false);
      impl_->preview_streaming = false;
    }
    impl_->release_portmap_if_claimed(portmap_claimed);
    {
      std::scoped_lock lk(impl_->state_mutex);
      impl_->beast_server.reset();
      impl_->uds_server.reset();
      impl_->health = ws::systems::HealthStatus{
          .state = ws::systems::Health::Failed,
          .detail = msg,
      };
    }
    return ws::unexpected_error(ws::systems::SystemErrorCode::StartFailed,
                                std::move(msg), "TransportSystem::start");
  };

  auto pm_res = impl_->claim_portmap_if_enabled(active_settings.bind_host,
                                                active_settings.http_port);
  if (!pm_res.has_value()) {
    return fail_start(std::move(pm_res.error()));
  }
  portmap_claimed = *pm_res;

  // Set before listening: the first request may already ask for the status.
  {
    std::scoped_lock lk(impl_->state_mutex);
    impl_->health = ws::systems::HealthStatus{
        .state = ws::systems::Health::Healthy,
        .detail = std::nullopt,
    };
  }

  const auto refused_requests = std::make_shared<RefusedRequestLog>();
  std::uint16_t bound_port = 0U;
  if (impl_->options.enable_tcp) {
    BeastServerConfig srv_cfg{
        .node_id = node_id,
        .mode = active_settings.mode,
        .bind_host = active_settings.bind_host,
        .http_port = active_settings.http_port,
        .tls_enabled = active_settings.tls_enabled,
        .tls_cert_path = active_settings.tls_cert_path,
        .tls_key_path = active_settings.tls_key_path,
        .behind_tls_proxy = active_settings.behind_tls_proxy,
        .ui_dist_dir = active_settings.ui_dist_dir,
        .ws_heartbeat_interval_s = active_settings.ws_heartbeat_interval_s,
        .ws_heartbeat_timeout_s = active_settings.ws_heartbeat_timeout_s,
        .max_request_body_bytes = active_settings.max_request_body_bytes,
        .clock_now = impl_->options.clock_now,
        .limits = {},
        .refused_requests = refused_requests,
    };
    BeastServerCallbacks srv_cbs{
        .on_ws_client_connected =
            [impl_ptr = impl_.get()](const std::string& id,
                                     const std::string& addr) {
              impl_ptr->on_ws_client_connected(id, addr);
            },
        .on_ws_client_disconnected =
            [impl_ptr = impl_.get()](const std::string& id,
                                     const std::string& reason) {
              impl_ptr->on_ws_client_disconnected(id, reason);
            },
        .on_preview_clients_changed =
            [impl_ptr = impl_.get()]() { impl_ptr->sync_preview_stream(); },
    };
    srv = std::make_shared<BeastServer>(*impl_->dispatcher, *impl_->auth,
                                        std::move(srv_cfg), std::move(srv_cbs));
    if (auto res = srv->start(); !res.has_value()) {
      return fail_start(format_transport_error(res.error()));
    }
    bound_port = srv->bound_port();
    impl_->auth->set_bound_http_port(bound_port);
  }

  std::string resolved_uds;
  if (impl_->options.enable_uds) {
    UdsServerConfig uds_cfg{
        .preferred_uds_path = active_settings.uds_path,
        .uds_mode = active_settings.uds_mode,
        .max_request_body_bytes = active_settings.max_request_body_bytes,
        .max_connections = ws::details::transport::kMaxUdsConnections,
        .header_timeout = ws::details::transport::kRequestHeaderTimeout,
        .refused_requests = refused_requests,
    };
    uds = std::make_shared<UdsServer>(*impl_->dispatcher, std::move(uds_cfg));
    if (auto res = uds->start(); !res.has_value()) {
      return fail_start(format_transport_error(res.error()));
    }
    resolved_uds = uds->resolved_path().string();
  }

  auto ctrl_res = impl_->bus.create_endpoint(ws::EndpointConfig{
      .name = "transport.control",
      .queue_capacity = kControlEndpointCapacity,
      .overflow_policy = ws::OverflowPolicy::DropOldest,
  });
  if (!ctrl_res.has_value()) {
    return fail_start(ws::format_bus_error(ctrl_res.error()));
  }
  ctrl_ep = std::move(*ctrl_res);

  auto prev_res = impl_->bus.create_endpoint(ws::EndpointConfig{
      .name = "transport.preview",
      .queue_capacity = kPreviewEndpointCapacity,
      .overflow_policy = ws::OverflowPolicy::DropOldest,
  });
  if (!prev_res.has_value()) {
    return fail_start(ws::format_bus_error(prev_res.error()));
  }
  prev_ep = std::move(*prev_res);

  TransportEndpointInfo ep_info;
  {
    std::scoped_lock lk(impl_->state_mutex);
    impl_->beast_server = srv;
    impl_->uds_server = uds;
    impl_->endpoint_info = TransportEndpointInfo{
        .node_id = node_id,
        .mode = active_settings.mode,
        .bind_host = active_settings.bind_host,
        .bound_http_port = bound_port,
        .tcp_listening = (srv != nullptr),
        .tls_enabled = active_settings.tls_enabled,
        .behind_tls_proxy = active_settings.behind_tls_proxy,
        .auth_required = impl_->auth->auth_required(),
        .uds_listening = (uds != nullptr),
        .resolved_uds_path = resolved_uds,
        .portmap_claimed = portmap_claimed,
    };
    ep_info = impl_->endpoint_info;
  }

  if (auto reg = impl_->register_bus_handlers(ctrl_ep, prev_ep, handles);
      !reg.has_value()) {
    return fail_start(reg.error().message.value_or("Bus registration failed"));
  }
  if (auto start_ctrl = ctrl_ep->start_worker(); !start_ctrl.has_value()) {
    return fail_start(ws::format_bus_error(start_ctrl.error()));
  }
  if (auto start_prev = prev_ep->start_worker(); !start_prev.has_value()) {
    return fail_start(ws::format_bus_error(start_prev.error()));
  }

  {
    std::scoped_lock lk(impl_->state_mutex);
    impl_->control_endpoint = std::move(ctrl_ep);
    impl_->preview_endpoint = std::move(prev_ep);
    impl_->bus_handles = std::move(handles);
    impl_->started = true;
  }

  // Clients may have subscribed before the server was published above.
  impl_->sync_preview_stream();
  impl_->publish_event(TransportStarted{
      .endpoint = std::move(ep_info),
      .timestamp_ns = current_wall_timestamp_ns(),
  });
  return {};
}

auto TransportSystem::stop() -> std::expected<void, ws::systems::SystemError> {
  return impl_->stop_impl();
}

auto TransportSystem::name() const -> std::string_view { return kSystemName; }

auto TransportSystem::version() const -> std::string_view {
  return kSystemVersion;
}

auto TransportSystem::health() const -> ws::systems::HealthStatus {
  std::scoped_lock lk(impl_->state_mutex);
  return impl_->health;
}

TransportSettings TransportSystem::settings() const {
  std::scoped_lock lk(impl_->state_mutex);
  return impl_->settings;
}

TransportEndpointInfo TransportSystem::endpoint_info() const {
  std::scoped_lock lk(impl_->state_mutex);
  return impl_->endpoint_info;
}

TransportStatusSnapshot TransportSystem::status_snapshot() const {
  return impl_->build_status_snapshot();
}

}  // namespace ws::systems::transport
