#include <isystem.h>
#include <systems/acquisition/acquisition_system.h>
#include <systems/analysis/analysis_system.h>
#include <systems/config/config_system.h>
#include <systems/hardware/hardware_system.h>
#include <systems/transport/transport_system.h>
#include <user_api.h>
#include <ws/bus/bus.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <exception>
#include <expected>
#include <filesystem>
#include <iostream>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "app/app_options.h"
#include "details/platform/platform.h"

namespace ws {

namespace {

using app_detail::make_app_error;
using details::platform::SignalWakeup;
using systems::Health;
using systems::ISystem;

[[nodiscard]] AppError from_system_error(AppErrorCode code,
                                         std::string_view system,
                                         const systems::SystemError& error) {
  return make_app_error(
      code, std::string(system) + ": " + systems::format_system_error(error));
}

// "::1" becomes "[::1]"; every other host is already usable in a URL.
[[nodiscard]] std::string url_host(const std::string& host) {
  return host.contains(':') ? "[" + host + "]" : host;
}

}  // namespace

class App::Impl {
 public:
  Impl() = default;
  ~Impl() {
    try {
      release_waiters();
      if (const auto stopped = stop_all(); !stopped.has_value()) {
        std::cerr << "scoped: " << format_app_error(stopped.error()) << '\n';
      }
    } catch (const std::exception& ex) {
      std::fputs(ex.what(), stderr);
    }
  }

  Impl(const Impl&) = delete;
  Impl& operator=(const Impl&) = delete;
  Impl(Impl&&) = delete;
  Impl& operator=(Impl&&) = delete;

  [[nodiscard]] AppResult<void> start_all(const AppConfig& config) {
    const auto config_path =
        app_detail::find_app_config(config, app_detail::default_config_roots());
    if (!config_path.has_value()) {
      return std::unexpected(config_path.error());
    }

    bus = std::make_unique<Bus>();
    auto config_system = std::make_unique<systems::config::ConfigSystem>(*bus);
    auto& cfg = *config_system;
    auto manifest = cfg.load_app_config(*config_path);
    if (!manifest.has_value()) {
      return std::unexpected(
          make_app_error(AppErrorCode::ConfigInvalid,
                         ws::format_config_error(manifest.error())));
    }

    const auto launch = [&](std::unique_ptr<ISystem> system) {
      return start_system(std::move(system), cfg, *manifest, config);
    };
    const auto tier1 = [&cfg](std::string_view name) {
      return cfg.extract_tier1_overrides(name);
    };

    if (auto r = launch(std::move(config_system)); !r.has_value()) {
      return r;
    }
    systems::hardware::HardwareSystemOptions hardware_options;
    hardware_options.tier1_overrides_json = tier1("hardware");
    if (auto r = launch(std::make_unique<systems::hardware::HardwareSystem>(
            *bus, std::move(hardware_options)));
        !r.has_value()) {
      return r;
    }
    cfg.restore_active_settings_profile();
    systems::acquisition::AcquisitionSystemOptions acquisition_options;
    acquisition_options.tier1_overrides_json = tier1("acquisition");
    if (auto r =
            launch(std::make_unique<systems::acquisition::AcquisitionSystem>(
                *bus, std::move(acquisition_options)));
        !r.has_value()) {
      return r;
    }
    systems::analysis::AnalysisSystemOptions analysis_options;
    analysis_options.tier1_overrides_json = tier1("analysis");
    if (auto r = launch(std::make_unique<systems::analysis::AnalysisSystem>(
            *bus, std::move(analysis_options)));
        !r.has_value()) {
      return r;
    }
    systems::transport::TransportSystemOptions transport_options;
    transport_options.tier1_overrides_json = tier1("transport");
    transport_options.app_status_json_provider = [this]() {
      return status_overlay_json();
    };
    const auto config_dir = config_path->parent_path();
    transport_options.portmap_script_path =
        (config_dir.filename() == "config" ? config_dir.parent_path()
                                           : config_dir) /
        "scripts/portmap.sh";
    auto transport_system =
        std::make_unique<systems::transport::TransportSystem>(
            *bus, std::move(transport_options));
    transport = transport_system.get();
    return launch(std::move(transport_system));
  }

