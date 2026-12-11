#include <systems/config/config_system.h>
#include <systems/config/config_types.h>
#include <unistd.h>
#include <user_types.h>
#include <ws/bus/bus.h>

#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "details/systems/config/file_watcher.h"

namespace {

using ws::systems::Health;
using ws::systems::SystemErrorCode;
using ws::systems::config::ConfigChanged;
using ws::systems::config::ConfigFieldDiff;
using ws::systems::config::ConfigLoaded;
using ws::systems::config::ConfigRejected;
using ws::systems::config::ConfigRequiresRestart;
using ws::systems::config::ConfigSystem;
using ws::systems::config::ConfigTarget;
using ws::systems::config::GetUiConfig;
using ws::systems::config::ReloadConfig;
using ws::systems::config::UiConfigSnapshot;
using ws::systems::config::UiConfigUpdated;

class TempDir {
 public:
  TempDir() {
    std::string tmpl =
        (std::filesystem::temp_directory_path() / "scope_lab_cfg_test_XXXXXX")
            .string();
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    char* created = ::mkdtemp(buf.data());
    REQUIRE(created != nullptr);
    path_ = std::filesystem::path(created);
  }

  ~TempDir() {
    std::error_code ec;
    std::filesystem::remove_all(path_, ec);
  }

  TempDir(const TempDir&) = delete;
  TempDir& operator=(const TempDir&) = delete;

  [[nodiscard]] const std::filesystem::path& path() const noexcept {
    return path_;
  }

  [[nodiscard]] std::filesystem::path write_file(
      const std::filesystem::path& rel_path, std::string_view content) const {
    const auto full = path_ / rel_path;
    std::filesystem::create_directories(full.parent_path());
    std::ofstream out(full, std::ios::out | std::ios::binary | std::ios::trunc);
    REQUIRE(out.is_open());
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    out.flush();
    REQUIRE(out.good());
    return full;
  }

 private:
  std::filesystem::path path_;
};

template <typename EventT>
class EventCollector {
 public:
  void push(const EventT& ev) {
    {
      std::scoped_lock lock(mutex_);
      events_.push_back(ev);
    }
    cv_.notify_all();
  }

  [[nodiscard]] bool wait_for_count(std::size_t min_count,
                                    std::chrono::milliseconds timeout) {
    std::unique_lock lock(mutex_);
    return cv_.wait_for(lock, timeout,
                        [&]() { return events_.size() >= min_count; });
  }

  [[nodiscard]] std::vector<EventT> snapshot() const {
    std::scoped_lock lock(mutex_);
    return events_;
  }

  [[nodiscard]] std::size_t count() const {
    std::scoped_lock lock(mutex_);
    return events_.size();
  }

 private:
  mutable std::mutex mutex_;
  std::condition_variable cv_;
  std::vector<EventT> events_;
};

struct TestBusObserver {
  std::shared_ptr<ws::Endpoint> endpoint;
  EventCollector<ConfigLoaded> loaded;
  EventCollector<ConfigChanged> changed;
  EventCollector<ConfigRejected> rejected;
  EventCollector<ConfigRequiresRestart> restart_required;
  EventCollector<UiConfigUpdated> ui_updated;
  std::vector<ws::SubscriptionHandle> handles;

  explicit TestBusObserver(ws::Bus& bus) {
    auto ep = bus.create_endpoint(ws::EndpointConfig{
        .name = "test_observer",
        .queue_capacity = 128,
        .overflow_policy = ws::OverflowPolicy::Reject,
    });
    REQUIRE(ep.has_value());
    endpoint = std::move(*ep);

    auto h1 = bus.subscribe<ConfigLoaded>(
        endpoint, [this](const ConfigLoaded& ev) { loaded.push(ev); });
    auto h2 = bus.subscribe<ConfigChanged>(
        endpoint, [this](const ConfigChanged& ev) { changed.push(ev); });
    auto h3 = bus.subscribe<ConfigRejected>(
        endpoint, [this](const ConfigRejected& ev) { rejected.push(ev); });
    auto h4 = bus.subscribe<ConfigRequiresRestart>(
        endpoint,
        [this](const ConfigRequiresRestart& ev) { restart_required.push(ev); });
    auto h5 = bus.subscribe<UiConfigUpdated>(
        endpoint, [this](const UiConfigUpdated& ev) { ui_updated.push(ev); });

    REQUIRE(h1.has_value());
    REQUIRE(h2.has_value());
    REQUIRE(h3.has_value());
    REQUIRE(h4.has_value());
    REQUIRE(h5.has_value());

    handles.push_back(std::move(*h1));
    handles.push_back(std::move(*h2));
    handles.push_back(std::move(*h3));
    handles.push_back(std::move(*h4));
    handles.push_back(std::move(*h5));

    REQUIRE(endpoint->start_worker().has_value());
  }

