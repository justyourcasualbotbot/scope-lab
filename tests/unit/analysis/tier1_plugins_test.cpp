#include <plugin_registry.h>
#include <systems/acquisition/acquisition_types.h>
#include <systems/analysis/analysis_system.h>
#include <systems/analysis/analysis_types.h>
#include <systems/analysis/plugin_interfaces.h>
#include <systems/config/config_types.h>
#include <ws/bus/bus.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "details/systems/acquisition/capture_store.h"
#include "details/systems/analysis/plugin_registry.h"
#include "details/systems/analysis/used_channels.h"

namespace {

using ws::systems::acquisition::AcquisitionErrorCode;
using ws::systems::acquisition::CaptureViewRef;
using ws::systems::acquisition::ChannelScale;
using ws::systems::acquisition::GetCaptureView;
using ws::systems::acquisition::kAnalogChannelCount;
using ws::systems::acquisition::kChannelA;
using ws::systems::acquisition::kDigitalPort0;
using ws::systems::acquisition::kDigitalPortCount;
using ws::systems::acquisition::kSlabAlignmentBytes;
using ws::systems::acquisition::SampleMetadata;
using ws::systems::acquisition::detail::CaptureStore;
using ws::systems::acquisition::detail::CaptureStoreConfig;
using ws::systems::analysis::AnalysisErrorCode;
using ws::systems::analysis::AnalysisSystem;
using ws::systems::analysis::AnalyzeRequest;
using ws::systems::analysis::ListPlugins;
using ws::systems::analysis::PluginDescriptor;
using ws::systems::analysis::PluginExecutionContext;
using ws::systems::analysis::PluginKind;
using ws::systems::analysis::run_analysis_sync;
using ws::systems::analysis::RunAnalysis;
using ws::systems::config::ConfigChanged;
using ws::systems::config::ConfigFieldDiff;
using ws::systems::config::ConfigTarget;

[[nodiscard]] CaptureViewRef load_golden_fixture(std::string_view capture_id) {
  CaptureStore store(CaptureStoreConfig{
      .data_dir = "tests/fixtures",
      .max_ram_entries = 4,
      .persist_captures = false,
      .scan_existing_on_start = true,
  });

  auto meta_res = store.get_metadata(capture_id);
  REQUIRE(meta_res.has_value());
  REQUIRE(meta_res->persisted);
  REQUIRE(!meta_res->in_ram);

  auto view_res = store.get_capture_view(capture_id);
  REQUIRE(view_res.has_value());
  REQUIRE(view_res->valid());
  REQUIRE(!view_res->is_in_ram());

  for (const auto& scale : view_res->metadata().analog_scales) {
    const auto span = view_res->analog_span(scale.channel);
    REQUIRE(span.size() == view_res->metadata().num_samples);
    REQUIRE(reinterpret_cast<std::uintptr_t>(span.data()) %
                kSlabAlignmentBytes ==
            0U);
  }
  for (const auto port : view_res->metadata().enabled_digital_ports) {
    const auto span = view_res->digital_span(port);
    REQUIRE(span.size() == view_res->metadata().num_samples);
    REQUIRE(reinterpret_cast<std::uintptr_t>(span.data()) %
                kSlabAlignmentBytes ==
            0U);
  }
  return std::move(*view_res);
}

#if SCOPED_PLUGIN_ENABLED_BASIC_VOLTAGE || SCOPED_PLUGIN_ENABLED_TIMING_EDGES
struct SyntheticBacking {
  std::array<std::vector<std::int16_t>, kAnalogChannelCount> analog;
  std::array<std::vector<std::int16_t>, kDigitalPortCount> digital;
};

[[nodiscard]] CaptureViewRef make_single_ch_view(
    const std::string& capture_id, std::vector<std::int16_t> samples_a,
    double volts_per_count, double sample_interval_ns) {
  auto backing = std::make_shared<SyntheticBacking>();
  backing->analog[kChannelA] = std::move(samples_a);
  const std::size_t n = backing->analog[kChannelA].size();

  SampleMetadata meta;
  meta.capture_id = capture_id;
  meta.captured_at_ns = 1'000'000ULL;
  meta.sample_interval_ns = sample_interval_ns;
  meta.sample_rate_hz = 1.0e9 / sample_interval_ns;
  meta.num_samples = n;
  meta.trigger_index = 0;
  meta.t_start_ns = 0;
  meta.t_end_ns = (n > 1U)
                      ? static_cast<std::int64_t>(std::llround(
                            static_cast<double>(n - 1U) * sample_interval_ns))
                      : 0;
  meta.resolution_bits = 12;
  meta.trigger_fired = true;
  meta.analog_scales.push_back(ChannelScale{
      .channel = kChannelA,
      .volts_per_count = volts_per_count,
      .offset_volts = 0.0,
      .range_mv = 5000,
      .probe_attenuation = 1,
  });

  std::array<std::span<const std::int16_t>, kAnalogChannelCount> analog_spans{};
  analog_spans[kChannelA] = backing->analog[kChannelA];
  std::array<std::span<const std::int16_t>, kDigitalPortCount> digital_spans{};

  return CaptureViewRef::from_backing(std::move(backing), std::move(meta),
                                      analog_spans, digital_spans);
}
#endif

class FixtureAcquisitionResponder final {
 public:
  explicit FixtureAcquisitionResponder(ws::Bus& bus) : bus_(bus) {}

  ~FixtureAcquisitionResponder() { stop(); }

  void add_capture(const std::string& id, CaptureViewRef view) {
    std::scoped_lock lk(mutex_);
    views_.insert_or_assign(id, std::move(view));
  }

