#include <plugin_registry.h>
#include <systems/acquisition/acquisition_system.h>
#include <systems/acquisition/acquisition_types.h>
#include <systems/analysis/analysis_system.h>
#include <systems/analysis/analysis_types.h>
#include <systems/config/config_system.h>
#include <systems/config/config_types.h>
#include <systems/hardware/hardware_system.h>
#include <systems/hardware/hardware_types.h>
#include <unistd.h>
#include <user_types.h>
#include <ws/bus/bus.h>

#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace {

using ws::systems::Health;
using ws::systems::acquisition::AcquisitionErrorCode;
using ws::systems::acquisition::AcquisitionLimits;
using ws::systems::acquisition::AcquisitionResult;
using ws::systems::acquisition::AcquisitionSystem;
using ws::systems::acquisition::AcquisitionSystemOptions;
using ws::systems::acquisition::CapturePersisted;
using ws::systems::acquisition::CaptureSummary;
using ws::systems::acquisition::GetAcquisitionLimits;
using ws::systems::acquisition::GetCaptureMetadata;
using ws::systems::acquisition::request_capture_sync;
using ws::systems::acquisition::RequestCapture;
using ws::systems::analysis::AnalysisCompleted;
using ws::systems::analysis::AnalysisErrorCode;
using ws::systems::analysis::AnalysisSystem;
using ws::systems::analysis::AnalysisSystemOptions;
using ws::systems::analysis::AnalyzeRequest;
using ws::systems::analysis::ListPlugins;
using ws::systems::analysis::PluginKind;
using ws::systems::analysis::run_analysis_sync;
using ws::systems::analysis::RunAnalysis;
using ws::systems::config::ConfigChanged;
using ws::systems::config::ConfigSystem;
using ws::systems::hardware::HardwareSystem;
using ws::systems::hardware::HardwareSystemOptions;

class TempWorkspace {
 public:
  TempWorkspace() {
    std::string tmpl = (std::filesystem::temp_directory_path() /
                        "scope_lab_stage13_int_XXXXXX")
                           .string();
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    char* created = ::mkdtemp(buf.data());
    REQUIRE(created != nullptr);
    root_ = std::filesystem::path(created);
    std::filesystem::copy("config", root_ / "config",
                          std::filesystem::copy_options::recursive);
  }

  ~TempWorkspace() {
    std::error_code ec;
    std::filesystem::remove_all(root_, ec);
  }

  TempWorkspace(const TempWorkspace&) = delete;
  TempWorkspace& operator=(const TempWorkspace&) = delete;

  [[nodiscard]] const std::filesystem::path& root() const noexcept {
    return root_;
  }

 private:
  std::filesystem::path root_;
};

template <typename EventT>
class EventCollector {
 public:
  void push(const EventT& ev) {
    {
      std::scoped_lock lk(mutex_);
      events_.push_back(ev);
    }
    cv_.notify_all();
  }

  [[nodiscard]] bool wait_for_count(std::size_t min_count,
                                    std::chrono::milliseconds timeout) {
    std::unique_lock lk(mutex_);
    return cv_.wait_for(lk, timeout,
                        [&]() { return events_.size() >= min_count; });
  }

  [[nodiscard]] std::vector<EventT> snapshot() const {
    std::scoped_lock lk(mutex_);
    return events_;
  }

 private:
  mutable std::mutex mutex_;
  std::condition_variable cv_;
  std::vector<EventT> events_;
};

[[nodiscard]] nlohmann::json read_json_file(const std::filesystem::path& path) {
  std::ifstream in(path);
  REQUIRE(in.is_open());
  return nlohmann::json::parse(in);
}

void write_json_file(const std::filesystem::path& path,
                     const nlohmann::json& doc) {
  std::ofstream out(path, std::ios::out | std::ios::binary | std::ios::trunc);
  REQUIRE(out.is_open());
  out << doc.dump(2) << '\n';
  out.flush();
  REQUIRE(out.good());
}

}  // namespace