  // Gives SIGINT and SIGTERM back to the process, so a second one can end a
  // stuck shutdown, and wakes every thread in wait_for_shutdown().
  void release_waiters() {
    std::scoped_lock lock(wakeup_mutex);
    if (wakeup != nullptr) {
      wakeup->uninstall_signal_handlers();
      (void)wakeup->notify().has_value();
      wakeup = nullptr;
    }
  }

  // Stops everything that was started, last first, and reports the first error.
  [[nodiscard]] AppResult<void> stop_all() {
    AppResult<void> result;
    transport = nullptr;
    for (const auto& system : std::views::reverse(running_systems)) {
      const auto stopped = system->stop();
      if (!stopped.has_value() && result.has_value()) {
        result = std::unexpected(from_system_error(
            AppErrorCode::SystemStopFailed, system->name(), stopped.error()));
      }
    }
    if (bus != nullptr) {
      const auto drained = bus->stop_and_drain();
      if (!drained.has_value() && result.has_value()) {
        result = std::unexpected(
            make_app_error(AppErrorCode::SystemStopFailed,
                           "bus: " + ws::format_bus_error(drained.error())));
      }
    }
    while (!running_systems.empty()) {
      running_systems.pop_back();
    }
    bus.reset();
    return result;
  }

  [[nodiscard]] AppStatus status() const {
    AppStatus out;
    out.running = running;
    for (const auto& system : running_systems) {
      const auto health = system->health();
      if (health.is_healthy()) {
        ++out.healthy_systems;
        continue;
      }
      ++out.degraded_systems;
      if (!out.degraded_detail.has_value()) {
        out.degraded_detail =
            std::string(system->name()) + ": " +
            health.detail.value_or(std::string(to_string(health.state)));
      }
    }
    return out;
  }

  // Held by start(), stop(), status() and endpoint().
  mutable std::mutex mutex;
  bool running = false;
  std::unique_ptr<Bus> bus;
  std::vector<std::unique_ptr<ISystem>> running_systems;
  systems::transport::TransportSystem* transport = nullptr;

  // Shared with waiting threads, so they need no lock while they wait.
  std::mutex wakeup_mutex;
  std::shared_ptr<SignalWakeup> wakeup;

 private:
  [[nodiscard]] AppResult<void> start_system(
      std::unique_ptr<ISystem> system,
      const systems::config::ConfigSystem& config_system,
      const systems::config::AppConfigManifest& manifest,
      const AppConfig& config) {
    const std::string name(system->name());
    const auto entry = manifest.systems.find(name);
    if (entry == manifest.systems.end()) {
      return std::unexpected(
          make_app_error(AppErrorCode::ConfigInvalid,
                         "App config has no 'systems." + name + "' entry"));
    }
    const auto initialized = system->initialize(
        entry->second.config_path,
        app_detail::apply_startup_overrides(
            name, config_system.extract_system_overrides(name), config));
    if (!initialized.has_value()) {
      return std::unexpected(from_system_error(AppErrorCode::SystemInitFailed,
                                               name, initialized.error()));
    }
    // Registered first: a partly started system must be stopped as well.
    running_systems.push_back(std::move(system));
    const auto started = running_systems.back()->start();
    if (!started.has_value()) {
      return std::unexpected(from_system_error(AppErrorCode::SystemStartFailed,
                                               name, started.error()));
    }
    return {};
  }