  void start() {
    auto ep = bus_.create_endpoint(ws::EndpointConfig{
        .name = "fixture_acq.control",
        .queue_capacity = 64,
        .overflow_policy = ws::OverflowPolicy::Reject,
    });
    REQUIRE(ep.has_value());
    endpoint_ = std::move(*ep);

    auto handle = bus_.register_request_handler<GetCaptureView>(
        endpoint_,
        [this](const GetCaptureView& req) -> GetCaptureView::Response {
          std::scoped_lock lk(mutex_);
          const auto it = views_.find(req.capture_id);
          if (it == views_.end()) {
            return std::unexpected(ws::make_error(
                AcquisitionErrorCode::CaptureNotFound, "Capture not found",
                std::string("acquisition")));
          }
          return it->second;
        });
    REQUIRE(handle.has_value());
    handle_ = std::move(*handle);
    REQUIRE(endpoint_->start_worker().has_value());
  }

  void stop() {
    handle_.unsubscribe();
    if (endpoint_) {
      const auto res = endpoint_->stop_and_drain();
      if (!res.has_value()) {
        (void)res.error().code;
      }
      endpoint_.reset();
    }
  }

 private:
  ws::Bus& bus_;
  std::shared_ptr<ws::Endpoint> endpoint_;
  ws::RegistrationHandle handle_;
  mutable std::mutex mutex_;
  std::unordered_map<std::string, CaptureViewRef> views_;
};

#if SCOPED_PLUGIN_ENABLED_BASIC_VOLTAGE || \
    SCOPED_PLUGIN_ENABLED_TIMING_EDGES || SCOPED_PLUGIN_ENABLED_GPIO_EVENTS
[[nodiscard]] std::shared_ptr<const ws::systems::analysis::IAnalysisPlugin>
resolve_builtin_plugin(std::string_view plugin_id) {
  ws::systems::analysis::detail::PluginRegistry reg;
  ws::systems::analysis::detail::register_builtin_plugins(reg);
  reg.set_enabled_plugins({std::string(plugin_id)});
  auto plugin_res = reg.resolve_for_execution(plugin_id);
  REQUIRE(plugin_res.has_value());
  return *plugin_res;
}

struct BusFixtureHarness {
  ws::Bus bus;
  FixtureAcquisitionResponder responder;
  AnalysisSystem analysis;

  BusFixtureHarness() : responder(bus), analysis(bus) {
    responder.add_capture("analog_sine_clipped",
                          load_golden_fixture("analog_sine_clipped"));
    responder.add_capture("pwm_dual_ch", load_golden_fixture("pwm_dual_ch"));
    responder.add_capture("gpio_burst", load_golden_fixture("gpio_burst"));
    responder.start();
    REQUIRE(
        analysis.initialize("config/systems/analysis.json", "{}").has_value());
    REQUIRE(analysis.start().has_value());
  }

  ~BusFixtureHarness() {
    const auto stop_res = analysis.stop();
    if (!stop_res.has_value()) {
      (void)stop_res.error().code;
    }
    responder.stop();
    const auto bus_res = bus.stop_and_drain();
    if (!bus_res.has_value()) {
      (void)bus_res.error().code;
    }
  }
};
#endif

}  // namespace

TEST_CASE("Committed golden fixtures load cleanly via CaptureStore mmap",
          "[analysis][plugins][fixtures]") {
  const auto sine_view = load_golden_fixture("analog_sine_clipped");
  REQUIRE(sine_view.metadata().num_samples == 4000U);
  REQUIRE(sine_view.metadata().analog_scales.size() == 2U);
  REQUIRE(sine_view.metadata().enabled_digital_ports.empty());

  const auto pwm_view = load_golden_fixture("pwm_dual_ch");
  REQUIRE(pwm_view.metadata().num_samples == 4096U);
  REQUIRE(pwm_view.metadata().analog_scales.size() == 2U);

  const auto gpio_view = load_golden_fixture("gpio_burst");
  REQUIRE(gpio_view.metadata().num_samples == 2048U);
  REQUIRE(gpio_view.metadata().analog_scales.size() == 1U);
  REQUIRE(gpio_view.metadata().enabled_digital_ports.size() == 2U);
}