TEST_CASE(
    "Stage 1.3 Phase 1 pipeline: Config + Hardware + Acquisition + Analysis "
    "over RAM, evicted mmap, and hot-reload",
    "[integration][stage_1_3]") {
  TempWorkspace workspace;

  const auto acq_cfg_path =
      workspace.root() / "config/systems/acquisition.json";
  const auto analysis_cfg_path =
      workspace.root() / "config/systems/analysis.json";
  const auto data_dir = workspace.root() / "var/captures";
  {
    nlohmann::json acq_doc = read_json_file(acq_cfg_path);
    acq_doc["values"]["max_samples_per_capture"] = 65536;
    acq_doc["values"]["capture_ring_slabs"] = 2;
    acq_doc["values"]["data_dir"] = data_dir.string();
    acq_doc["values"]["persist_captures"] = true;
    acq_doc["values"]["default_envelope_bins"] = 128;
    write_json_file(acq_cfg_path, acq_doc);
  }

  ws::Bus bus;

  auto obs_ep_res = bus.create_endpoint(ws::EndpointConfig{
      .name = "stage_1_3_observer",
      .queue_capacity = 128,
      .overflow_policy = ws::OverflowPolicy::DropOldest,
  });
  REQUIRE(obs_ep_res.has_value());
  auto obs_ep = std::move(*obs_ep_res);

  EventCollector<ConfigChanged> cfg_changed;
  EventCollector<CapturePersisted> cap_persisted;
  EventCollector<AnalysisCompleted> analysis_completed;

  auto h_cfg = bus.subscribe<ConfigChanged>(
      obs_ep, [&](const ConfigChanged& ev) { cfg_changed.push(ev); });
  auto h_pers = bus.subscribe<CapturePersisted>(
      obs_ep, [&](const CapturePersisted& ev) { cap_persisted.push(ev); });
  auto h_done = bus.subscribe<AnalysisCompleted>(
      obs_ep,
      [&](const AnalysisCompleted& ev) { analysis_completed.push(ev); });
  REQUIRE(h_cfg.has_value());
  REQUIRE(h_pers.has_value());
  REQUIRE(h_done.has_value());
  REQUIRE(obs_ep->start_worker().has_value());

  // 1. Initialize & start all four Phase 1 systems in startup order.
  ConfigSystem config_sys(bus);
  auto manifest =
      config_sys.load_app_config(workspace.root() / "config/app.config.json");
  REQUIRE(manifest.has_value());
  REQUIRE(manifest->systems.contains("config"));
  REQUIRE(manifest->systems.contains("hardware"));
  REQUIRE(manifest->systems.contains("acquisition"));
  REQUIRE(manifest->systems.contains("analysis"));

  REQUIRE(config_sys
              .initialize(manifest->systems.at("config").config_path,
                          config_sys.extract_system_overrides("config"))
              .has_value());
  REQUIRE(config_sys.start().has_value());

  HardwareSystem hardware_sys(bus);
  REQUIRE(hardware_sys
              .initialize(manifest->systems.at("hardware").config_path,
                          config_sys.extract_system_overrides("hardware"))
              .has_value());
  REQUIRE(hardware_sys.start().has_value());

  AcquisitionSystem acq_sys(bus);
  REQUIRE(acq_sys
              .initialize(manifest->systems.at("acquisition").config_path,
                          config_sys.extract_system_overrides("acquisition"))
              .has_value());
  REQUIRE(acq_sys.start().has_value());

  AnalysisSystem analysis_sys(bus);
  REQUIRE(analysis_sys
              .initialize(manifest->systems.at("analysis").config_path,
                          config_sys.extract_system_overrides("analysis"))
              .has_value());
  REQUIRE(analysis_sys.start().has_value());

  REQUIRE(config_sys.health().state == Health::Healthy);
  REQUIRE(hardware_sys.health().state == Health::Healthy);
  REQUIRE(acq_sys.health().state == Health::Healthy);
  REQUIRE(analysis_sys.health().state == Health::Healthy);

  // 2. Capture live mixed-signal data (Ch A, Ch B, PORT0, PORT1) via
  //    MockDriver + AcquisitionSystem.
  const std::string mixed_override = R"({
    "num_samples": 4096,
    "sample_rate_hz": 10000000.0,
    "channels": [
      {"channel": "A", "enabled": true, "coupling": "DC", "range_mv": 2000, "offset_v": 0.0, "probe_attenuation": 1},
      {"channel": "B", "enabled": true, "coupling": "DC", "range_mv": 2000, "offset_v": 0.0, "probe_attenuation": 1},
      {"channel": "C", "enabled": false, "coupling": "DC", "range_mv": 2000, "offset_v": 0.0, "probe_attenuation": 1},
      {"channel": "D", "enabled": false, "coupling": "DC", "range_mv": 2000, "offset_v": 0.0, "probe_attenuation": 1}
    ],
    "digital_ports": [
      {"port": "PORT0", "enabled": true, "threshold_v": 1.5},
      {"port": "PORT1", "enabled": true, "threshold_v": 1.5}
    ]
  })";

  auto first_cap =
      request_capture_sync(bus,
                           RequestCapture{
                               .config_override_json = mixed_override,
                               .request_id = std::string("stage13-cap-0"),
                               .persist = true,
                           },
                           std::chrono::milliseconds{5000});
  REQUIRE(first_cap.has_value());
  const std::string first_id = first_cap->capture_id;
  REQUIRE(first_cap->metadata.num_samples == 4096U);
  REQUIRE(first_cap->analog_stats.size() == 2U);
  REQUIRE(first_cap->digital_summary.size() == 2U);