  ~TestBusObserver() {
    for (auto& handle : handles) {
      handle.unsubscribe();
    }
    if (endpoint) {
      const auto drain_res = endpoint->stop_and_drain();
      if (!drain_res.has_value()) {
        (void)drain_res.error().code;
      }
    }
  }
};

constexpr std::string_view kDefaultConfigSystemJson = R"({
  "system": "config",
  "schema_version": "0.1.0",
  "values": {
    "watch_enabled": true,
    "watch_poll_ms": 500,
    "ui_config_path": "config/ui.json"
  },
  "fields": {
    "watch_enabled": {
      "type": "boolean",
      "default": true,
      "user_override": false,
      "requires_restart": false
    },
    "watch_poll_ms": {
      "type": "integer",
      "default": 500,
      "minimum": 50,
      "maximum": 60000,
      "user_override": false,
      "requires_restart": false
    },
    "ui_config_path": {
      "type": "string",
      "default": "config/ui.json",
      "user_override": false,
      "requires_restart": true
    }
  }
})";

constexpr std::string_view kDefaultHardwareSystemJson = R"({
  "system": "hardware",
  "schema_version": "0.1.0",
  "values": {
    "driver": "mock",
    "mock_profile": "5444DMSO",
    "profiles_dir": "config/profiles",
    "capture_timeout_default_ms": 5000,
    "capture_timeout_max_ms": 60000,
    "preview_target_fps": 30
  },
  "fields": {
    "driver": {
      "type": "string",
      "default": "mock",
      "user_override": true,
      "requires_restart": true
    },
    "mock_profile": {
      "type": "string",
      "default": "5444DMSO",
      "user_override": true,
      "requires_restart": true
    },
    "profiles_dir": {
      "type": "string",
      "default": "config/profiles",
      "user_override": false,
      "requires_restart": true
    },
    "capture_timeout_default_ms": {
      "type": "integer",
      "default": 5000,
      "user_override": true,
      "requires_restart": false
    },
    "capture_timeout_max_ms": {
      "type": "integer",
      "default": 60000,
      "user_override": false,
      "requires_restart": false
    },
    "preview_target_fps": {
      "type": "integer",
      "default": 30,
      "user_override": true,
      "requires_restart": false
    }
  }
})";

constexpr std::string_view kDefaultUiJson = R"({
  "schema_version": "0.1.0",
  "theme": "dark",
  "default_view_mode": "full",
  "activity_log_limit": 1000,
  "stream_max_fps": 60,
  "ruler_units": "auto",
  "activity_log_collapsed": false,
  "user_preference_whitelist": [
    "theme",
    "default_view_mode",
    "ruler_units",
    "activity_log_collapsed"
  ]
})";

}  // namespace