#if SCOPED_PLUGIN_ENABLED_BASIC_VOLTAGE
TEST_CASE(
    "basic_voltage matches golden analog_sine_clipped fixture and handles "
    "edge cases",
    "[analysis][plugins][basic_voltage]") {
  BusFixtureHarness h;

  // Ch A: clean 1.0 Vpk 1 kHz sine (4 full cycles)
  auto res_a = run_analysis_sync(
      h.bus, RunAnalysis{.request = AnalyzeRequest{
                             .capture_id = "analog_sine_clipped",
                             .plugin = "basic_voltage",
                             .params_json = R"({"channel":"A"})",
                         }});
  REQUIRE(res_a.has_value());
  REQUIRE(res_a->kind == PluginKind::Measurement);
  REQUIRE(res_a->warnings.empty());
  const auto ja = nlohmann::json::parse(res_a->measurements_json);
  REQUIRE(ja.at("channel") == "A");
  REQUIRE(ja.at("sample_count") == 4000);
  REQUIRE(ja.at("v_min").get<double>() == Catch::Approx(-1.0).margin(1e-3));
  REQUIRE(ja.at("v_max").get<double>() == Catch::Approx(1.0).margin(1e-3));
  REQUIRE(ja.at("v_pp").get<double>() == Catch::Approx(2.0).margin(1e-3));
  REQUIRE(ja.at("v_mean").get<double>() == Catch::Approx(0.0).margin(1e-3));
  REQUIRE(ja.at("v_rms").get<double>() ==
          Catch::Approx(std::sqrt(0.5)).margin(1e-3));
  REQUIRE(ja.at("v_ac_rms").get<double>() ==
          Catch::Approx(std::sqrt(0.5)).margin(1e-3));
  REQUIRE_FALSE(ja.at("clipped").get<bool>());
  REQUIRE(ja.at("clipped_samples").get<std::uint64_t>() == 0U);

  // Default "{}" params -> defaults to Ch A
  auto res_default = run_analysis_sync(
      h.bus, RunAnalysis{.request = AnalyzeRequest{
                             .capture_id = "analog_sine_clipped",
                             .plugin = "basic_voltage",
                             .params_json = "{}",
                         }});
  REQUIRE(res_default.has_value());
  REQUIRE(res_default->measurements_json == res_a->measurements_json);

  // Ch B: clipped 2.5 Vpk sine hitting +/-32512 rails (+/-2.0 V)
  auto res_b = run_analysis_sync(
      h.bus, RunAnalysis{.request = AnalyzeRequest{
                             .capture_id = "analog_sine_clipped",
                             .plugin = "basic_voltage",
                             .params_json = R"({"channel":"B"})",
                         }});
  REQUIRE(res_b.has_value());
  REQUIRE_FALSE(res_b->warnings.empty());
  const auto jb = nlohmann::json::parse(res_b->measurements_json);
  REQUIRE(jb.at("channel") == "B");
  REQUIRE(jb.at("v_min").get<double>() == Catch::Approx(-2.0).margin(1e-3));
  REQUIRE(jb.at("v_max").get<double>() == Catch::Approx(2.0).margin(1e-3));
  REQUIRE(jb.at("clipped").get<bool>());
  REQUIRE(jb.at("clipped_samples").get<std::uint64_t>() > 500U);

  // 1-sample capture works cleanly
  h.responder.add_capture(
      "one_sample", make_single_ch_view("one_sample", {1234}, 0.001, 10.0));
  auto res_one =
      run_analysis_sync(h.bus, RunAnalysis{.request = AnalyzeRequest{
                                               .capture_id = "one_sample",
                                               .plugin = "basic_voltage",
                                           }});
  REQUIRE(res_one.has_value());
  const auto j1 = nlohmann::json::parse(res_one->measurements_json);
  REQUIRE(j1.at("sample_count") == 1);
  REQUIRE(j1.at("v_min").get<double>() == Catch::Approx(1.234).margin(1e-4));
  REQUIRE(j1.at("v_pp").get<double>() == Catch::Approx(0.0).margin(1e-6));
  REQUIRE(j1.at("v_ac_rms").get<double>() == Catch::Approx(0.0).margin(1e-6));

  // Missing channel C -> MissingInputChannel
  auto err_missing = run_analysis_sync(
      h.bus, RunAnalysis{.request = AnalyzeRequest{
                             .capture_id = "analog_sine_clipped",
                             .plugin = "basic_voltage",
                             .params_json = R"({"channel":"C"})",
                         }});
  REQUIRE_FALSE(err_missing.has_value());
  REQUIRE(err_missing.error().error.code ==
          AnalysisErrorCode::MissingInputChannel);

  // Invalid params -> InvalidPluginParams
  for (const std::string_view bad :
       {std::string_view(R"({"channel":"Z"})"),
        std::string_view(R"({"channel":1})"),
        std::string_view(R"({"channel":"A","extra":true})")}) {
    auto err = run_analysis_sync(
        h.bus, RunAnalysis{.request = AnalyzeRequest{
                               .capture_id = "analog_sine_clipped",
                               .plugin = "basic_voltage",
                               .params_json = std::string(bad),
                           }});
    REQUIRE_FALSE(err.has_value());
    REQUIRE(err.error().error.code == AnalysisErrorCode::InvalidPluginParams);
  }

  // Empty slice directly against PluginExecutionContext ->
  // PluginExecutionFailed
  {
    auto plugin = resolve_builtin_plugin("basic_voltage");
    const auto* meas =
        dynamic_cast<const ws::systems::analysis::IMeasurementPlugin*>(
            plugin.get());
    REQUIRE(meas != nullptr);
    const auto sine_view = load_golden_fixture("analog_sine_clipped");
    PluginExecutionContext empty_ctx(sine_view, 0U, 0U, 0, 0, 1000.0, 1000U);
    auto empty_res = meas->execute(empty_ctx, R"({"channel":"A"})");
    REQUIRE_FALSE(empty_res.has_value());
    REQUIRE(empty_res.error().code == AnalysisErrorCode::PluginExecutionFailed);
  }
  const auto descs = h.analysis.list_plugins();
  const auto bv_desc = std::ranges::find_if(
      descs, [](const PluginDescriptor& d) { return d.id == "basic_voltage"; });
  REQUIRE(bv_desc != descs.end());
  const auto schema = nlohmann::json::parse(bv_desc->params_schema_json);
  REQUIRE(schema.at("type") == "object");
  REQUIRE(schema.at("additionalProperties") == false);
}
#endif