#if SCOPED_PLUGIN_ENABLED_BASIC_VOLTAGE && \
    SCOPED_PLUGIN_ENABLED_TIMING_EDGES && SCOPED_PLUGIN_ENABLED_GPIO_EVENTS
  // 3. Execute all 3 Tier-1 plugins over RAM-resident capture.
  auto ram_bv = run_analysis_sync(
      bus, RunAnalysis{.request = AnalyzeRequest{
                           .capture_id = first_id,
                           .plugin = "basic_voltage",
                           .params_json = R"({"channel":"A"})",
                       }});
  REQUIRE(ram_bv.has_value());
  REQUIRE(ram_bv->kind == PluginKind::Measurement);
  const auto bv_json = nlohmann::json::parse(ram_bv->measurements_json);
  REQUIRE(bv_json.at("sample_count") == 4096);
  REQUIRE(bv_json.at("v_pp").get<double>() > 0.0);

  auto ram_te = run_analysis_sync(
      bus, RunAnalysis{
               .request = AnalyzeRequest{
                   .capture_id = first_id,
                   .plugin = "timing_edges",
                   .params_json = R"({"channel":"A","reference_channel":"B"})",
               }});
  REQUIRE(ram_te.has_value());
  const auto te_json = nlohmann::json::parse(ram_te->measurements_json);
  REQUIRE(te_json.at("sample_count") == 4096);
  REQUIRE(te_json.at("rising_edges").get<std::uint64_t>() >= 1U);

  auto ram_gpio = run_analysis_sync(
      bus, RunAnalysis{.request = AnalyzeRequest{
                           .capture_id = first_id,
                           .plugin = "gpio_events",
                           .params_json = R"({"pins":[0,1,8]})",
                       }});
  REQUIRE(ram_gpio.has_value());
  const auto gpio_json = nlohmann::json::parse(ram_gpio->measurements_json);
  REQUIRE(gpio_json.at("source") == "digital");
  REQUIRE(gpio_json.at("channels").size() == 3U);

  REQUIRE(
      analysis_completed.wait_for_count(3U, std::chrono::milliseconds{2000}));

  // 4. Evict first capture from RAM via additional persisted captures and
  //    verify identical analysis results over cold mmap-reloaded capture.
  const std::uint32_t total_captures =
      acq_sys.settings().capture_ring_slabs + 2U;
  for (std::uint32_t i = 1; i < total_captures; ++i) {
    auto cap = request_capture_sync(
        bus,
        RequestCapture{
            .request_id = "stage13-cap-" + std::to_string(i),
            .persist = true,
        },
        std::chrono::milliseconds{5000});
    REQUIRE(cap.has_value());
  }
  REQUIRE(acq_sys.flush_persistence());
  REQUIRE(cap_persisted.wait_for_count(total_captures,
                                       std::chrono::milliseconds{3000}));

  auto meta_after = bus.send_request<AcquisitionResult<CaptureSummary>>(
      GetCaptureMetadata{.capture_id = first_id}, {},
      std::chrono::milliseconds{2000});
  REQUIRE(meta_after.has_value());
  REQUIRE(meta_after->has_value());
  REQUIRE_FALSE((*meta_after)->in_ram);
  REQUIRE((*meta_after)->persisted);

  auto cold_bv = run_analysis_sync(
      bus, RunAnalysis{.request = AnalyzeRequest{
                           .capture_id = first_id,
                           .plugin = "basic_voltage",
                           .params_json = R"({"channel":"A"})",
                       }});
  REQUIRE(cold_bv.has_value());
  REQUIRE(cold_bv->measurements_json == ram_bv->measurements_json);

  auto cold_te = run_analysis_sync(
      bus, RunAnalysis{
               .request = AnalyzeRequest{
                   .capture_id = first_id,
                   .plugin = "timing_edges",
                   .params_json = R"({"channel":"A","reference_channel":"B"})",
               }});
  REQUIRE(cold_te.has_value());
  REQUIRE(cold_te->measurements_json == ram_te->measurements_json);

  auto cold_gpio = run_analysis_sync(
      bus, RunAnalysis{.request = AnalyzeRequest{
                           .capture_id = first_id,
                           .plugin = "gpio_events",
                           .params_json = R"({"pins":[0,1,8]})",
                       }});
  REQUIRE(cold_gpio.has_value());
  REQUIRE(cold_gpio->measurements_json == ram_gpio->measurements_json);

  // 5. Hot-reload config/systems/analysis.json removing "gpio_events" ->
  //    PluginDisabled; restore "gpio_events" -> succeeds again.
  {
    nlohmann::json an_doc = read_json_file(analysis_cfg_path);
    an_doc["values"]["enabled_plugins"] =
        nlohmann::json::array({"basic_voltage", "timing_edges"});
    write_json_file(analysis_cfg_path, an_doc);
  }
  REQUIRE(config_sys.poll_watched_files() >= 1U);
  REQUIRE(cfg_changed.wait_for_count(1U, std::chrono::milliseconds{2000}));
  REQUIRE(bus.send_request<ListPlugins::Response>(
                 ListPlugins{}, {}, std::chrono::milliseconds{2000})
              .has_value());

  auto dis_gpio =
      run_analysis_sync(bus, RunAnalysis{.request = AnalyzeRequest{
                                             .capture_id = first_id,
                                             .plugin = "gpio_events",
                                             .params_json = R"({"pins":[0]})",
                                         }});
  REQUIRE_FALSE(dis_gpio.has_value());
  REQUIRE(dis_gpio.error().error.code == AnalysisErrorCode::PluginDisabled);

  // basic_voltage still works while gpio_events is disabled
  auto still_bv = run_analysis_sync(
      bus, RunAnalysis{.request = AnalyzeRequest{
                           .capture_id = first_id,
                           .plugin = "basic_voltage",
                           .params_json = R"({"channel":"A"})",
                       }});
  REQUIRE(still_bv.has_value());

  // Restore gpio_events in config/systems/analysis.json
  {
    nlohmann::json an_doc = read_json_file(analysis_cfg_path);
    an_doc["values"]["enabled_plugins"] =
        nlohmann::json::array({"basic_voltage", "timing_edges", "gpio_events"});
    write_json_file(analysis_cfg_path, an_doc);
  }
  REQUIRE(config_sys.poll_watched_files() >= 1U);
  REQUIRE(cfg_changed.wait_for_count(2U, std::chrono::milliseconds{2000}));
  REQUIRE(bus.send_request<ListPlugins::Response>(
                 ListPlugins{}, {}, std::chrono::milliseconds{2000})
              .has_value());

  auto restored_gpio = run_analysis_sync(
      bus, RunAnalysis{.request = AnalyzeRequest{
                           .capture_id = first_id,
                           .plugin = "gpio_events",
                           .params_json = R"({"pins":[0,1,8]})",
                       }});
  REQUIRE(restored_gpio.has_value());
  REQUIRE(restored_gpio->measurements_json == ram_gpio->measurements_json);