TEST_CASE("ConfigSystem valid startup and health transitions", "[config]") {
  TempDir tmp;
  const auto cfg_path =
      tmp.write_file("config/systems/config.json", kDefaultConfigSystemJson);
  (void)tmp.write_file("config/ui.json", kDefaultUiJson);

  ws::Bus bus;
  TestBusObserver observer(bus);
  ConfigSystem sys(bus);

  REQUIRE(sys.name() == "config");
  REQUIRE(sys.version() == "0.1.0");
  REQUIRE(sys.health().state == Health::Stopped);

  // Starting before initialize must fail with InvalidState.
  const auto early_start = sys.start();
  REQUIRE_FALSE(early_start.has_value());
  REQUIRE(early_start.error().code == SystemErrorCode::InvalidState);

  REQUIRE(sys.initialize(cfg_path, "{}").has_value());
  REQUIRE(sys.health().state == Health::Stopped);
  REQUIRE(sys.settings().watch_enabled == true);
  REQUIRE(sys.settings().watch_poll_ms == 500);
  REQUIRE(sys.settings().ui_config_path == "config/ui.json");

  REQUIRE(sys.start().has_value());
  REQUIRE(sys.health().state == Health::Healthy);
  REQUIRE(sys.health().is_healthy());

  // Double start and initialize-while-running must fail with InvalidState.
  const auto dup_start = sys.start();
  REQUIRE_FALSE(dup_start.has_value());
  REQUIRE(dup_start.error().code == SystemErrorCode::InvalidState);

  const auto reinit = sys.initialize(cfg_path, "{}");
  REQUIRE_FALSE(reinit.has_value());
  REQUIRE(reinit.error().code == SystemErrorCode::InvalidState);

  // ConfigLoaded events for "config" and "ui" must be published on start().
  REQUIRE(observer.loaded.wait_for_count(2, std::chrono::milliseconds{1000}));
  const auto loaded = observer.loaded.snapshot();
  bool saw_config = false;
  bool saw_ui = false;
  for (const auto& ev : loaded) {
    if (ev.system == "config" && ev.target == ConfigTarget::System) {
      saw_config = true;
    }
    if (ev.system == "ui" && ev.target == ConfigTarget::Ui) {
      saw_ui = true;
    }
  }
  REQUIRE(saw_config);
  REQUIRE(saw_ui);

  REQUIRE(sys.stop().has_value());
  REQUIRE(sys.health().state == Health::Stopped);

  // Idempotent stop succeeds cleanly.
  REQUIRE(sys.stop().has_value());
  REQUIRE(sys.health().state == Health::Stopped);
}

TEST_CASE("ConfigSystem fails loud on non-whitelisted user_overrides_json",
          "[config]") {
  TempDir tmp;
  const auto cfg_path =
      tmp.write_file("config/systems/config.json", kDefaultConfigSystemJson);
  (void)tmp.write_file("config/ui.json", kDefaultUiJson);

  ws::Bus bus;
  TestBusObserver observer(bus);
  ConfigSystem sys(bus);

  const auto bad_override =
      sys.initialize(cfg_path, R"({"watch_poll_ms": 100})");
  REQUIRE_FALSE(bad_override.has_value());
  REQUIRE(bad_override.error().code == SystemErrorCode::InitFailed);
  REQUIRE(bad_override.error().message.has_value());
  REQUIRE(bad_override.error().message.value_or("").find("watch_poll_ms") !=
          std::string::npos);
  REQUIRE(sys.health().state == Health::Failed);

  REQUIRE(observer.rejected.wait_for_count(1, std::chrono::milliseconds{1000}));
  const auto rejections = observer.rejected.snapshot();
  REQUIRE(rejections.front().system == "config");
  REQUIRE(rejections.front().field_path == "config.watch_poll_ms");

  // Unknown key in user_overrides_json also fails loud.
  const auto unknown_key =
      sys.initialize(cfg_path, R"({"unknown_knob": true})");
  REQUIRE_FALSE(unknown_key.has_value());
  REQUIRE(unknown_key.error().code == SystemErrorCode::InitFailed);
  REQUIRE(unknown_key.error().message.has_value());
  REQUIRE(unknown_key.error().message.value_or("").find("unknown_knob") !=
          std::string::npos);

  // Malformed JSON override fails loud.
  const auto bad_json = sys.initialize(cfg_path, R"({"watch_poll_ms": )");
  REQUIRE_FALSE(bad_json.has_value());
  REQUIRE(bad_json.error().code == SystemErrorCode::InitFailed);
}