  // Overlay for GET /api/v1/status, listing only systems that are not healthy.
  // Called by transport workers, which run only while running_systems is
  // complete: transport starts last and stops first.
  [[nodiscard]] std::string status_overlay_json() const {
    nlohmann::json out{{"version", SCOPED_VERSION}};
    bool failed = false;
    for (const auto& system : running_systems) {
      const auto health = system->health();
      if (health.is_healthy()) {
        continue;
      }
      failed = failed || health.state == Health::Failed;
      nlohmann::json entry{{"state", to_string(health.state)}};
      if (health.detail.has_value()) {
        entry["detail"] = *health.detail;
      }
      out["systems"][std::string(system->name())] = std::move(entry);
    }
    if (out.contains("systems")) {
      out["daemon_health"] = failed ? "failed" : "degraded";
    }
    return out.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
  }
};

App::App() : impl_(std::make_unique<Impl>()) {}
App::~App() = default;

auto App::start(const AppConfig& config) -> AppResult<void> {
  std::scoped_lock lock(impl_->mutex);
  if (impl_->running) {
    return std::unexpected(make_app_error(AppErrorCode::AlreadyRunning,
                                          "scoped is already running"));
  }

  // Handlers first, so a signal during startup ends in a clean shutdown.
  auto created = SignalWakeup::create();
  if (!created.has_value()) {
    return std::unexpected(
        make_app_error(AppErrorCode::SystemStartFailed,
                       "signals: " + created.error().message));
  }
  const auto wakeup = std::make_shared<SignalWakeup>(std::move(*created));
  if (const auto installed = wakeup->install_signal_handlers();
      !installed.has_value()) {
    return std::unexpected(
        make_app_error(AppErrorCode::SystemStartFailed,
                       "signals: " + installed.error().message));
  }
  {
    std::scoped_lock wakeup_lock(impl_->wakeup_mutex);
    impl_->wakeup = wakeup;
  }

  AppResult<void> started;
  try {
    started = impl_->start_all(config);
  } catch (const std::exception& ex) {
    started = std::unexpected(
        make_app_error(AppErrorCode::SystemStartFailed, ex.what()));
  }
  if (!started.has_value()) {
    impl_->release_waiters();
    // The startup error is the one worth reporting.
    (void)impl_->stop_all().has_value();
    return started;
  }
  impl_->running = true;
  return {};
}

auto App::wait_for_shutdown() -> AppResult<void> {
  std::shared_ptr<SignalWakeup> wakeup;
  {
    std::scoped_lock lock(impl_->mutex, impl_->wakeup_mutex);
    if (!impl_->running) {
      return std::unexpected(
          make_app_error(AppErrorCode::NotRunning, "scoped is not running"));
    }
    wakeup = impl_->wakeup;
  }
  while (!wakeup->is_notified()) {
    // Bounded, because one waiter can consume the wakeup of another.
    if (const auto waited = wakeup->wait_for(std::chrono::seconds(1));
        !waited.has_value()) {
      return std::unexpected(
          make_app_error(AppErrorCode::SystemStopFailed,
                         "waiting for signals: " + waited.error().message));
    }
  }
  return {};
}

void App::request_shutdown() noexcept {
  std::scoped_lock lock(impl_->wakeup_mutex);
  if (impl_->wakeup != nullptr) {
    (void)impl_->wakeup->notify().has_value();
  }
}

auto App::stop() -> AppResult<void> {
  std::scoped_lock lock(impl_->mutex);
  if (!impl_->running) {
    return std::unexpected(
        make_app_error(AppErrorCode::NotRunning, "scoped is not running"));
  }
  impl_->release_waiters();
  impl_->running = false;
  return impl_->stop_all();
}

auto App::status() const -> AppStatus {
  std::scoped_lock lock(impl_->mutex);
  return impl_->status();
}

auto App::endpoint() const
    -> std::optional<systems::transport::TransportEndpointInfo> {
  std::scoped_lock lock(impl_->mutex);
  if (!impl_->running) {
    return std::nullopt;
  }
  return impl_->transport->endpoint_info();
}

auto App::ready_line() const -> std::string {
  const auto info = endpoint();
  if (!info.has_value()) {
    return "scoped " SCOPED_VERSION " is not running";
  }
  std::string out = "scoped " SCOPED_VERSION " ready";
  if (info->tcp_listening) {
    out += std::string(" ") + (info->tls_enabled ? "https" : "http") + "://" +
           url_host(info->bind_host) + ":" +
           std::to_string(info->bound_http_port);
  }
  if (info->uds_listening) {
    out += " unix:" + info->resolved_uds_path;
  }
  return out + " node=" + info->node_id;
}

}  // namespace ws