#else
  // Minimal preset (SCOPED_ENABLE_PLUGINS=OFF): verify 0 compiled plugins &
  // PluginNotFound over full 4-system pipeline.
  auto listed = bus.send_request<ListPlugins::Response>(
      ListPlugins{}, {}, std::chrono::milliseconds{2000});
  REQUIRE(listed.has_value());
  REQUIRE(listed->empty());

  auto not_found =
      run_analysis_sync(bus, RunAnalysis{.request = AnalyzeRequest{
                                             .capture_id = first_id,
                                             .plugin = "basic_voltage",
                                         }});
  REQUIRE_FALSE(not_found.has_value());
  REQUIRE(not_found.error().error.code == AnalysisErrorCode::PluginNotFound);
#endif

  // 6. Clean reverse-order teardown: Analysis -> Acquisition -> Hardware ->
  //    Config.
  REQUIRE(analysis_sys.stop().has_value());
  REQUIRE(acq_sys.stop().has_value());
  REQUIRE(hardware_sys.stop().has_value());
  REQUIRE(config_sys.stop().has_value());

  REQUIRE(analysis_sys.health().state == Health::Stopped);
  REQUIRE(acq_sys.health().state == Health::Stopped);
  REQUIRE(hardware_sys.health().state == Health::Stopped);
  REQUIRE(config_sys.health().state == Health::Stopped);

  h_cfg->unsubscribe();
  h_pers->unsubscribe();
  h_done->unsubscribe();
  REQUIRE(obs_ep->stop_and_drain().has_value());
  REQUIRE(bus.stop_and_drain().has_value());
}