#if SCOPED_PLUGIN_ENABLED_TIMING_EDGES
TEST_CASE(
    "timing_edges matches golden pwm_dual_ch fixture, 2-ch skew, and edge "
    "cases",
    "[analysis][plugins][timing_edges]") {
  BusFixtureHarness h;

  // Ch A: 10 kHz, 30% duty, 500 ns linear ramp (10%-90% = 400 ns)
  auto res_a = run_analysis_sync(
      h.bus, RunAnalysis{.request = AnalyzeRequest{
                             .capture_id = "pwm_dual_ch",
                             .plugin = "timing_edges",
                             .params_json = R"({"channel":"A"})",
                         }});
  REQUIRE(res_a.has_value());
  REQUIRE(res_a->warnings.empty());
  const auto ja = nlohmann::json::parse(res_a->measurements_json);
  REQUIRE(ja.at("channel") == "A");
  REQUIRE(ja.at("rising_edges") == 5);
  REQUIRE(ja.at("falling_edges") == 4);
  REQUIRE(ja.at("period_ns").get<double>() ==
          Catch::Approx(100'000.0).margin(50.0));
  REQUIRE(ja.at("frequency_hz").get<double>() ==
          Catch::Approx(10'000.0).margin(5.0));
  REQUIRE(ja.at("duty_cycle_pct").get<double>() ==
          Catch::Approx(30.0).margin(0.1));
  REQUIRE(ja.at("rise_time_ns").get<double>() ==
          Catch::Approx(400.0).margin(10.0));
  REQUIRE(ja.at("fall_time_ns").get<double>() ==
          Catch::Approx(400.0).margin(10.0));
  REQUIRE(ja.at("reference_channel").is_null());
  REQUIRE(ja.at("delta_t_ns").is_null());
  REQUIRE(ja.at("phase_deg").is_null());

  // 2-channel skew: Ch B delayed by +2500 ns relative to Ch A (+9.0 deg)
  auto res_skew_pos = run_analysis_sync(
      h.bus, RunAnalysis{.request = AnalyzeRequest{
                             .capture_id = "pwm_dual_ch",
                             .plugin = "timing_edges",
                             .params_json =
                                 R"({"channel":"B","reference_channel":"A"})",
                         }});
  REQUIRE(res_skew_pos.has_value());
  const auto jp = nlohmann::json::parse(res_skew_pos->measurements_json);
  REQUIRE(jp.at("reference_channel") == "A");
  REQUIRE(jp.at("delta_t_ns").get<double>() ==
          Catch::Approx(2500.0).margin(100.0));
  REQUIRE(jp.at("phase_deg").get<double>() == Catch::Approx(9.0).margin(0.5));

  // Reversed 2-channel skew: Ch A relative to Ch B (-2500 ns, -9.0 deg)
  auto res_skew_neg = run_analysis_sync(
      h.bus, RunAnalysis{.request = AnalyzeRequest{
                             .capture_id = "pwm_dual_ch",
                             .plugin = "timing_edges",
                             .params_json =
                                 R"({"channel":"A","reference_channel":"B"})",
                         }});
  REQUIRE(res_skew_neg.has_value());
  const auto jn = nlohmann::json::parse(res_skew_neg->measurements_json);
  REQUIRE(jn.at("delta_t_ns").get<double>() ==
          Catch::Approx(-2500.0).margin(100.0));
  REQUIRE(jn.at("phase_deg").get<double>() == Catch::Approx(-9.0).margin(0.5));

  // Custom 20%-80% rise/fall thresholds -> 60% of 500 ns = 300 ns
  auto res_pct = run_analysis_sync(
      h.bus,
      RunAnalysis{
          .request = AnalyzeRequest{
              .capture_id = "pwm_dual_ch",
              .plugin = "timing_edges",
              .params_json = R"({"channel":"A","low_pct":20,"high_pct":80})",
          }});
  REQUIRE(res_pct.has_value());
  const auto jpct = nlohmann::json::parse(res_pct->measurements_json);
  REQUIRE(jpct.at("rise_time_ns").get<double>() ==
          Catch::Approx(300.0).margin(10.0));
  REQUIRE(jpct.at("fall_time_ns").get<double>() ==
          Catch::Approx(300.0).margin(10.0));

  // Custom threshold_v outside [low_pct, high_pct] on pwm_dual_ch (0..3.3 V,
  // 10%=0.33 V, 90%=2.97 V, 500 ns ramp -> 10%-90% = 400 ns)
  for (const std::string_view params :
       {std::string_view(
            R"({"channel":"A","threshold_v":0.2,"hysteresis_v":0.05})"),
        std::string_view(
            R"({"channel":"A","threshold_v":3.1,"hysteresis_v":0.05})")}) {
    auto res_ext = run_analysis_sync(
        h.bus, RunAnalysis{.request = AnalyzeRequest{
                               .capture_id = "pwm_dual_ch",
                               .plugin = "timing_edges",
                               .params_json = std::string(params),
                           }});
    REQUIRE(res_ext.has_value());
    const auto jext = nlohmann::json::parse(res_ext->measurements_json);
    REQUIRE(jext.at("rise_time_ns").get<double>() ==
            Catch::Approx(400.0).margin(10.0));
    REQUIRE(jext.at("fall_time_ns").get<double>() ==
            Catch::Approx(400.0).margin(10.0));
  }

  // Synthetic 0-5 V linear ramp (100 ns/sample, 1000 ns ramp -> 10%-90% =
  // 800 ns; 10% = 0.5 V, 90% = 4.5 V) with threshold_v = 0.4 V (< 10%) and
  // threshold_v = 4.6 V (> 90%).
  {
    std::vector<std::int16_t> ramp;
    ramp.reserve(200U);
    for (int cycle = 0; cycle < 3; ++cycle) {
      for (int i = 0; i < 15; ++i) {
        ramp.push_back(0);
      }
      for (int i = 1; i <= 10; ++i) {
        ramp.push_back(static_cast<std::int16_t>(i * 500));  // 0.5 V .. 5.0 V
      }
      for (int i = 0; i < 15; ++i) {
        ramp.push_back(5000);
      }
      for (int i = 9; i >= 0; --i) {
        ramp.push_back(static_cast<std::int16_t>(i * 500));  // 4.5 V .. 0.0 V
      }
    }
    h.responder.add_capture("ramp_5v",
                            make_single_ch_view("ramp_5v", ramp, 0.001, 100.0));
    for (const std::string_view params :
         {std::string_view(
              R"({"channel":"A","threshold_v":0.4,"hysteresis_v":0.05})"),
          std::string_view(
              R"({"channel":"A","threshold_v":4.6,"hysteresis_v":0.05})")}) {
      auto res_ramp = run_analysis_sync(
          h.bus, RunAnalysis{.request = AnalyzeRequest{
                                 .capture_id = "ramp_5v",
                                 .plugin = "timing_edges",
                                 .params_json = std::string(params),
                             }});
      REQUIRE(res_ramp.has_value());
      const auto jrmp = nlohmann::json::parse(res_ramp->measurements_json);
      REQUIRE(jrmp.at("rise_time_ns").get<double>() ==
              Catch::Approx(800.0).margin(1e-3));
      REQUIRE(jrmp.at("fall_time_ns").get<double>() ==
              Catch::Approx(800.0).margin(1e-3));
    }
  }

  // Flat DC signal: graceful nulls + warning, zero NaN/Inf
  h.responder.add_capture(
      "flat_dc",
      make_single_ch_view("flat_dc", std::vector<std::int16_t>(256, 1000),
                          0.001, 100.0));
  auto res_flat =
      run_analysis_sync(h.bus, RunAnalysis{.request = AnalyzeRequest{
                                               .capture_id = "flat_dc",
                                               .plugin = "timing_edges",
                                           }});
  REQUIRE(res_flat.has_value());
  REQUIRE_FALSE(res_flat->warnings.empty());
  const auto jf = nlohmann::json::parse(res_flat->measurements_json);
  REQUIRE(jf.at("rising_edges") == 0);
  REQUIRE(jf.at("falling_edges") == 0);
  REQUIRE(jf.at("period_ns").is_null());
  REQUIRE(jf.at("frequency_hz").is_null());
  REQUIRE(jf.at("duty_cycle_pct").is_null());
  REQUIRE(jf.at("rise_time_ns").is_null());
  REQUIRE(jf.at("fall_time_ns").is_null());

  // 1-sample signal: graceful nulls + warning
  h.responder.add_capture(
      "single_sample",
      make_single_ch_view("single_sample", {500}, 0.001, 10.0));
  auto res_single =
      run_analysis_sync(h.bus, RunAnalysis{.request = AnalyzeRequest{
                                               .capture_id = "single_sample",
                                               .plugin = "timing_edges",
                                           }});
  REQUIRE(res_single.has_value());
  REQUIRE_FALSE(res_single->warnings.empty());
  const auto js = nlohmann::json::parse(res_single->measurements_json);
  REQUIRE(js.at("period_ns").is_null());

  // Missing reference_channel -> MissingInputChannel
  auto err_ref = run_analysis_sync(
      h.bus, RunAnalysis{.request = AnalyzeRequest{
                             .capture_id = "pwm_dual_ch",
                             .plugin = "timing_edges",
                             .params_json =
                                 R"({"channel":"A","reference_channel":"D"})",
                         }});
  REQUIRE_FALSE(err_ref.has_value());
  REQUIRE(err_ref.error().error.code == AnalysisErrorCode::MissingInputChannel);

  // Invalid params -> InvalidPluginParams
  for (const std::string_view bad :
       {std::string_view(R"({"low_pct":90,"high_pct":10})"),
        std::string_view(R"({"low_pct":50,"high_pct":50})"),
        std::string_view(R"({"low_pct":0,"high_pct":90})"),
        std::string_view(R"({"low_pct":10,"high_pct":100})"),
        std::string_view(R"({"hysteresis_v":-0.1})"),
        std::string_view(R"({"unknown_key":42})"),
        std::string_view(R"({"channel":"X"})")}) {
    auto err = run_analysis_sync(
        h.bus, RunAnalysis{.request = AnalyzeRequest{
                               .capture_id = "pwm_dual_ch",
                               .plugin = "timing_edges",
                               .params_json = std::string(bad),
                           }});
    REQUIRE_FALSE(err.has_value());
    REQUIRE(err.error().error.code == AnalysisErrorCode::InvalidPluginParams);
  }

  // Empty slice directly against PluginExecutionContext ->
  // PluginExecutionFailed
  {
    auto plugin = resolve_builtin_plugin("timing_edges");
    const auto* meas =
        dynamic_cast<const ws::systems::analysis::IMeasurementPlugin*>(
            plugin.get());
    REQUIRE(meas != nullptr);
    const auto pwm_view = load_golden_fixture("pwm_dual_ch");
    PluginExecutionContext empty_ctx(pwm_view, 0U, 0U, 0, 0, 100.0, 1000U);
    auto empty_res = meas->execute(empty_ctx, R"({"channel":"A"})");
    REQUIRE_FALSE(empty_res.has_value());
    REQUIRE(empty_res.error().code == AnalysisErrorCode::PluginExecutionFailed);
  }
}
#endif

#if SCOPED_PLUGIN_ENABLED_GPIO_EVENTS
TEST_CASE(
    "gpio_events matches golden gpio_burst on MSO ports and analog Schmitt",
    "[analysis][plugins][gpio_events]") {
  BusFixtureHarness h;

  // 1. Default digital mode scans all enabled ports (PORT0 + PORT1 = 16 pins)
  auto res_all =
      run_analysis_sync(h.bus, RunAnalysis{.request = AnalyzeRequest{
                                               .capture_id = "gpio_burst",
                                               .plugin = "gpio_events",
                                               .params_json = "{}",
                                           }});
  REQUIRE(res_all.has_value());
  REQUIRE(res_all->warnings.empty());
  const auto jall = nlohmann::json::parse(res_all->measurements_json);
  REQUIRE(jall.at("source") == "digital");
  REQUIRE(jall.at("sample_count") == 2048);
  REQUIRE(jall.at("channels").size() == 16U);

  const auto& d0 = jall.at("channels").at(0);
  REQUIRE(d0.at("name") == "D0");
  REQUIRE(d0.at("pin") == 0);
  REQUIRE_FALSE(d0.at("initial_level").get<bool>());
  REQUIRE_FALSE(d0.at("final_level").get<bool>());
  REQUIRE(d0.at("rising_edges") == 20);
  REQUIRE(d0.at("falling_edges") == 20);
  REQUIRE(d0.at("total_edges") == 40);
  REQUIRE(d0.at("min_high_pulse_ns").get<double>() ==
          Catch::Approx(5000.0).margin(1e-6));
  REQUIRE(d0.at("max_high_pulse_ns").get<double>() ==
          Catch::Approx(5000.0).margin(1e-6));
  REQUIRE(d0.at("min_low_pulse_ns").get<double>() ==
          Catch::Approx(5000.0).margin(1e-6));
  REQUIRE(d0.at("max_low_pulse_ns").get<double>() ==
          Catch::Approx(5000.0).margin(1e-6));
  REQUIRE_FALSE(d0.at("rle_truncated").get<bool>());
  REQUIRE(d0.at("rle_summary").size() == 41U);

  const auto& d3 = jall.at("channels").at(3);
  REQUIRE(d3.at("name") == "D3");
  REQUIRE(d3.at("rising_edges") == 3);
  REQUIRE(d3.at("falling_edges") == 3);
  REQUIRE(d3.at("total_edges") == 6);
  REQUIRE(d3.at("min_high_pulse_ns").get<double>() ==
          Catch::Approx(2000.0).margin(1e-6));
  REQUIRE(d3.at("max_high_pulse_ns").get<double>() ==
          Catch::Approx(8000.0).margin(1e-6));
  REQUIRE(d3.at("min_low_pulse_ns").get<double>() ==
          Catch::Approx(8000.0).margin(1e-6));
  REQUIRE(d3.at("max_low_pulse_ns").get<double>() ==
          Catch::Approx(10000.0).margin(1e-6));
  REQUIRE_FALSE(d3.at("rle_truncated").get<bool>());
  REQUIRE(d3.at("rle_summary").size() == 7U);

  const auto& d8 = jall.at("channels").at(8);
  REQUIRE(d8.at("name") == "D8");
  REQUIRE(d8.at("rising_edges") == 1);
  REQUIRE(d8.at("falling_edges") == 1);
  REQUIRE(d8.at("total_edges") == 2);
  REQUIRE(d8.at("min_high_pulse_ns").get<double>() ==
          Catch::Approx(100'000.0).margin(1e-6));
  REQUIRE(d8.at("max_high_pulse_ns").get<double>() ==
          Catch::Approx(100'000.0).margin(1e-6));
  REQUIRE(d8.at("min_low_pulse_ns").is_null());
  REQUIRE(d8.at("max_low_pulse_ns").is_null());

  // 2. Explicit pins + max_rle_events truncation warning (exact totals kept!)
  auto res_trunc = run_analysis_sync(
      h.bus,
      RunAnalysis{
          .request = AnalyzeRequest{
              .capture_id = "gpio_burst",
              .plugin = "gpio_events",
              .params_json =
                  R"({"source":"digital","pins":[0,3,8],"max_rle_events":5})",
          }});
  REQUIRE(res_trunc.has_value());
  REQUIRE(res_trunc->warnings.size() == 2U);  // D0 (41 > 5) and D3 (7 > 5)
  const auto jtr = nlohmann::json::parse(res_trunc->measurements_json);
  REQUIRE(jtr.at("channels").size() == 3U);
  REQUIRE(jtr.at("channels").at(0).at("rle_truncated").get<bool>());
  REQUIRE(jtr.at("channels").at(0).at("rle_summary").size() == 5U);
  REQUIRE(jtr.at("channels").at(0).at("total_edges") == 40);
  REQUIRE_FALSE(jtr.at("channels").at(2).at("rle_truncated").get<bool>());
  REQUIRE(jtr.at("channels").at(2).at("rle_summary").size() == 3U);

  // 3. Analog Schmitt mode on Ch A (v_low=1.0, v_high=2.0) suppresses mid-band
  //    chatter at [300,310) and [900,910)
  auto res_analog = run_analysis_sync(
      h.bus,
      RunAnalysis{
          .request = AnalyzeRequest{
              .capture_id = "gpio_burst",
              .plugin = "gpio_events",
              .params_json =
                  R"({"source":"analog","channel":"A","v_low":1.0,"v_high":2.0})",
          }});
  REQUIRE(res_analog.has_value());
  REQUIRE(res_analog->warnings.empty());
  const auto jan = nlohmann::json::parse(res_analog->measurements_json);
  REQUIRE(jan.at("source") == "analog");
  REQUIRE(jan.at("channels").size() == 1U);
  const auto& cha = jan.at("channels").at(0);
  REQUIRE(cha.at("name") == "A");
  REQUIRE(cha.at("channel") == "A");
  REQUIRE_FALSE(cha.at("initial_level").get<bool>());
  REQUIRE_FALSE(cha.at("final_level").get<bool>());
  REQUIRE(cha.at("rising_edges") == 4);
  REQUIRE(cha.at("falling_edges") == 4);
  REQUIRE(cha.at("total_edges") == 8);
  REQUIRE(cha.at("min_high_pulse_ns").get<double>() ==
          Catch::Approx(10'000.0).margin(1e-6));
  REQUIRE(cha.at("max_high_pulse_ns").get<double>() ==
          Catch::Approx(20'000.0).margin(1e-6));
  REQUIRE(cha.at("min_low_pulse_ns").get<double>() ==
          Catch::Approx(20'000.0).margin(1e-6));
  REQUIRE(cha.at("max_low_pulse_ns").get<double>() ==
          Catch::Approx(25'000.0).margin(1e-6));
  REQUIRE_FALSE(cha.at("rle_truncated").get<bool>());
  REQUIRE(cha.at("rle_summary").size() == 9U);

  // 4. Missing port / missing analog channel -> MissingInputChannel
  auto err_no_port = run_analysis_sync(
      h.bus, RunAnalysis{.request = AnalyzeRequest{
                             .capture_id = "analog_sine_clipped",
                             .plugin = "gpio_events",
                             .params_json = R"({"pins":[0]})",
                         }});
  REQUIRE_FALSE(err_no_port.has_value());
  REQUIRE(err_no_port.error().error.code ==
          AnalysisErrorCode::MissingInputChannel);

  auto err_no_analog = run_analysis_sync(
      h.bus,
      RunAnalysis{
          .request = AnalyzeRequest{
              .capture_id = "gpio_burst",
              .plugin = "gpio_events",
              .params_json =
                  R"({"source":"analog","channel":"D","v_low":1.0,"v_high":2.0})",
          }});
  REQUIRE_FALSE(err_no_analog.has_value());
  REQUIRE(err_no_analog.error().error.code ==
          AnalysisErrorCode::MissingInputChannel);

  // 5. Invalid params -> InvalidPluginParams
  for (
      const std::string_view bad :
      {std::string_view(
           R"({"source":"analog","channel":"A","v_low":2.0,"v_high":1.0})"),
       std::string_view(
           R"({"source":"analog","channel":"A","v_low":1.5,"v_high":1.5})"),
       std::string_view(R"({"source":"analog","channel":"A"})"),
       std::string_view(
           R"({"source":"analog","channel":"A","v_low":1.0,"v_high":2.0,"pins":[0]})"),
       std::string_view(R"({"source":"digital","channel":"A"})"),
       std::string_view(R"({"pins":[]})"),
       std::string_view(R"({"pins":[1,1]})"),
       std::string_view(R"({"pins":[16]})"),
       std::string_view(R"({"pins":[-1]})"),
       std::string_view(R"({"max_rle_events":0})"),
       std::string_view(R"({"max_rle_events":100001})"),
       std::string_view(R"({"source":"invalid"})"),
       std::string_view(R"({"bogus":true})")}) {
    auto err = run_analysis_sync(
        h.bus, RunAnalysis{.request = AnalyzeRequest{
                               .capture_id = "gpio_burst",
                               .plugin = "gpio_events",
                               .params_json = std::string(bad),
                           }});
    REQUIRE_FALSE(err.has_value());
    REQUIRE(err.error().error.code == AnalysisErrorCode::InvalidPluginParams);
  }

  // Empty slice directly against PluginExecutionContext ->
  // PluginExecutionFailed
  {
    auto plugin = resolve_builtin_plugin("gpio_events");
    const auto* meas =
        dynamic_cast<const ws::systems::analysis::IMeasurementPlugin*>(
            plugin.get());
    REQUIRE(meas != nullptr);
    const auto gpio_view = load_golden_fixture("gpio_burst");
    PluginExecutionContext empty_ctx(gpio_view, 0U, 0U, 0, 0, 100.0, 1000U);
    auto empty_res = meas->execute(empty_ctx, R"({"pins":[0]})");
    REQUIRE_FALSE(empty_res.has_value());
    REQUIRE(empty_res.error().code == AnalysisErrorCode::PluginExecutionFailed);
  }
}
#endif

TEST_CASE(
    "Tier-1 plugins enforce compile-time vs runtime opt-in and TSan "
    "re-entrancy",
    "[analysis][plugins][opt_in]") {
  ws::Bus bus;
  FixtureAcquisitionResponder responder(bus);
  responder.add_capture("analog_sine_clipped",
                        load_golden_fixture("analog_sine_clipped"));
  responder.add_capture("pwm_dual_ch", load_golden_fixture("pwm_dual_ch"));
  responder.add_capture("gpio_burst", load_golden_fixture("gpio_burst"));
  responder.start();

  AnalysisSystem analysis(bus);
  REQUIRE(
      analysis.initialize("config/systems/analysis.json", "{}").has_value());
  REQUIRE(analysis.start().has_value());

  auto listed = bus.send_request<ListPlugins::Response>(
      ListPlugins{}, {}, std::chrono::milliseconds{2000});
  REQUIRE(listed.has_value());

#if SCOPED_PLUGIN_ENABLED_BASIC_VOLTAGE && \
    SCOPED_PLUGIN_ENABLED_TIMING_EDGES && SCOPED_PLUGIN_ENABLED_GPIO_EVENTS
  auto find_plugin = [&](std::string_view id) {
    return std::ranges::find_if(
        *listed, [&](const PluginDescriptor& d) { return d.id == id; });
  };
  for (const std::string_view id :
       {"basic_voltage", "timing_edges", "gpio_events"}) {
    const auto it = find_plugin(id);
    REQUIRE(it != listed->end());
    REQUIRE(it->compiled);
    REQUIRE(it->enabled);
    const auto schema = nlohmann::json::parse(it->params_schema_json);
    REQUIRE(schema.at("type") == "object");
    REQUIRE(schema.at("additionalProperties") == false);
  }

  // Hot-disable basic_voltage via ConfigChanged -> PluginDisabled
  REQUIRE(bus
              .publish(ConfigChanged{
                  .target = ConfigTarget::System,
                  .system = "analysis",
                  .diffs = {ConfigFieldDiff{
                      .system = "analysis",
                      .field_path = "enabled_plugins",
                      .old_value_json =
                          R"(["basic_voltage","timing_edges","gpio_events"])",
                      .new_value_json = R"(["timing_edges","gpio_events"])",
                      .requires_restart = false,
                  }},
                  .revision = 1,
              })
              .has_value());
  // Synchronize through analysis.control FIFO queue
  auto after_disable = bus.send_request<ListPlugins::Response>(
      ListPlugins{}, {}, std::chrono::milliseconds{2000});
  REQUIRE(after_disable.has_value());
  const auto bv_after = std::ranges::find_if(
      *after_disable,
      [](const PluginDescriptor& d) { return d.id == "basic_voltage"; });
  REQUIRE(bv_after != after_disable->end());
  REQUIRE(bv_after->compiled);
  REQUIRE_FALSE(bv_after->enabled);

  auto disabled_res = run_analysis_sync(
      bus, RunAnalysis{.request = AnalyzeRequest{
                           .capture_id = "analog_sine_clipped",
                           .plugin = "basic_voltage",
                       }});
  REQUIRE_FALSE(disabled_res.has_value());
  REQUIRE(disabled_res.error().error.code == AnalysisErrorCode::PluginDisabled);

  // Re-enable all 3 and run concurrent stateless execution under TSan
  REQUIRE(bus
              .publish(ConfigChanged{
                  .target = ConfigTarget::System,
                  .system = "analysis",
                  .diffs = {ConfigFieldDiff{
                      .system = "analysis",
                      .field_path = "enabled_plugins",
                      .old_value_json = R"(["timing_edges","gpio_events"])",
                      .new_value_json =
                          R"(["basic_voltage","timing_edges","gpio_events"])",
                      .requires_restart = false,
                  }},
                  .revision = 2,
              })
              .has_value());
  REQUIRE(bus.send_request<ListPlugins::Response>(
                 ListPlugins{}, {}, std::chrono::milliseconds{2000})
              .has_value());

  // Catch2 assertions are not thread-safe, so threads record failures here.
  std::atomic<std::size_t> failed_calls{0};
  std::vector<std::thread> threads;
  threads.reserve(3U);
  threads.emplace_back([&]() {
    for (int i = 0; i < 6; ++i) {
      auto r = run_analysis_sync(
          bus, RunAnalysis{.request = AnalyzeRequest{
                               .capture_id = "analog_sine_clipped",
                               .plugin = "basic_voltage",
                           }});
      if (!r.has_value()) {
        failed_calls.fetch_add(1U, std::memory_order_relaxed);
      }
    }
  });
  threads.emplace_back([&]() {
    for (int i = 0; i < 6; ++i) {
      auto r = run_analysis_sync(
          bus, RunAnalysis{.request = AnalyzeRequest{
                               .capture_id = "pwm_dual_ch",
                               .plugin = "timing_edges",
                               .params_json =
                                   R"({"channel":"B","reference_channel":"A"})",
                           }});
      if (!r.has_value()) {
        failed_calls.fetch_add(1U, std::memory_order_relaxed);
      }
    }
  });
  threads.emplace_back([&]() {
    for (int i = 0; i < 6; ++i) {
      auto r = run_analysis_sync(
          bus, RunAnalysis{.request = AnalyzeRequest{
                               .capture_id = "gpio_burst",
                               .plugin = "gpio_events",
                               .params_json = R"({"pins":[0,3,8]})",
                           }});
      if (!r.has_value()) {
        failed_calls.fetch_add(1U, std::memory_order_relaxed);
      }
    }
  });
  for (auto& t : threads) {
    t.join();
  }
  REQUIRE(failed_calls.load(std::memory_order_relaxed) == 0U);
#else
  // Minimal preset (SCOPED_ENABLE_PLUGINS=OFF): 0 built-in plugins compiled
  REQUIRE(ws::kEnabledPluginCount == 0U);
  REQUIRE(listed->empty());
  auto missing_res = run_analysis_sync(
      bus, RunAnalysis{.request = AnalyzeRequest{
                           .capture_id = "analog_sine_clipped",
                           .plugin = "basic_voltage",
                       }});
  REQUIRE_FALSE(missing_res.has_value());
  REQUIRE(missing_res.error().error.code == AnalysisErrorCode::PluginNotFound);
#endif

  REQUIRE(analysis.stop().has_value());
  responder.stop();
  REQUIRE(bus.stop_and_drain().has_value());
}

#if SCOPED_PLUGIN_ENABLED_BASIC_VOLTAGE && \
    SCOPED_PLUGIN_ENABLED_TIMING_EDGES && SCOPED_PLUGIN_ENABLED_GPIO_EVENTS
TEST_CASE("analysis.completed names the channels and pins a run used",
          "[analysis][channels]") {
  ws::systems::analysis::detail::PluginRegistry registry;
  ws::systems::analysis::detail::register_builtin_plugins(registry);
  std::unordered_map<std::string, std::string> schemas;
  for (const auto& desc : registry.list_descriptors()) {
    schemas.emplace(desc.id, desc.params_schema_json);
  }
  SampleMetadata meta;
  meta.enabled_digital_ports = {0, 1};
  const auto used = [&](const char* plugin, const char* params) {
    return ws::systems::analysis::detail::used_channels(
        params, schemas.at(plugin), meta);
  };
  using Names = std::vector<std::string>;

  CHECK(used("basic_voltage", "{}") == Names{"A"});
  CHECK(used("basic_voltage", R"({"channel":"C"})") == Names{"C"});
  CHECK(used("timing_edges", R"({"reference_channel":"B"})") ==
        Names{"A", "B"});
  CHECK(used("timing_edges", R"({"channel":"B","reference_channel":"B"})") ==
        Names{"B"});
  CHECK(used("gpio_events", R"({"pins":[0,9]})") == Names{"D0", "D9"});
  CHECK(used("gpio_events", "{}") == Names{"PORT0", "PORT1"});
  CHECK(used("gpio_events",
             R"({"source":"analog","channel":"D","v_low":1,"v_high":2})") ==
        Names{"D"});
  // A plugin whose parameters name no channel reports none.
  CHECK(ws::systems::analysis::detail::used_channels("{}", "{}", meta).empty());
}
#endif