TEST_CASE(
    "ConfigSystem loads app/CI manifest and extracts per-system overrides",
    "[config]") {
  TempDir tmp;
  (void)tmp.write_file("config/systems/config.json", kDefaultConfigSystemJson);
  (void)tmp.write_file("config/systems/hardware.json",
                       kDefaultHardwareSystemJson);
  (void)tmp.write_file("config/ui.json", kDefaultUiJson);
  (void)tmp.write_file("config/user.config.json", R"({
    "hardware": {
      "capture_timeout_default_ms": 3500,
      "preview_target_fps": 20
    },
    "transport": {
      "http_port": 20755
    }
  })");
  const auto ci_cfg_path = tmp.write_file("config/ci.config.json", R"({
    "app": {
      "name": "scoped",
      "version": "0.1.0",
      "log_level": "debug",
      "data_dir": "tmp/test_captures",
      "user_config": "config/user.config.json"
    },
    "systems": {
      "config": {
        "config": "config/systems/config.json"
      },
      "hardware": {
        "config": "config/systems/hardware.json",
        "overrides": {
          "capture_timeout_max_ms": 10000
        }
      }
    }
  })");

  ws::Bus bus;
  ConfigSystem sys(bus);

  const auto manifest = sys.load_app_config(ci_cfg_path);
  REQUIRE(manifest.has_value());
  REQUIRE(manifest->app_name == "scoped");
  REQUIRE(manifest->log_level == "debug");
  REQUIRE(manifest->systems.contains("config"));
  REQUIRE(manifest->systems.contains("hardware"));

  const auto hw_user_json =
      nlohmann::json::parse(sys.extract_system_overrides("hardware"));
  REQUIRE(hw_user_json.at("capture_timeout_default_ms") == 3500);
  REQUIRE(hw_user_json.at("preview_target_fps") == 20);

  const auto transport_user_json =
      nlohmann::json::parse(sys.extract_system_overrides("transport"));
  REQUIRE(transport_user_json.at("http_port") == 20755);

  // Absent sections return "{}".
  REQUIRE(sys.extract_system_overrides("config") == "{}");
  REQUIRE(sys.extract_system_overrides("analysis") == "{}");

  // Tier-1 CI overrides stay distinct from Tier-2 user overrides.
  const auto hw_tier1 =
      nlohmann::json::parse(sys.extract_tier1_overrides("hardware"));
  REQUIRE(hw_tier1.at("capture_timeout_max_ms") == 10000);

  REQUIRE(sys.initialize(manifest->systems.at("config").config_path,
                         sys.extract_system_overrides("config"))
              .has_value());
}

TEST_CASE("ConfigSystem hot-reloads leaf-level diffs for system and user files",
          "[config]") {
  TempDir tmp;
  const auto cfg_path =
      tmp.write_file("config/systems/config.json", kDefaultConfigSystemJson);
  const auto hw_path = tmp.write_file("config/systems/hardware.json",
                                      kDefaultHardwareSystemJson);
  (void)tmp.write_file("config/ui.json", kDefaultUiJson);
  const auto user_path = tmp.write_file("config/user.config.json", "{}");
  const auto app_path = tmp.write_file("config/app.config.json", R"({
    "app": {
      "name": "scoped",
      "version": "0.1.0",
      "user_config": "config/user.config.json"
    },
    "systems": {
      "config": { "config": "config/systems/config.json" },
      "hardware": { "config": "config/systems/hardware.json" }
    }
  })");

  ws::Bus bus;
  TestBusObserver observer(bus);
  ConfigSystem sys(bus);

  const auto manifest = sys.load_app_config(app_path);
  REQUIRE(manifest.has_value());
  REQUIRE(sys.initialize(cfg_path, sys.extract_system_overrides("config"))
              .has_value());
  REQUIRE(sys.start().has_value());

  // 1. Hot-update config.watch_poll_ms in Tier-1 config/systems/config.json.
  (void)tmp.write_file("config/systems/config.json", R"({
    "system": "config",
    "schema_version": "0.1.0",
    "values": {
      "watch_enabled": true,
      "watch_poll_ms": 250,
      "ui_config_path": "config/ui.json"
    }
  })");

  REQUIRE(sys.poll_watched_files() >= 1U);
  REQUIRE(observer.changed.wait_for_count(1, std::chrono::milliseconds{1000}));
  {
    const auto events = observer.changed.snapshot();
    REQUIRE(events.back().target == ConfigTarget::System);
    REQUIRE(events.back().system == "config");
    REQUIRE(events.back().diffs.size() == 1U);
    REQUIRE(events.back().diffs[0] == ConfigFieldDiff{
                                          .system = "config",
                                          .field_path = "watch_poll_ms",
                                          .old_value_json = "500",
                                          .new_value_json = "250",
                                          .requires_restart = false,
                                      });
    REQUIRE(sys.settings().watch_poll_ms == 250);
  }

  // 2. Hot-update whitelisted hardware field via config/user.config.json.
  (void)tmp.write_file("config/user.config.json", R"({
    "hardware": {
      "capture_timeout_default_ms": 3200
    }
  })");

  REQUIRE(sys.poll_watched_files() >= 1U);
  REQUIRE(observer.changed.wait_for_count(2, std::chrono::milliseconds{1000}));
  {
    const auto events = observer.changed.snapshot();
    REQUIRE(events.back().system == "hardware");
    REQUIRE(events.back().diffs.size() == 1U);
    REQUIRE(events.back().diffs[0].field_path == "capture_timeout_default_ms");
    REQUIRE(events.back().diffs[0].old_value_json == "5000");
    REQUIRE(events.back().diffs[0].new_value_json == "3200");
    REQUIRE_FALSE(events.back().diffs[0].requires_restart);
  }

  // 3. Hot-update Tier-1 hardware.json hot field directly.
  (void)tmp.write_file("config/systems/hardware.json", R"({
    "system": "hardware",
    "schema_version": "0.1.0",
    "values": {
      "driver": "mock",
      "mock_profile": "5444DMSO",
      "profiles_dir": "config/profiles",
      "capture_timeout_default_ms": 5000,
      "capture_timeout_max_ms": 45000,
      "preview_target_fps": 30
    }
  })");
  REQUIRE(sys.poll_watched_files() >= 1U);
  REQUIRE(observer.changed.wait_for_count(3, std::chrono::milliseconds{1000}));
  {
    const auto events = observer.changed.snapshot();
    REQUIRE(events.back().system == "hardware");
    REQUIRE(events.back().diffs.size() == 1U);
    REQUIRE(events.back().diffs[0].field_path == "capture_timeout_max_ms");
    REQUIRE(events.back().diffs[0].old_value_json == "60000");
    REQUIRE(events.back().diffs[0].new_value_json == "45000");
  }

  // 4. Non-whitelisted user override at runtime emits ConfigRejected and keeps
  // running config untouched.
  (void)tmp.write_file("config/user.config.json", R"({
    "hardware": {
      "capture_timeout_default_ms": 3200,
      "profiles_dir": "/tmp/evil"
    }
  })");
  REQUIRE(sys.poll_watched_files() >= 1U);
  REQUIRE(observer.rejected.wait_for_count(1, std::chrono::milliseconds{1000}));
  {
    const auto rejections = observer.rejected.snapshot();
    REQUIRE(rejections.back().system == "hardware");
    REQUIRE(rejections.back().field_path == "hardware.profiles_dir");
  }

  REQUIRE(hw_path.filename() == "hardware.json");
  REQUIRE(user_path.filename() == "user.config.json");
  REQUIRE(sys.stop().has_value());
}