TEST_CASE(
    "Stage 1.3 Phase 1 CI profile: config/ci.config.json 4-system startup and "
    "GetAcquisitionLimits",
    "[integration][stage_1_3][ci_config]") {
  TempWorkspace workspace;

  ws::Bus bus;

  // 1. Load temp copy of config/ci.config.json through ConfigSystem.
  ConfigSystem config_sys(bus);
  auto manifest =
      config_sys.load_app_config(workspace.root() / "config/ci.config.json");
  REQUIRE(manifest.has_value());
  REQUIRE(manifest->systems.contains("config"));
  REQUIRE(manifest->systems.contains("hardware"));
  REQUIRE(manifest->systems.contains("acquisition"));
  REQUIRE(manifest->systems.contains("analysis"));

  REQUIRE(config_sys
              .initialize(manifest->systems.at("config").config_path,
                          config_sys.extract_system_overrides("config"))
              .has_value());
  REQUIRE(config_sys.start().has_value());

  // 2. Wire Tier-1 overrides via *SystemOptions::tier1_overrides_json and
  //    Tier-2 overrides via initialize().
  HardwareSystemOptions hw_opts;
  hw_opts.tier1_overrides_json = config_sys.extract_tier1_overrides("hardware");
  HardwareSystem hardware_sys(bus, std::move(hw_opts));
  REQUIRE(hardware_sys
              .initialize(manifest->systems.at("hardware").config_path,
                          config_sys.extract_system_overrides("hardware"))
              .has_value());
  REQUIRE(hardware_sys.start().has_value());

  AcquisitionSystemOptions acq_opts;
  acq_opts.tier1_overrides_json =
      config_sys.extract_tier1_overrides("acquisition");
  AcquisitionSystem acq_sys(bus, std::move(acq_opts));
  REQUIRE(acq_sys
              .initialize(manifest->systems.at("acquisition").config_path,
                          config_sys.extract_system_overrides("acquisition"))
              .has_value());
  REQUIRE(acq_sys.start().has_value());

  AnalysisSystemOptions an_opts;
  an_opts.tier1_overrides_json = config_sys.extract_tier1_overrides("analysis");
  AnalysisSystem analysis_sys(bus, std::move(an_opts));
  REQUIRE(analysis_sys
              .initialize(manifest->systems.at("analysis").config_path,
                          config_sys.extract_system_overrides("analysis"))
              .has_value());
  REQUIRE(analysis_sys.start().has_value());

  REQUIRE(config_sys.health().state == Health::Healthy);
  REQUIRE(hardware_sys.health().state == Health::Healthy);
  REQUIRE(acq_sys.health().state == Health::Healthy);
  REQUIRE(analysis_sys.health().state == Health::Healthy);

  // 3. Verify exact CI scaled ceilings across HardwareSystem and
  //    AcquisitionSystem (both direct settings and GetAcquisitionLimits bus
  //    query).
  const auto hw_settings = hardware_sys.settings();
  REQUIRE(hw_settings.mock_profile == "5444DMSO");
  REQUIRE(hw_settings.capture_timeout_default_ms == 2000U);
  REQUIRE(hw_settings.capture_timeout_max_ms == 10000U);
  REQUIRE(hw_settings.manual_lock_idle_timeout_s == 5U);
  REQUIRE(hw_settings.ws_disconnect_grace_s == 2U);

  const auto acq_settings = acq_sys.settings();
  REQUIRE(acq_settings.max_samples_per_capture == 262144U);
  REQUIRE(acq_settings.preview_slab_count == 2U);
  REQUIRE(acq_settings.capture_ring_slabs == 4U);

  auto limits_res = bus.send_request<GetAcquisitionLimits::Response>(
      GetAcquisitionLimits{}, {}, std::chrono::milliseconds{2000});
  REQUIRE(limits_res.has_value());
  REQUIRE(limits_res->max_samples_per_capture == 262144U);
  REQUIRE(limits_res->preview_slab_count == 2U);
  REQUIRE(limits_res->capture_ring_slabs == 4U);
  REQUIRE(limits_res->default_envelope_bins == 1200U);
  REQUIRE(limits_res->persist_captures);

  // 4. Confirm the 262144 ceiling is actively enforced by RequestCapture, while
  //    a normal capture + analysis runs cleanly under the CI profile.
  auto too_big = request_capture_sync(
      bus, RequestCapture{.num_samples = 262145U, .persist = false},
      std::chrono::milliseconds{5000});
  REQUIRE_FALSE(too_big.has_value());
  REQUIRE(too_big.error().error.code ==
          AcquisitionErrorCode::SampleLimitExceeded);

  auto cap = request_capture_sync(
      bus, RequestCapture{.num_samples = 4096U, .persist = true},
      std::chrono::milliseconds{5000});
  REQUIRE(cap.has_value());
  REQUIRE(acq_sys.flush_persistence());

#if SCOPED_PLUGIN_ENABLED_BASIC_VOLTAGE
  auto bv = run_analysis_sync(
      bus, RunAnalysis{.request = AnalyzeRequest{
                           .capture_id = cap->capture_id,
                           .plugin = "basic_voltage",
                           .params_json = R"({"channel":"A"})",
                       }});
  REQUIRE(bv.has_value());
#endif

  // 5. Reverse-order teardown.
  REQUIRE(analysis_sys.stop().has_value());
  REQUIRE(acq_sys.stop().has_value());
  REQUIRE(hardware_sys.stop().has_value());
  REQUIRE(config_sys.stop().has_value());
  REQUIRE(bus.stop_and_drain().has_value());
}