TEST_CASE("ConfigSystem escalates requires_restart when ui_config_path changes",
          "[config]") {
  TempDir tmp;
  const auto cfg_path =
      tmp.write_file("config/systems/config.json", kDefaultConfigSystemJson);
  (void)tmp.write_file("config/ui.json", kDefaultUiJson);

  ws::Bus bus;
  TestBusObserver observer(bus);
  ConfigSystem sys(bus);

  REQUIRE(sys.initialize(cfg_path, "{}").has_value());
  REQUIRE(sys.start().has_value());

  (void)tmp.write_file("config/systems/config.json", R"({
    "system": "config",
    "schema_version": "0.1.0",
    "values": {
      "watch_enabled": true,
      "watch_poll_ms": 500,
      "ui_config_path": "config/ui_alt.json"
    }
  })");

  REQUIRE(sys.poll_watched_files() >= 1U);
  REQUIRE(observer.restart_required.wait_for_count(
      1, std::chrono::milliseconds{1000}));

  const auto events = observer.restart_required.snapshot();
  REQUIRE(events.size() == 1U);
  REQUIRE(events[0].target == ConfigTarget::System);
  REQUIRE(events[0].system == "config");
  REQUIRE(events[0].fields ==
          std::vector<std::string>{"config.ui_config_path"});
  REQUIRE(events[0].diffs.size() == 1U);
  REQUIRE(events[0].diffs[0].requires_restart == true);
  REQUIRE(events[0].diffs[0].old_value_json == "\"config/ui.json\"");
  REQUIRE(events[0].diffs[0].new_value_json == "\"config/ui_alt.json\"");

  // Running ui_config_path must NOT be half-applied.
  REQUIRE(sys.settings().ui_config_path == "config/ui.json");
  REQUIRE(observer.changed.count() == 0U);

  REQUIRE(sys.stop().has_value());
}

TEST_CASE(
    "ConfigSystem rejects malformed JSON leaving running values untouched",
    "[config]") {
  TempDir tmp;
  const auto cfg_path =
      tmp.write_file("config/systems/config.json", kDefaultConfigSystemJson);
  (void)tmp.write_file("config/ui.json", kDefaultUiJson);

  ws::Bus bus;
  TestBusObserver observer(bus);
  ConfigSystem sys(bus);

  REQUIRE(sys.initialize(cfg_path, "{}").has_value());
  REQUIRE(sys.start().has_value());
  REQUIRE(sys.settings().watch_poll_ms == 500);
  REQUIRE(sys.ui_config_snapshot().theme == "dark");

  // Corrupt system config JSON.
  (void)tmp.write_file("config/systems/config.json", "{ broken json ");
  REQUIRE(sys.poll_watched_files() >= 1U);
  REQUIRE(observer.rejected.wait_for_count(1, std::chrono::milliseconds{1000}));
  REQUIRE(observer.rejected.snapshot().back().system == "config");
  REQUIRE(sys.settings().watch_poll_ms == 500);
  REQUIRE(sys.settings().watch_enabled == true);

  // Corrupt ui.json.
  (void)tmp.write_file("config/ui.json", "{ \"theme\": ");
  REQUIRE(sys.poll_watched_files() >= 1U);
  REQUIRE(observer.rejected.wait_for_count(2, std::chrono::milliseconds{1000}));
  REQUIRE(observer.rejected.snapshot().back().target == ConfigTarget::Ui);
  REQUIRE(observer.rejected.snapshot().back().system == "ui");
  REQUIRE(sys.ui_config_snapshot().theme == "dark");
  REQUIRE(sys.ui_config_snapshot().stream_max_fps == 60);

  REQUIRE(sys.stop().has_value());
}

TEST_CASE("ConfigSystem serves GetUiConfig and live hot-reloads config/ui.json",
          "[config]") {
  TempDir tmp;
  const auto cfg_path =
      tmp.write_file("config/systems/config.json", kDefaultConfigSystemJson);
  (void)tmp.write_file("config/ui.json", kDefaultUiJson);

  ws::Bus bus;
  TestBusObserver observer(bus);
  ConfigSystem sys(bus);

  REQUIRE(sys.initialize(cfg_path, "{}").has_value());
  REQUIRE(sys.start().has_value());

  // Query initial snapshot via bus GetUiConfig request.
  const auto initial_snap = bus.send_request<UiConfigSnapshot>(
      GetUiConfig{}, {}, std::chrono::milliseconds{1000});
  REQUIRE(initial_snap.has_value());
  REQUIRE(initial_snap->theme == "dark");
  REQUIRE(initial_snap->default_view_mode == "full");
  REQUIRE(initial_snap->activity_log_limit == 1000);
  REQUIRE(initial_snap->stream_max_fps == 60);
  REQUIRE(initial_snap->ruler_units == "auto");
  REQUIRE(initial_snap->activity_log_collapsed == false);
  REQUIRE_FALSE(initial_snap->degraded);
  REQUIRE(initial_snap->revision == 1U);
  const auto parsed_raw = nlohmann::json::parse(initial_snap->raw_json);
  REQUIRE(parsed_raw.at("theme") == "dark");

  // Edit config/ui.json and reload via ReloadConfig command.
  (void)tmp.write_file("config/ui.json", R"({
    "schema_version": "0.1.0",
    "theme": "light",
    "default_view_mode": "agent",
    "activity_log_limit": 2500,
    "stream_max_fps": 30,
    "ruler_units": "us",
    "activity_log_collapsed": true,
    "user_preference_whitelist": ["theme", "ruler_units"]
  })");

  const auto cmd_res = bus.send_command(
      ReloadConfig{.target_system = "ui", .reason = "unit_test"});
  REQUIRE(cmd_res.has_value());

  REQUIRE(
      observer.ui_updated.wait_for_count(1, std::chrono::milliseconds{1000}));
  REQUIRE(observer.changed.wait_for_count(1, std::chrono::milliseconds{1000}));

  const auto updates = observer.ui_updated.snapshot();
  REQUIRE(updates[0].snapshot.theme == "light");
  REQUIRE(updates[0].snapshot.default_view_mode == "agent");
  REQUIRE(updates[0].snapshot.activity_log_limit == 2500);
  REQUIRE(updates[0].snapshot.stream_max_fps == 30);
  REQUIRE(updates[0].snapshot.ruler_units == "us");
  REQUIRE(updates[0].snapshot.activity_log_collapsed == true);
  REQUIRE(updates[0].snapshot.revision == 2U);
  REQUIRE(updates[0].diffs.size() == 7U);

  const auto changed_ev = observer.changed.snapshot().back();
  REQUIRE(changed_ev.target == ConfigTarget::Ui);
  REQUIRE(changed_ev.system == "ui");
  REQUIRE(changed_ev.diffs.size() == 7U);

  // Subsequent GetUiConfig reflects updated snapshot.
  const auto updated_snap = bus.send_request<UiConfigSnapshot>(
      GetUiConfig{}, {}, std::chrono::milliseconds{1000});
  REQUIRE(updated_snap.has_value());
  REQUIRE(updated_snap->theme == "light");
  REQUIRE(updated_snap->revision == 2U);

  // Unknown Tier-1 key marks UI snapshot degraded while keeping valid defaults.
  (void)tmp.write_file("config/ui.json", R"({
    "schema_version": "0.1.0",
    "theme": "dark",
    "future_unknown_flag": true
  })");
  REQUIRE(sys.poll_watched_files() >= 1U);
  REQUIRE(
      observer.ui_updated.wait_for_count(2, std::chrono::milliseconds{1000}));
  const auto degraded_snap = bus.send_request<UiConfigSnapshot>(
      GetUiConfig{}, {}, std::chrono::milliseconds{1000});
  REQUIRE(degraded_snap.has_value());
  REQUIRE(degraded_snap->degraded == true);
  REQUIRE(degraded_snap->unknown_keys ==
          std::vector<std::string>{"future_unknown_flag"});
  REQUIRE(degraded_snap->theme == "dark");

  REQUIRE(sys.stop().has_value());
}

TEST_CASE("ConfigSystem concurrent watcher, ReloadConfig, GetUiConfig and stop",
          "[config][tsan]") {
  TempDir tmp;
  const auto cfg_path = tmp.write_file("config/systems/config.json", R"({
    "system": "config",
    "schema_version": "0.1.0",
    "values": {
      "watch_enabled": true,
      "watch_poll_ms": 50,
      "ui_config_path": "config/ui.json"
    }
  })");
  (void)tmp.write_file("config/ui.json", kDefaultUiJson);

  ws::Bus bus;
  TestBusObserver observer(bus);
  ConfigSystem sys(bus);

  REQUIRE(sys.initialize(cfg_path, "{}").has_value());
  REQUIRE(sys.start().has_value());

  std::atomic<bool> done{false};

  std::thread reader([&]() {
    while (!done.load(std::memory_order_acquire)) {
      const auto snap = bus.send_request<UiConfigSnapshot>(
          GetUiConfig{}, {}, std::chrono::milliseconds{500});
      if (snap.has_value()) {
        REQUIRE((snap->theme == "dark" || snap->theme == "light"));
      }
      const auto settings = sys.settings();
      REQUIRE(settings.watch_poll_ms >= 50);
    }
  });

  std::thread reloader([&]() {
    for (int i = 0; i < 8; ++i) {
      const std::string theme = (i % 2 == 0) ? "light" : "dark";
      (void)tmp.write_file(
          "config/ui.json",
          std::string(R"({"schema_version":"0.1.0","theme":")") + theme +
              R"(","default_view_mode":"full","activity_log_limit":1000,)"
              R"("stream_max_fps":60,"ruler_units":"auto",)"
              R"("activity_log_collapsed":false})");
      sys.trigger_watch_poll();
      const auto send_res = bus.send_command(
          ReloadConfig{.target_system = "ui", .reason = "tsan_test"});
      if (!send_res.has_value()) {
        (void)send_res.error().code;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds{5});
    }
  });

  reloader.join();
  done.store(true, std::memory_order_release);
  reader.join();

  REQUIRE(
      observer.ui_updated.wait_for_count(1, std::chrono::milliseconds{1000}));
  REQUIRE(sys.stop().has_value());
  REQUIRE(sys.health().state == Health::Stopped);
}
