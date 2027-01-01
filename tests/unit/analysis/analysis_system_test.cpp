#include <user_types.h>
// Include analysis_system.h and plugin_registry.h AFTER user_types.h to verify
// include-guard coexistence and public header isolation.
#include <plugin_registry.h>
#include <systems/acquisition/acquisition_types.h>
#include <systems/analysis/analysis_system.h>
#include <systems/config/config_types.h>
#include <ws/bus/bus.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <nlohmann/json.hpp>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "details/systems/analysis/float_scratch.h"
#include "details/systems/analysis/plugin_registry.h"

#ifdef __has_feature
#define SCOPED_TEST_HAS_ASAN __has_feature(address_sanitizer)
#define SCOPED_TEST_HAS_TSAN __has_feature(thread_sanitizer)
#else
#define SCOPED_TEST_HAS_ASAN 0
#define SCOPED_TEST_HAS_TSAN 0
#endif

#if defined(__SANITIZE_ADDRESS__) || SCOPED_TEST_HAS_ASAN || \
    defined(__SANITIZE_THREAD__) || SCOPED_TEST_HAS_TSAN
#define SCOPED_TEST_ALLOC_COUNTER 0
#else
#define SCOPED_TEST_ALLOC_COUNTER 1
#endif

#if SCOPED_TEST_ALLOC_COUNTER
namespace {

// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
thread_local bool g_track_allocs = false;
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
thread_local std::size_t g_alloc_count = 0;

void record_alloc() noexcept {
  if (g_track_allocs) {
    ++g_alloc_count;
  }
}

void* checked_malloc(std::size_t size) {
  record_alloc();
  const std::size_t alloc_size = (size == 0U) ? 1U : size;
  // NOLINTNEXTLINE(cppcoreguidelines-no-malloc)
  void* ptr = std::malloc(alloc_size);
  if (ptr == nullptr) {
    throw std::bad_alloc();
  }
  return ptr;
}

void* checked_aligned_alloc(std::size_t size, std::size_t alignment) {
  record_alloc();
  const std::size_t align = std::max(alignment, alignof(void*));
  const std::size_t alloc_size = (size == 0U) ? align : size;
  const std::size_t rounded = ((alloc_size + align - 1U) / align) * align;
  void* ptr = nullptr;
  if (::posix_memalign(&ptr, align, rounded) != 0 || ptr == nullptr) {
    throw std::bad_alloc();
  }
  return ptr;
}

}  // namespace

void* operator new(std::size_t size) { return checked_malloc(size); }

void* operator new[](std::size_t size) { return checked_malloc(size); }

void* operator new(std::size_t size, std::align_val_t alignment) {
  return checked_aligned_alloc(size, static_cast<std::size_t>(alignment));
}

void* operator new[](std::size_t size, std::align_val_t alignment) {
  return checked_aligned_alloc(size, static_cast<std::size_t>(alignment));
}

void* operator new(std::size_t size, std::align_val_t alignment,
                   const std::nothrow_t& /*tag*/) noexcept {
  try {
    return checked_aligned_alloc(size, static_cast<std::size_t>(alignment));
  } catch (...) {
    return nullptr;
  }
}

void operator delete(void* ptr) noexcept {
  // NOLINTNEXTLINE(cppcoreguidelines-no-malloc)
  std::free(ptr);
}

void operator delete[](void* ptr) noexcept {
  // NOLINTNEXTLINE(cppcoreguidelines-no-malloc)
  std::free(ptr);
}

void operator delete(void* ptr, std::size_t /*size*/) noexcept {
  // NOLINTNEXTLINE(cppcoreguidelines-no-malloc)
  std::free(ptr);
}

void operator delete[](void* ptr, std::size_t /*size*/) noexcept {
  // NOLINTNEXTLINE(cppcoreguidelines-no-malloc)
  std::free(ptr);
}

void operator delete(void* ptr, std::align_val_t /*alignment*/) noexcept {
  // NOLINTNEXTLINE(cppcoreguidelines-no-malloc)
  std::free(ptr);
}

void operator delete[](void* ptr, std::align_val_t /*alignment*/) noexcept {
  // NOLINTNEXTLINE(cppcoreguidelines-no-malloc)
  std::free(ptr);
}

void operator delete(void* ptr, std::size_t /*size*/,
                     std::align_val_t /*alignment*/) noexcept {
  // NOLINTNEXTLINE(cppcoreguidelines-no-malloc)
  std::free(ptr);
}

void operator delete[](void* ptr, std::size_t /*size*/,
                       std::align_val_t /*alignment*/) noexcept {
  // NOLINTNEXTLINE(cppcoreguidelines-no-malloc)
  std::free(ptr);
}
#endif

namespace {

using ws::systems::Health;
using ws::systems::SystemErrorCode;
using ws::systems::acquisition::AcquisitionErrorCode;
using ws::systems::acquisition::AcquisitionResult;
using ws::systems::acquisition::CaptureViewRef;
using ws::systems::acquisition::ChannelScale;
using ws::systems::acquisition::GetCaptureView;
using ws::systems::acquisition::kAnalogChannelCount;
using ws::systems::acquisition::kChannelA;
using ws::systems::acquisition::kChannelB;
using ws::systems::acquisition::kChannelD;
using ws::systems::acquisition::kDigitalPort0;
using ws::systems::acquisition::kDigitalPort1;
using ws::systems::acquisition::kDigitalPortCount;
using ws::systems::acquisition::LogicSourceKind;
using ws::systems::acquisition::LogicSourceSpec;
using ws::systems::acquisition::SampleMetadata;
using ws::systems::analysis::AnalysisCompleted;
using ws::systems::analysis::AnalysisError;
using ws::systems::analysis::AnalysisErrorCode;
using ws::systems::analysis::AnalysisResult;
using ws::systems::analysis::AnalysisSystem;
using ws::systems::analysis::AnalysisSystemOptions;
using ws::systems::analysis::AnalyzeError;
using ws::systems::analysis::AnalyzeOutcome;
using ws::systems::analysis::AnalyzeRequest;
using ws::systems::analysis::AnalyzeResult;
using ws::systems::analysis::DecodedPacket;
using ws::systems::analysis::format_analysis_error;
using ws::systems::analysis::format_analyze_error;
using ws::systems::analysis::IAnalysisPlugin;
using ws::systems::analysis::IDecoderPlugin;
using ws::systems::analysis::IMathPlugin;
using ws::systems::analysis::IMeasurementPlugin;
using ws::systems::analysis::ListPlugins;
using ws::systems::analysis::LogicEdge;
using ws::systems::analysis::MathChannelOutput;
using ws::systems::analysis::MeasurementResult;
using ws::systems::analysis::PluginDescriptor;
using ws::systems::analysis::PluginExecutionContext;
using ws::systems::analysis::PluginKind;
using ws::systems::analysis::PluginLogicSource;
using ws::systems::analysis::run_analysis_sync;
using ws::systems::analysis::RunAnalysis;
using ws::systems::analysis::detail::FloatScratchArena;
using ws::systems::analysis::detail::PluginRegistry;
using ws::systems::config::ConfigChanged;
using ws::systems::config::ConfigFieldDiff;
using ws::systems::config::ConfigRejected;
using ws::systems::config::ConfigTarget;

class ScopedAllocGuard {
 public:
  ScopedAllocGuard() noexcept {
#if SCOPED_TEST_ALLOC_COUNTER
    g_alloc_count = 0U;
    g_track_allocs = true;
#endif
  }

  ~ScopedAllocGuard() {
#if SCOPED_TEST_ALLOC_COUNTER
    g_track_allocs = false;
#endif
  }

  ScopedAllocGuard(const ScopedAllocGuard&) = delete;
  ScopedAllocGuard& operator=(const ScopedAllocGuard&) = delete;

  [[nodiscard]] std::size_t count() const noexcept {
#if SCOPED_TEST_ALLOC_COUNTER
    return g_alloc_count;
#else
    return 0U;
#endif
  }
};

template <typename EventT>
class EventCollector {
 public:
  void push(const ws::EventEnvelope<EventT>& env) {
    {
      std::scoped_lock lk(mutex_);
      events_.push_back(env);
    }
    cv_.notify_all();
  }

  [[nodiscard]] bool wait_for_count(
      std::size_t expected,
      std::chrono::milliseconds timeout = std::chrono::milliseconds{2000}) {
    std::unique_lock lk(mutex_);
    return cv_.wait_for(lk, timeout,
                        [&]() { return events_.size() >= expected; });
  }

  [[nodiscard]] std::vector<ws::EventEnvelope<EventT>> snapshot() const {
    std::scoped_lock lk(mutex_);
    return events_;
  }

  void clear() {
    std::scoped_lock lk(mutex_);
    events_.clear();
  }

 private:
  mutable std::mutex mutex_;
  std::condition_variable cv_;
  std::vector<ws::EventEnvelope<EventT>> events_;
};

struct SyntheticBacking {
  std::array<std::vector<std::int16_t>, kAnalogChannelCount> analog;
  std::array<std::vector<std::int16_t>, kDigitalPortCount> digital;
};

[[nodiscard]] CaptureViewRef make_synthetic_capture_view(
    const std::string& capture_id, std::size_t num_samples,
    std::shared_ptr<SyntheticBacking>& out_owner,
    std::int64_t t_start_ns = -500, double sample_interval_ns = 10.0) {
  auto backing = std::make_shared<SyntheticBacking>();
  backing->analog[kChannelA].resize(num_samples);
  backing->analog[kChannelB].resize(num_samples);
  backing->digital[kDigitalPort0].resize(num_samples);

  for (std::size_t i = 0; i < num_samples; ++i) {
    backing->analog[kChannelA][i] =
        static_cast<std::int16_t>((i % 20U < 10U) ? 1000 : -1000);
    backing->analog[kChannelB][i] =
        static_cast<std::int16_t>(static_cast<int>(i) * 10);
    // D0 toggles every 4 samples; D3 toggles every 8 samples.
    std::uint16_t bits = 0U;
    if ((i / 4U) % 2U == 1U) {
      bits = static_cast<std::uint16_t>(bits | (1U << 0U));
    }
    if ((i / 8U) % 2U == 1U) {
      bits = static_cast<std::uint16_t>(bits | (1U << 3U));
    }
    backing->digital[kDigitalPort0][i] = static_cast<std::int16_t>(bits);
  }

  SampleMetadata meta;
  meta.capture_id = capture_id;
  meta.captured_at_ns = 1'000'000ULL;
  meta.sample_interval_ns = sample_interval_ns;
  meta.sample_rate_hz = 1.0e9 / sample_interval_ns;
  meta.num_samples = num_samples;
  meta.trigger_index = num_samples / 2U;
  meta.t_start_ns = t_start_ns;
  meta.t_end_ns =
      t_start_ns +
      static_cast<std::int64_t>(std::llround(
          static_cast<double>(num_samples > 0 ? num_samples - 1U : 0U) *
          sample_interval_ns));
  meta.resolution_bits = 12;
  meta.trigger_fired = true;
  meta.analog_scales.push_back(ChannelScale{
      .channel = kChannelA,
      .volts_per_count = 0.001,
      .offset_volts = 0.0,
      .range_mv = 2000,
      .probe_attenuation = 1,
  });
  meta.analog_scales.push_back(ChannelScale{
      .channel = kChannelB,
      .volts_per_count = 0.01,
      .offset_volts = 0.5,
      .range_mv = 5000,
      .probe_attenuation = 10,
  });
  meta.enabled_digital_ports.push_back(kDigitalPort0);

  std::array<std::span<const std::int16_t>, kAnalogChannelCount> analog_spans{};
  analog_spans[kChannelA] = backing->analog[kChannelA];
  analog_spans[kChannelB] = backing->analog[kChannelB];

  std::array<std::span<const std::int16_t>, kDigitalPortCount> digital_spans{};
  digital_spans[kDigitalPort0] = backing->digital[kDigitalPort0];

  out_owner = backing;
  return CaptureViewRef::from_backing(backing, std::move(meta), analog_spans,
                                      digital_spans);
}

class MockAcquisitionResponder final {
 public:
  explicit MockAcquisitionResponder(ws::Bus& bus) : bus_(bus) {}

  ~MockAcquisitionResponder() { stop(); }

  void add_capture(const std::string& id, CaptureViewRef view) {
    std::scoped_lock lk(mutex_);
    views_.insert_or_assign(id, std::move(view));
  }

  void set_inject_error(std::optional<AcquisitionErrorCode> err) {
    std::scoped_lock lk(mutex_);
    injected_error_ = err;
  }

  [[nodiscard]] std::size_t request_count() const noexcept {
    return request_count_.load(std::memory_order_acquire);
  }

  void start() {
    auto ep = bus_.create_endpoint(ws::EndpointConfig{
        .name = "mock_acq.control",
        .queue_capacity = 64,
        .overflow_policy = ws::OverflowPolicy::Reject,
    });
    REQUIRE(ep.has_value());
    endpoint_ = std::move(*ep);

    auto handle = bus_.register_request_handler<GetCaptureView>(
        endpoint_,
        [this](const GetCaptureView& req) -> GetCaptureView::Response {
          request_count_.fetch_add(1U, std::memory_order_acq_rel);
          std::scoped_lock lk(mutex_);
          if (injected_error_.has_value()) {
            return std::unexpected(
                ws::make_error(*injected_error_,
                               std::string("Injected mock acquisition error"),
                               std::string("acquisition")));
          }
          if (!ws::systems::acquisition::is_valid_capture_id(req.capture_id)) {
            return std::unexpected(ws::make_error(
                AcquisitionErrorCode::InvalidCaptureId,
                std::string("Invalid capture_id"), std::string("acquisition")));
          }
          const auto it = views_.find(req.capture_id);
          if (it == views_.end()) {
            return std::unexpected(
                ws::make_error(AcquisitionErrorCode::CaptureNotFound,
                               "Capture '" + req.capture_id + "' not found",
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
      const auto drain_res = endpoint_->stop_and_drain();
      if (!drain_res.has_value()) {
        (void)drain_res.error().code;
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
  std::optional<AcquisitionErrorCode> injected_error_;
  std::atomic<std::size_t> request_count_{0};
};

// Stateless test measurement plugin verifying channel materialization,
// param validation, missing-channel handling, and slice bounds.
class TestMeasurementPlugin final : public IMeasurementPlugin {
 public:
  explicit TestMeasurementPlugin(std::string id = "test_voltage")
      : id_(std::move(id)) {}

  [[nodiscard]] PluginDescriptor descriptor() const override {
    return PluginDescriptor{
        .id = id_,
        .kind = PluginKind::Measurement,
        .version = "1.0.0",
        .compiled = true,
        .enabled = false,
        .description = "Synthetic measurement plugin for unit testing",
        .params_schema_json =
            R"({"type":"object","properties":{"channel":{"type":"string"},"fail":{"type":"boolean"},"throw":{"type":"boolean"}}})",
    };
  }

  [[nodiscard]] AnalysisResult<MeasurementResult> execute(
      PluginExecutionContext& ctx,
      std::string_view params_json) const override {
    const nlohmann::json params = nlohmann::json::parse(params_json);

    if (params.value("throw", false)) {
      throw std::runtime_error("unexpected plugin exception");
    }
    if (params.value("fail", false)) {
      return std::unexpected(ws::make_error(
          AnalysisErrorCode::PluginExecutionFailed,
          std::string("Simulated execution failure"), std::string("analysis")));
    }

    const std::string ch_name = params.value("channel", std::string("A"));
    const auto ch_opt = ws::systems::acquisition::parse_analog_channel(ch_name);
    if (!ch_opt.has_value()) {
      return std::unexpected(ws::make_error(
          AnalysisErrorCode::InvalidPluginParams,
          "Unsupported channel '" + ch_name + "'", std::string("analysis")));
    }

    auto samples_res = ctx.materialize_analog_channel(*ch_opt);
    if (!samples_res.has_value()) {
      return std::unexpected(std::move(samples_res.error()));
    }
    // Second call hits O(1) materialized cache in FloatScratchArena.
    auto cached_res = ctx.materialize_analog_channel(*ch_opt);
    if (!cached_res.has_value()) {
      return std::unexpected(std::move(cached_res.error()));
    }

    const auto samples = *cached_res;
    float v_min = samples.empty() ? 0.0F : samples[0];
    float v_max = v_min;
    for (const float v : samples) {
      v_min = std::min(v_min, v);
      v_max = std::max(v_max, v);
    }

    const nlohmann::json out = {
        {"channel", ch_name},
        {"sample_count", ctx.slice_sample_count()},
        {"slice_start_index", ctx.slice_start_index()},
        {"slice_t_start_ns", ctx.slice_t_start_ns()},
        {"slice_t_end_ns", ctx.slice_t_end_ns()},
        {"v_min", v_min},
        {"v_max", v_max},
    };
    return MeasurementResult{
        .measurements_json = out.dump(),
        .warnings = {},
    };
  }

 private:
  std::string id_;
};

// Stateless test math plugin returning A - B voltage difference.
class TestMathPlugin final : public IMathPlugin {
 public:
  [[nodiscard]] PluginDescriptor descriptor() const override {
    return PluginDescriptor{
        .id = "test_diff",
        .kind = PluginKind::Math,
        .version = "1.0.0",
        .compiled = true,
        .enabled = false,
        .description = "Synthetic differential math plugin",
        .params_schema_json = R"({"type":"object"})",
    };
  }

  [[nodiscard]] AnalysisResult<MathChannelOutput> execute(
      PluginExecutionContext& ctx,
      std::string_view /*params_json*/) const override {
    auto ch_a = ctx.materialize_analog_channel(kChannelA);
    if (!ch_a.has_value()) {
      return std::unexpected(std::move(ch_a.error()));
    }
    auto ch_b = ctx.materialize_analog_channel(kChannelB);
    if (!ch_b.has_value()) {
      return std::unexpected(std::move(ch_b.error()));
    }

    std::vector<float> diff(ch_a->size());
    for (std::size_t i = 0; i < diff.size(); ++i) {
      diff[i] = (*ch_a)[i] - (*ch_b)[i];
    }
    return MathChannelOutput{
        .channel_name = "MATH:A-B",
        .samples = std::move(diff),
        .t_start_ns = ctx.slice_t_start_ns(),
        .sample_interval_ns = ctx.sample_interval_ns(),
        .warnings = {},
    };
  }
};

// Stateless test decoder plugin emitting configurable packet count (for
// verifying max_decoded_frames_per_call truncation) and checking digital ports.
class TestDecoderPlugin final : public IDecoderPlugin {
 public:
  [[nodiscard]] PluginDescriptor descriptor() const override {
    return PluginDescriptor{
        .id = "test_decoder",
        .kind = PluginKind::Decoder,
        .version = "1.0.0",
        .compiled = true,
        .enabled = false,
        .description = "Synthetic decoder plugin",
        .params_schema_json =
            R"({"type":"object","properties":{"emit_count":{"type":"integer"},"port":{"type":"integer"}}})",
    };
  }

  [[nodiscard]] AnalysisResult<std::vector<DecodedPacket>> execute(
      PluginExecutionContext& ctx,
      std::string_view params_json) const override {
    const nlohmann::json params = nlohmann::json::parse(params_json);
    const auto port = static_cast<std::uint8_t>(params.value("port", 0));
    auto port_span = ctx.digital_port_span(port);
    if (!port_span.has_value()) {
      return std::unexpected(std::move(port_span.error()));
    }

    const std::size_t emit_count =
        params.value("emit_count", static_cast<std::size_t>(3U));
    std::vector<DecodedPacket> packets;
    packets.reserve(emit_count);
    for (std::size_t i = 0; i < emit_count; ++i) {
      packets.push_back(DecodedPacket{
          .protocol = "test_proto",
          .t_start_ns =
              ctx.slice_t_start_ns() + static_cast<std::int64_t>(i * 10U),
          .t_end_ns = ctx.slice_t_start_ns() +
                      static_cast<std::int64_t>((i + 1U) * 10U),
          .summary = "pkt-" + std::to_string(i),
          .error = std::nullopt,
          .fields_json = R"({"index":)" + std::to_string(i) + "}",
      });
    }
    return packets;
  }
};

// Deterministic blocking plugin used solely to saturate analysis.work for
// QueueFull testing without timing races.
struct BlockingGate {
  std::mutex mutex;
  std::condition_variable entered_cv;
  std::condition_variable release_cv;
  bool entered = false;
  bool released = false;

  void wait_entered() {
    std::unique_lock lk(mutex);
    REQUIRE(entered_cv.wait_for(lk, std::chrono::milliseconds{2000},
                                [&]() { return entered; }));
  }

  void release() {
    {
      std::scoped_lock lk(mutex);
      released = true;
    }
    release_cv.notify_all();
  }
};

class BlockingMeasurementPlugin final : public IMeasurementPlugin {
 public:
  explicit BlockingMeasurementPlugin(std::shared_ptr<BlockingGate> gate)
      : gate_(std::move(gate)) {}

  [[nodiscard]] PluginDescriptor descriptor() const override {
    return PluginDescriptor{
        .id = "test_blocking",
        .kind = PluginKind::Measurement,
        .version = "1.0.0",
        .compiled = true,
        .enabled = false,
        .description = "Blocks on gate to exercise bounded work queue",
        .params_schema_json = R"({"type":"object"})",
    };
  }

  [[nodiscard]] AnalysisResult<MeasurementResult> execute(
      PluginExecutionContext& /*ctx*/,
      std::string_view /*params_json*/) const override {
    std::unique_lock lk(gate_->mutex);
    gate_->entered = true;
    gate_->entered_cv.notify_all();
    gate_->release_cv.wait_for(lk, std::chrono::milliseconds{5000},
                               [&]() { return gate_->released; });
    return MeasurementResult{.measurements_json = R"({"ok":true})",
                             .warnings = {}};
  }

 private:
  std::shared_ptr<BlockingGate> gate_;
};

[[nodiscard]] std::filesystem::path default_analysis_config_path() {
  return {"config/systems/analysis.json"};
}

}  // namespace

TEST_CASE("user_types.h exposes analysis types and all 6 AnalysisErrorCodes",
          "[analysis][types]") {
  REQUIRE(ws::systems::analysis::to_string(AnalysisErrorCode::PluginNotFound) ==
          "PluginNotFound");
  REQUIRE(ws::systems::analysis::to_string(AnalysisErrorCode::PluginDisabled) ==
          "PluginDisabled");
  REQUIRE(ws::systems::analysis::to_string(
              AnalysisErrorCode::InvalidPluginParams) == "InvalidPluginParams");
  REQUIRE(ws::systems::analysis::to_string(
              AnalysisErrorCode::MissingInputChannel) == "MissingInputChannel");
  REQUIRE(ws::systems::analysis::to_string(
              AnalysisErrorCode::PluginExecutionFailed) ==
          "PluginExecutionFailed");
  REQUIRE(ws::systems::analysis::to_string(AnalysisErrorCode::QueueFull) ==
          "QueueFull");

  REQUIRE(ws::systems::analysis::to_string(PluginKind::Measurement) ==
          "measurement");
  REQUIRE(ws::systems::analysis::to_string(PluginKind::Math) == "math");
  REQUIRE(ws::systems::analysis::to_string(PluginKind::Decoder) == "decoder");

  const AnalysisError native = ws::make_error(AnalysisErrorCode::PluginDisabled,
                                              std::string("disabled by config"),
                                              std::string("analysis"));
  REQUIRE(format_analysis_error(native) ==
          "PluginDisabled: disabled by config [analysis]");

  const AnalyzeError wrapped = AnalyzeError::from_analysis(native);
  REQUIRE_FALSE(wrapped.is_upstream_error());
  REQUIRE(wrapped.wire_domain() == "analysis");
  REQUIRE(wrapped.wire_code() == "PluginDisabled");
  REQUIRE(format_analyze_error(wrapped) ==
          "PluginDisabled: disabled by config [analysis]");

  const AnalyzeError upstream{
      .error = ws::make_error(AnalysisErrorCode::PluginExecutionFailed,
                              std::string("missing cap"),
                              std::string("acquisition")),
      .upstream_domain = std::string("acquisition"),
      .upstream_code = std::string("CaptureNotFound"),
  };
  REQUIRE(upstream.is_upstream_error());
  REQUIRE(upstream.wire_domain() == "acquisition");
  REQUIRE(upstream.wire_code() == "CaptureNotFound");
  REQUIRE(format_analyze_error(upstream) ==
          "CaptureNotFound: missing cap [acquisition]");
}

TEST_CASE(
    "FloatScratchArena scales 1x/10x/100x with 64B alignment and 0 post-warmup "
    "allocs",
    "[analysis][scratch]") {
  FloatScratchArena arena;

  constexpr std::size_t kCount = 512;
  std::vector<std::int16_t> raw(kCount);
  for (std::size_t i = 0; i < kCount; ++i) {
    raw[i] = static_cast<std::int16_t>(static_cast<int>(i) - 256);
  }

  const ChannelScale scale_1x{
      .channel = kChannelA,
      .volts_per_count = 0.001,
      .offset_volts = 0.125,
      .range_mv = 2000,
      .probe_attenuation = 1,
  };
  const ChannelScale scale_10x{
      .channel = kChannelB,
      .volts_per_count = 0.01,
      .offset_volts = -1.5,
      .range_mv = 2000,
      .probe_attenuation = 10,
  };
  const ChannelScale scale_100x{
      .channel = 2,
      .volts_per_count = 0.1,
      .offset_volts = 2.25,
      .range_mv = 2000,
      .probe_attenuation = 100,
  };

  // Warmup allocates buffers once per slot.
  const auto warm0 = arena.materialize(0U, raw, scale_1x);
  const auto warm1 = arena.materialize(1U, raw, scale_10x);
  const auto warm2 = arena.materialize(2U, raw, scale_100x);
  REQUIRE(warm0.size() == kCount);
  REQUIRE(warm1.size() == kCount);
  REQUIRE(warm2.size() == kCount);
  REQUIRE(reinterpret_cast<std::uintptr_t>(warm0.data()) % 64U == 0U);
  REQUIRE(reinterpret_cast<std::uintptr_t>(warm1.data()) % 64U == 0U);
  REQUIRE(reinterpret_cast<std::uintptr_t>(warm2.data()) % 64U == 0U);

  // Verify exact conversion accuracy on representative samples.
  REQUIRE(warm0[0] == Catch::Approx((-256.0 * 0.001) + 0.125).margin(1e-6));
  REQUIRE(warm0[256] == Catch::Approx(0.125).margin(1e-6));
  REQUIRE(warm1[300] == Catch::Approx((44.0 * 0.01) - 1.5).margin(1e-5));
  REQUIRE(warm2[511] == Catch::Approx((255.0 * 0.1) + 2.25).margin(1e-4));

  const std::size_t cap0 = arena.slot_capacity(0U);
  REQUIRE(cap0 >= kCount);

  // Subsequent clear_all() + materialize() calls must allocate ZERO bytes.
  {
    ScopedAllocGuard guard;
    for (int iter = 0; iter < 8; ++iter) {
      arena.clear_all();
      REQUIRE_FALSE(arena.is_materialized(0U));
      REQUIRE(arena.slot_capacity(0U) == cap0);

      const auto s0 = arena.materialize(0U, raw, scale_1x);
      const auto s1 = arena.materialize(1U, raw, scale_10x);
      const auto s2 = arena.materialize(2U, raw, scale_100x);
      REQUIRE(s0.size() == kCount);
      REQUIRE(s1.size() == kCount);
      REQUIRE(s2.size() == kCount);
      REQUIRE(arena.is_materialized(0U));
      REQUIRE(s0[256] == Catch::Approx(0.125).margin(1e-6));
    }
    REQUIRE(guard.count() == 0U);
  }

  arena.release_all();
  REQUIRE(arena.slot_capacity(0U) == 0U);
}

TEST_CASE(
    "PluginLogicSource iterates digital D0..D15 and Schmitt analog with 0 "
    "allocs",
    "[analysis][logic]") {
  std::shared_ptr<SyntheticBacking> owner;
  const CaptureViewRef view =
      make_synthetic_capture_view("cap-logic-1", 40, owner, 100, 5.0);
  auto ctx = PluginExecutionContext::for_full_capture(view);

  // 1. Hardware digital pin D0 (PORT0 bit 0): toggles at
  // 4,8,12,16,20,24,28,32,36
  auto d0_res = ctx.make_logic_source(LogicSourceSpec{
      .kind = LogicSourceKind::DigitalPin,
      .digital_pin = 0,
  });
  REQUIRE(d0_res.has_value());
  REQUIRE(d0_res->kind() == LogicSourceKind::DigitalPin);
  REQUIRE(d0_res->sample_count() == 40U);
  REQUIRE_FALSE(d0_res->initial_level());

  {
    ScopedAllocGuard guard;
    std::size_t edge_count = 0U;
    std::size_t first_idx = 0U;
    std::int64_t first_ts = 0;
    bool first_rising = false;
    d0_res->for_each_edge([&](const LogicEdge& edge) {
      if (edge_count == 0U) {
        first_idx = edge.sample_index;
        first_ts = edge.timestamp_ns;
        first_rising = edge.rising;
      }
      ++edge_count;
    });
    REQUIRE(edge_count == 9U);
    REQUIRE(first_idx == 4U);
    REQUIRE(first_ts == 120);
    REQUIRE(first_rising);

    LogicEdge pull{};
    d0_res->reset_cursor();
    std::size_t pull_count = 0U;
    while (d0_res->next_edge(pull)) {
      ++pull_count;
    }
    REQUIRE(pull_count == 9U);
    REQUIRE(d0_res->level_at(4U));
    REQUIRE_FALSE(d0_res->level_at(8U));
    REQUIRE(guard.count() == 0U);
  }

  // Missing PORT1 pin D8 -> MissingInputChannel
  auto d8_res = ctx.make_logic_source(LogicSourceSpec{
      .kind = LogicSourceKind::DigitalPin,
      .digital_pin = 8,
  });
  REQUIRE_FALSE(d8_res.has_value());
  REQUIRE(d8_res.error().code == AnalysisErrorCode::MissingInputChannel);

  // 2. Analog int16_t Schmitt trigger over Channel A (+1.0 V / -1.0 V)
  auto analog_res = ctx.make_logic_source(LogicSourceSpec{
      .kind = LogicSourceKind::AnalogSchmitt,
      .analog_channel = kChannelA,
      .v_low = -0.5,
      .v_high = 0.5,
  });
  REQUIRE(analog_res.has_value());
  REQUIRE(analog_res->initial_level());

  {
    ScopedAllocGuard guard;
    std::size_t analog_edges = 0U;
    analog_res->for_each_edge([&](const LogicEdge& /*e*/) { ++analog_edges; });
    REQUIRE(analog_edges == 3U);  // edges at 10 (fall), 20 (rise), 30 (fall)
    REQUIRE(guard.count() == 0U);
  }

  // 3. Float Schmitt trigger with hysteresis + NaN immunity
  const std::array<float, 8> float_wave = {
      0.0F, 1.2F, 2.5F, std::numeric_limits<float>::quiet_NaN(),
      1.0F, 0.5F, 1.5F, 2.2F};
  auto float_res = ctx.make_logic_source(float_wave, 0.8, 2.0);
  REQUIRE(float_res.has_value());
  {
    ScopedAllocGuard guard;
    std::array<LogicEdge, 4> edges{};
    std::size_t n_edges = 0U;
    float_res->for_each_edge([&](const LogicEdge& edge) {
      if (n_edges < edges.size()) {
        edges[n_edges] = edge;
      }
      ++n_edges;
    });
    REQUIRE(n_edges == 3U);
    REQUIRE(edges[0].sample_index == 2U);
    REQUIRE(edges[0].rising);
    REQUIRE(edges[1].sample_index == 5U);
    REQUIRE_FALSE(edges[1].rising);
    REQUIRE(edges[2].sample_index == 7U);
    REQUIRE(edges[2].rising);
    REQUIRE(guard.count() == 0U);
  }

  // Invalid Schmitt thresholds (v_low >= v_high) -> InvalidPluginParams
  auto bad_thresh = ctx.make_logic_source(float_wave, 2.0, 1.0);
  REQUIRE_FALSE(bad_thresh.has_value());
  REQUIRE(bad_thresh.error().code == AnalysisErrorCode::InvalidPluginParams);
}

TEST_CASE(
    "PluginRegistry enforces two-level opt-in and minimal preset behavior",
    "[analysis][registry]") {
  PluginRegistry reg;
  ws::systems::analysis::detail::register_builtin_plugins(reg);

#if !SCOPED_PLUGIN_ENABLED_BASIC_VOLTAGE &&                                    \
    !SCOPED_PLUGIN_ENABLED_TIMING_EDGES &&                                     \
    !SCOPED_PLUGIN_ENABLED_GPIO_EVENTS &&                                      \
    !SCOPED_PLUGIN_ENABLED_DIFF_CHANNEL &&                                     \
    !SCOPED_PLUGIN_ENABLED_DECODE_UART && !SCOPED_PLUGIN_ENABLED_DECODE_SPI && \
    !SCOPED_PLUGIN_ENABLED_DECODE_CAN
  // Minimal preset (SCOPED_ENABLE_PLUGINS=OFF): 0 built-in plugins compiled.
  REQUIRE(ws::kEnabledPluginCount == 0U);
  REQUIRE(reg.compiled_count() == 0U);
  auto missing = reg.resolve_for_execution("basic_voltage");
  REQUIRE_FALSE(missing.has_value());
  REQUIRE(missing.error().code == AnalysisErrorCode::PluginNotFound);
#endif

  // Register custom plugins and verify duplicate/null rejection + sorting.
  auto p_b = std::make_shared<TestMeasurementPlugin>("z_plugin");
  auto p_a = std::make_shared<TestMeasurementPlugin>("a_plugin");
  REQUIRE_FALSE(reg.register_plugin(nullptr));
  REQUIRE(reg.register_plugin(p_b));
  REQUIRE(reg.register_plugin(p_a));
  REQUIRE_FALSE(reg.register_plugin(p_a));

  // Compiled but not yet enabled -> PluginDisabled.
  auto dis = reg.resolve_for_execution("a_plugin");
  REQUIRE_FALSE(dis.has_value());
  REQUIRE(dis.error().code == AnalysisErrorCode::PluginDisabled);

  // Unknown plugin -> PluginNotFound.
  auto unk = reg.resolve_for_execution("does_not_exist");
  REQUIRE_FALSE(unk.has_value());
  REQUIRE(unk.error().code == AnalysisErrorCode::PluginNotFound);

  // Enable only a_plugin -> list_descriptors() sorted and reflects flags.
  reg.set_enabled_plugins({"a_plugin"});
  auto ok = reg.resolve_for_execution("a_plugin");
  REQUIRE(ok.has_value());
  REQUIRE(ok->get() == p_a.get());

  auto still_disabled = reg.resolve_for_execution("z_plugin");
  REQUIRE_FALSE(still_disabled.has_value());
  REQUIRE(still_disabled.error().code == AnalysisErrorCode::PluginDisabled);

  const auto descs = reg.list_descriptors();
  REQUIRE(descs.size() >= 2U);
  const auto it_a = std::ranges::find_if(
      descs, [](const PluginDescriptor& d) { return d.id == "a_plugin"; });
  const auto it_z = std::ranges::find_if(
      descs, [](const PluginDescriptor& d) { return d.id == "z_plugin"; });
  REQUIRE(it_a != descs.end());
  REQUIRE(it_z != descs.end());
  REQUIRE(it_a < it_z);
  REQUIRE(it_a->compiled);
  REQUIRE(it_a->enabled);
  REQUIRE(it_z->compiled);
  REQUIRE_FALSE(it_z->enabled);
}

TEST_CASE(
    "AnalysisSystem exercises all 6 AnalysisErrorCodes, upstream errors, "
    "slicing, and events",
    "[analysis][system]") {
  ws::Bus bus;
  MockAcquisitionResponder mock_acq(bus);
  std::shared_ptr<SyntheticBacking> backing_owner;
  mock_acq.add_capture("cap-1", make_synthetic_capture_view(
                                    "cap-1", 100, backing_owner, -500, 10.0));
  mock_acq.start();

  EventCollector<AnalysisCompleted> completed_events;
  EventCollector<ConfigRejected> rejected_events;
  auto obs_ep = bus.create_endpoint(ws::EndpointConfig{
      .name = "test_observer",
      .queue_capacity = 64,
      .overflow_policy = ws::OverflowPolicy::DropOldest,
  });
  REQUIRE(obs_ep.has_value());
  auto sub_done = bus.subscribe<AnalysisCompleted>(
      *obs_ep, [&](const ws::EventEnvelope<AnalysisCompleted>& env) {
        completed_events.push(env);
      });
  auto sub_rej = bus.subscribe<ConfigRejected>(
      *obs_ep, [&](const ws::EventEnvelope<ConfigRejected>& env) {
        rejected_events.push(env);
      });
  REQUIRE(sub_done.has_value());
  REQUIRE(sub_rej.has_value());
  REQUIRE((*obs_ep)->start_worker().has_value());

  auto gate = std::make_shared<BlockingGate>();
  AnalysisSystemOptions opts;
  opts.max_queue_depth = 1U;
  opts.extra_plugins = {
      std::make_shared<TestMeasurementPlugin>("test_voltage"),
      std::make_shared<TestMeasurementPlugin>("disabled_plugin"),
      std::make_shared<TestMathPlugin>(),
      std::make_shared<TestDecoderPlugin>(),
      std::make_shared<BlockingMeasurementPlugin>(gate),
  };

  AnalysisSystem analysis(bus, std::move(opts));
  REQUIRE(analysis.name() == "analysis");
  REQUIRE(analysis.version() == "0.1.0");
  REQUIRE(analysis.health().state == Health::Stopped);

  // Start before initialize -> InvalidState.
  const auto pre_start = analysis.start();
  REQUIRE_FALSE(pre_start.has_value());
  REQUIRE(pre_start.error().code == SystemErrorCode::InvalidState);

  // Invalid startup override emits ConfigRejected and returns InitFailed.
  const auto bad_init = analysis.initialize(
      default_analysis_config_path(), R"({"max_decoded_frames_per_call":0})");
  REQUIRE_FALSE(bad_init.has_value());
  REQUIRE(bad_init.error().code == SystemErrorCode::InitFailed);
  REQUIRE(analysis.health().state == Health::Failed);
  REQUIRE(rejected_events.wait_for_count(1U));
  rejected_events.clear();

  // Valid initialization enabling test plugins (intentionally omitting
  // disabled_plugin).
  const auto init_ok = analysis.initialize(
      default_analysis_config_path(),
      R"({"enabled_plugins":["test_voltage","test_diff","test_decoder","test_blocking"],"max_decoded_frames_per_call":5})");
  REQUIRE(init_ok.has_value());
  REQUIRE(analysis.settings().max_decoded_frames_per_call == 5U);
  REQUIRE(analysis.start().has_value());
  REQUIRE(analysis.health().is_healthy());

  // ListPlugins over ws::Bus.
  auto list_res = bus.send_request<ListPlugins::Response>(
      ListPlugins{}, {}, std::chrono::milliseconds{2000});
  REQUIRE(list_res.has_value());
  REQUIRE(list_res->size() >= 5U);

  // 1. PluginNotFound (must fail BEFORE querying AcquisitionSystem).
  const std::size_t acq_before_not_found = mock_acq.request_count();
  auto err_not_found =
      run_analysis_sync(bus, RunAnalysis{.request = AnalyzeRequest{
                                             .capture_id = "cap-1",
                                             .plugin = "nonexistent_plugin",
                                         }});
  REQUIRE_FALSE(err_not_found.has_value());
  REQUIRE_FALSE(err_not_found.error().is_upstream_error());
  REQUIRE(err_not_found.error().error.code ==
          AnalysisErrorCode::PluginNotFound);
  REQUIRE(err_not_found.error().wire_code() == "PluginNotFound");
  REQUIRE(mock_acq.request_count() == acq_before_not_found);

  // 2. PluginDisabled (compiled but excluded from runtime allowlist; must fail
  //    BEFORE querying AcquisitionSystem).
  const std::size_t acq_before_disabled = mock_acq.request_count();
  auto err_disabled =
      run_analysis_sync(bus, RunAnalysis{.request = AnalyzeRequest{
                                             .capture_id = "cap-1",
                                             .plugin = "disabled_plugin",
                                         }});
  REQUIRE_FALSE(err_disabled.has_value());
  REQUIRE_FALSE(err_disabled.error().is_upstream_error());
  REQUIRE(err_disabled.error().error.code == AnalysisErrorCode::PluginDisabled);
  REQUIRE(err_disabled.error().wire_code() == "PluginDisabled");
  REQUIRE(mock_acq.request_count() == acq_before_disabled);

  // 3. InvalidPluginParams (malformed JSON, non-object JSON, and invalid param
  //    rejected by plugin).
  auto err_bad_json =
      run_analysis_sync(bus, RunAnalysis{.request = AnalyzeRequest{
                                             .capture_id = "cap-1",
                                             .plugin = "test_voltage",
                                             .params_json = "{not-valid-json",
                                         }});
  REQUIRE_FALSE(err_bad_json.has_value());
  REQUIRE(err_bad_json.error().error.code ==
          AnalysisErrorCode::InvalidPluginParams);

  auto err_non_obj =
      run_analysis_sync(bus, RunAnalysis{.request = AnalyzeRequest{
                                             .capture_id = "cap-1",
                                             .plugin = "test_voltage",
                                             .params_json = "[1,2,3]",
                                         }});
  REQUIRE_FALSE(err_non_obj.has_value());
  REQUIRE(err_non_obj.error().error.code ==
          AnalysisErrorCode::InvalidPluginParams);

  auto err_bad_channel = run_analysis_sync(
      bus, RunAnalysis{.request = AnalyzeRequest{
                           .capture_id = "cap-1",
                           .plugin = "test_voltage",
                           .params_json = R"({"channel":"Z"})",
                       }});
  REQUIRE_FALSE(err_bad_channel.has_value());
  REQUIRE(err_bad_channel.error().error.code ==
          AnalysisErrorCode::InvalidPluginParams);

  // 4. MissingInputChannel (analog channel D absent; digital PORT1 absent).
  auto err_missing_analog = run_analysis_sync(
      bus, RunAnalysis{.request = AnalyzeRequest{
                           .capture_id = "cap-1",
                           .plugin = "test_voltage",
                           .params_json = R"({"channel":"D"})",
                       }});
  REQUIRE_FALSE(err_missing_analog.has_value());
  REQUIRE(err_missing_analog.error().error.code ==
          AnalysisErrorCode::MissingInputChannel);

  auto err_missing_port =
      run_analysis_sync(bus, RunAnalysis{.request = AnalyzeRequest{
                                             .capture_id = "cap-1",
                                             .plugin = "test_decoder",
                                             .params_json = R"({"port":1})",
                                         }});
  REQUIRE_FALSE(err_missing_port.has_value());
  REQUIRE(err_missing_port.error().error.code ==
          AnalysisErrorCode::MissingInputChannel);

  // 5. PluginExecutionFailed (returned error + caught thrown exception).
  auto err_exec_fail =
      run_analysis_sync(bus, RunAnalysis{.request = AnalyzeRequest{
                                             .capture_id = "cap-1",
                                             .plugin = "test_voltage",
                                             .params_json = R"({"fail":true})",
                                         }});
  REQUIRE_FALSE(err_exec_fail.has_value());
  REQUIRE(err_exec_fail.error().error.code ==
          AnalysisErrorCode::PluginExecutionFailed);

  auto err_exec_throw =
      run_analysis_sync(bus, RunAnalysis{.request = AnalyzeRequest{
                                             .capture_id = "cap-1",
                                             .plugin = "test_voltage",
                                             .params_json = R"({"throw":true})",
                                         }});
  REQUIRE_FALSE(err_exec_throw.has_value());
  REQUIRE(err_exec_throw.error().error.code ==
          AnalysisErrorCode::PluginExecutionFailed);

  // Upstream AcquisitionSystem error preservation (CaptureNotFound &
  // InvalidCaptureId & InvalidViewport) + INT64_MIN/INT64_MAX UBSan test.
  auto err_cap_not_found =
      run_analysis_sync(bus, RunAnalysis{.request = AnalyzeRequest{
                                             .capture_id = "cap-missing-404",
                                             .plugin = "test_voltage",
                                         }});
  REQUIRE_FALSE(err_cap_not_found.has_value());
  REQUIRE(err_cap_not_found.error().is_upstream_error());
  REQUIRE(err_cap_not_found.error().wire_domain() == "acquisition");
  REQUIRE(err_cap_not_found.error().wire_code() == "CaptureNotFound");

  auto err_bad_cap_id =
      run_analysis_sync(bus, RunAnalysis{.request = AnalyzeRequest{
                                             .capture_id = "../etc/passwd",
                                             .plugin = "test_voltage",
                                         }});
  REQUIRE_FALSE(err_bad_cap_id.has_value());
  REQUIRE(err_bad_cap_id.error().is_upstream_error());
  REQUIRE(err_bad_cap_id.error().wire_domain() == "acquisition");
  REQUIRE(err_bad_cap_id.error().wire_code() == "InvalidCaptureId");

  auto err_rev_viewport =
      run_analysis_sync(bus, RunAnalysis{.request = AnalyzeRequest{
                                             .capture_id = "cap-1",
                                             .plugin = "test_voltage",
                                             .t_start_ns = 100,
                                             .t_end_ns = 100,
                                         }});
  REQUIRE_FALSE(err_rev_viewport.has_value());
  REQUIRE(err_rev_viewport.error().is_upstream_error());
  REQUIRE(err_rev_viewport.error().wire_domain() == "acquisition");
  REQUIRE(err_rev_viewport.error().wire_code() == "InvalidViewport");

  // Extreme INT64_MIN / INT64_MAX viewport must clamp safely without signed
  // int64_t overflow UB.
  ws::CommandOptions corr_opts;
  corr_opts.correlation_id = 777ULL;
  auto extreme_ok = run_analysis_sync(
      bus,
      RunAnalysis{
          .request =
              AnalyzeRequest{
                  .capture_id = "cap-1",
                  .plugin = "test_voltage",
                  .params_json = R"({"channel":"A"})",
                  .t_start_ns = std::numeric_limits<std::int64_t>::min(),
                  .t_end_ns = std::numeric_limits<std::int64_t>::max(),
              }},
      std::chrono::milliseconds{5000}, corr_opts);
  REQUIRE(extreme_ok.has_value());
  REQUIRE(extreme_ok->kind == PluginKind::Measurement);
  REQUIRE(extreme_ok->duration_us >= 0.0);
  const auto extreme_json =
      nlohmann::json::parse(extreme_ok->measurements_json);
  REQUIRE(extreme_json["sample_count"] == 100);
  REQUIRE(extreme_json["v_min"].get<double>() ==
          Catch::Approx(-1.0).margin(1e-5));
  REQUIRE(extreme_json["v_max"].get<double>() ==
          Catch::Approx(1.0).margin(1e-5));

  // Verify CaptureViewRef pin was released promptly (only backing_owner +
  // mock_acq map hold refs == 2).
  REQUIRE(backing_owner.use_count() == 2);

  // Verify AnalysisCompleted event & correlation_id propagation.
  REQUIRE(completed_events.wait_for_count(1U));
  {
    const auto evs = completed_events.snapshot();
    REQUIRE(evs.back().meta.source == "analysis");
    REQUIRE(evs.back().meta.correlation_id == 777ULL);
    REQUIRE(evs.back().payload.capture_id == "cap-1");
    REQUIRE(evs.back().payload.plugin == "test_voltage");
    REQUIRE(evs.back().payload.kind == PluginKind::Measurement);
    // The resolved window of the capture, and no label when none was sent.
    REQUIRE(evs.back().payload.t_start_ns == -500);
    REQUIRE(evs.back().payload.t_end_ns == 490);
    REQUIRE(evs.back().payload.channels == std::vector<std::string>{"A"});
    REQUIRE_FALSE(evs.back().payload.source.has_value());
  }

  // Sub-slice execution [-400, -300] ns => samples [10..20] (11 samples).
  auto sub_ok = run_analysis_sync(
      bus, RunAnalysis{.request = AnalyzeRequest{
                           .capture_id = "cap-1",
                           .plugin = "test_voltage",
                           .params_json = R"({"channel":"A"})",
                           .t_start_ns = -400,
                           .t_end_ns = -300,
                           .source = ws::RequestSource::Agent,
                       }});
  REQUIRE(sub_ok.has_value());
  REQUIRE(completed_events.wait_for_count(2U));
  {
    const auto evs = completed_events.snapshot();
    REQUIRE(evs.back().payload.t_start_ns == -400);
    REQUIRE(evs.back().payload.t_end_ns == -300);
    REQUIRE(evs.back().payload.source == ws::RequestSource::Agent);
  }
  const auto sub_json = nlohmann::json::parse(sub_ok->measurements_json);
  REQUIRE(sub_json["slice_start_index"] == 10);
  REQUIRE(sub_json["sample_count"] == 11);
  REQUIRE(sub_json["slice_t_start_ns"] == -400);
  REQUIRE(sub_json["slice_t_end_ns"] == -300);

  // Math plugin execution (IMathPlugin -> MathChannelOutput).
  auto math_ok = run_analysis_sync(bus, RunAnalysis{.request = AnalyzeRequest{
                                                        .capture_id = "cap-1",
                                                        .plugin = "test_diff",
                                                    }});
  REQUIRE(math_ok.has_value());
  REQUIRE(math_ok->kind == PluginKind::Math);
  REQUIRE(math_ok->math_output.has_value());
  if (math_ok->math_output.has_value()) {
    const auto& math_out = *math_ok->math_output;
    REQUIRE(math_out.channel_name == "MATH:A-B");
    REQUIRE(math_out.samples.size() == 100U);
    // Sample 0: A = +1.0 V, B = 0*0.01 + 0.5 = 0.5 V -> diff = 0.5 V
    REQUIRE(math_out.samples[0] == Catch::Approx(0.5F).margin(1e-5));
  }

  // Decoder truncation at max_decoded_frames_per_call == 5.
  auto dec_trunc = run_analysis_sync(
      bus, RunAnalysis{.request = AnalyzeRequest{
                           .capture_id = "cap-1",
                           .plugin = "test_decoder",
                           .params_json = R"({"emit_count":12,"port":0})",
                       }});
  REQUIRE(dec_trunc.has_value());
  REQUIRE(dec_trunc->kind == PluginKind::Decoder);
  REQUIRE(dec_trunc->packets.size() == 5U);
  REQUIRE_FALSE(dec_trunc->warnings.empty());

  // 6. QueueFull: saturate analysis.work (max_queue_depth = 1 -> 1 running + 1
  //    queued; launching 3 concurrent callers guarantees >= 2 immediate
  //    QueueFull rejections with zero timing races).
  auto f1 = std::async(std::launch::async, [&]() {
    return run_analysis_sync(bus,
                             RunAnalysis{.request =
                                             AnalyzeRequest{
                                                 .capture_id = "cap-1",
                                                 .plugin = "test_blocking",
                                             }},
                             std::chrono::milliseconds{5000});
  });
  gate->wait_entered();

  std::mutex qf_mutex;
  std::condition_variable qf_cv;
  std::size_t qf_seen = 0U;
  std::vector<std::future<AnalyzeOutcome<AnalyzeResult>>> contenders;
  contenders.reserve(3U);
  for (int i = 0; i < 3; ++i) {
    contenders.push_back(std::async(std::launch::async, [&]() {
      auto res = run_analysis_sync(bus,
                                   RunAnalysis{.request =
                                                   AnalyzeRequest{
                                                       .capture_id = "cap-1",
                                                       .plugin = "test_voltage",
                                                   }},
                                   std::chrono::milliseconds{5000});
      if (!res.has_value() &&
          res.error().error.code == AnalysisErrorCode::QueueFull) {
        {
          std::scoped_lock lk(qf_mutex);
          ++qf_seen;
        }
        qf_cv.notify_all();
      }
      return res;
    }));
  }

  {
    std::unique_lock lk(qf_mutex);
    REQUIRE(qf_cv.wait_for(lk, std::chrono::milliseconds{2000},
                           [&]() { return qf_seen >= 2U; }));
  }
  gate->release();

  REQUIRE(f1.get().has_value());
  std::size_t ok_count = 0U;
  std::size_t qf_count = 0U;
  for (auto& fut : contenders) {
    auto res = fut.get();
    if (res.has_value()) {
      ++ok_count;
    } else {
      REQUIRE_FALSE(res.error().is_upstream_error());
      REQUIRE(res.error().error.code == AnalysisErrorCode::QueueFull);
      REQUIRE(res.error().wire_code() == "QueueFull");
      ++qf_count;
    }
  }
  REQUIRE(ok_count == 1U);
  REQUIRE(qf_count == 2U);

  // Clean teardown.
  sub_done->unsubscribe();
  sub_rej->unsubscribe();
  REQUIRE((*obs_ep)->stop_and_drain().has_value());
  REQUIRE(analysis.stop().has_value());
  REQUIRE(analysis.stop().has_value());  // idempotent
  REQUIRE(analysis.health().state == Health::Stopped);
  mock_acq.stop();
  REQUIRE(bus.stop_and_drain().has_value());
}

TEST_CASE(
    "AnalysisSystem hot-reloads enabled_plugins and "
    "max_decoded_frames_per_call atomically",
    "[analysis][hot_reload]") {
  ws::Bus bus;
  MockAcquisitionResponder mock_acq(bus);
  std::shared_ptr<SyntheticBacking> backing_owner;
  mock_acq.add_capture(
      "cap-hr", make_synthetic_capture_view("cap-hr", 64, backing_owner));
  mock_acq.start();

  EventCollector<ConfigRejected> rejected_events;
  auto obs_ep = bus.create_endpoint(ws::EndpointConfig{
      .name = "hr_observer",
      .queue_capacity = 32,
      .overflow_policy = ws::OverflowPolicy::DropOldest,
  });
  REQUIRE(obs_ep.has_value());
  auto sub_rej = bus.subscribe<ConfigRejected>(
      *obs_ep, [&](const ws::EventEnvelope<ConfigRejected>& env) {
        rejected_events.push(env);
      });
  REQUIRE(sub_rej.has_value());
  REQUIRE((*obs_ep)->start_worker().has_value());

  AnalysisSystemOptions opts;
  opts.extra_plugins = {
      std::make_shared<TestMeasurementPlugin>("hot_plugin"),
      std::make_shared<TestDecoderPlugin>(),
  };
  AnalysisSystem analysis(bus, std::move(opts));
  REQUIRE(
      analysis
          .initialize(
              default_analysis_config_path(),
              R"({"enabled_plugins":["test_decoder"],"max_decoded_frames_per_call":2})")
          .has_value());
  REQUIRE(analysis.start().has_value());

  // Initially hot_plugin is disabled.
  auto before = run_analysis_sync(bus, RunAnalysis{.request = AnalyzeRequest{
                                                       .capture_id = "cap-hr",
                                                       .plugin = "hot_plugin",
                                                   }});
  REQUIRE_FALSE(before.has_value());
  REQUIRE(before.error().error.code == AnalysisErrorCode::PluginDisabled);

  // Invalid atomic batch (valid enabled_plugins + invalid max_decoded_frames):
  // MUST reject completely with ConfigRejected and zero partial mutation!
  REQUIRE(
      bus
          .publish(ConfigChanged{
              .target = ConfigTarget::System,
              .system = "analysis",
              .diffs =
                  {
                      ConfigFieldDiff{
                          .system = "analysis",
                          .field_path = "enabled_plugins",
                          .old_value_json = R"(["test_decoder"])",
                          .new_value_json = R"(["test_decoder","hot_plugin"])",
                          .requires_restart = false,
                      },
                      ConfigFieldDiff{
                          .system = "analysis",
                          .field_path = "max_decoded_frames_per_call",
                          .old_value_json = "2",
                          .new_value_json = "2000000",
                          .requires_restart = false,
                      },
                  },
              .revision = 1,
          })
          .has_value());
  REQUIRE(rejected_events.wait_for_count(1U));
  {
    const auto rejs = rejected_events.snapshot();
    REQUIRE(rejs[0].payload.system == "analysis");
    REQUIRE(rejs[0].payload.field_path ==
            "analysis.max_decoded_frames_per_call");
  }
  // hot_plugin MUST still be disabled (atomic rollback).
  auto still_dis =
      run_analysis_sync(bus, RunAnalysis{.request = AnalyzeRequest{
                                             .capture_id = "cap-hr",
                                             .plugin = "hot_plugin",
                                         }});
  REQUIRE_FALSE(still_dis.has_value());
  REQUIRE(still_dis.error().error.code == AnalysisErrorCode::PluginDisabled);
  REQUIRE(analysis.settings().max_decoded_frames_per_call == 2U);

  // Valid hot-reload enables hot_plugin and raises max_decoded_frames_per_call
  // to 8.
  REQUIRE(
      bus
          .publish(ConfigChanged{
              .target = ConfigTarget::System,
              .system = "analysis",
              .diffs =
                  {
                      ConfigFieldDiff{
                          .system = "analysis",
                          .field_path = "enabled_plugins",
                          .old_value_json = R"(["test_decoder"])",
                          .new_value_json = R"(["test_decoder","hot_plugin"])",
                          .requires_restart = false,
                      },
                      ConfigFieldDiff{
                          .system = "analysis",
                          .field_path = "max_decoded_frames_per_call",
                          .old_value_json = "2",
                          .new_value_json = "8",
                          .requires_restart = false,
                      },
                  },
              .revision = 2,
          })
          .has_value());

  // Synchronize through analysis.control with a ListPlugins request (FIFO).
  auto synced = bus.send_request<ListPlugins::Response>(
      ListPlugins{}, {}, std::chrono::milliseconds{2000});
  REQUIRE(synced.has_value());
  REQUIRE(analysis.settings().max_decoded_frames_per_call == 8U);

  auto enabled_now =
      run_analysis_sync(bus, RunAnalysis{.request = AnalyzeRequest{
                                             .capture_id = "cap-hr",
                                             .plugin = "hot_plugin",
                                         }});
  REQUIRE(enabled_now.has_value());

  auto dec_after = run_analysis_sync(
      bus, RunAnalysis{.request = AnalyzeRequest{
                           .capture_id = "cap-hr",
                           .plugin = "test_decoder",
                           .params_json = R"({"emit_count":10,"port":0})",
                       }});
  REQUIRE(dec_after.has_value());
  REQUIRE(dec_after->packets.size() == 8U);

  sub_rej->unsubscribe();
  REQUIRE((*obs_ep)->stop_and_drain().has_value());
  REQUIRE(analysis.stop().has_value());
  mock_acq.stop();
  REQUIRE(bus.stop_and_drain().has_value());
}

TEST_CASE(
    "AnalysisSystem handles concurrent ListPlugins, RunAnalysis, and "
    "ConfigChanged under TSan",
    "[analysis][concurrency]") {
  ws::Bus bus;
  MockAcquisitionResponder mock_acq(bus);
  std::shared_ptr<SyntheticBacking> backing_owner;
  mock_acq.add_capture(
      "cap-tsan", make_synthetic_capture_view("cap-tsan", 128, backing_owner));
  mock_acq.start();

  AnalysisSystemOptions opts;
  opts.max_queue_depth = 64U;
  opts.extra_plugins = {
      std::make_shared<TestMeasurementPlugin>("test_voltage"),
      std::make_shared<TestMathPlugin>(),
      std::make_shared<TestDecoderPlugin>(),
  };
  AnalysisSystem analysis(bus, std::move(opts));
  REQUIRE(
      analysis
          .initialize(
              default_analysis_config_path(),
              R"({"enabled_plugins":["test_voltage","test_diff","test_decoder"]})")
          .has_value());
  REQUIRE(analysis.start().has_value());

  std::atomic<bool> stop_flag{false};
  std::atomic<std::size_t> completed_calls{0};
  // Catch2 assertions are not thread-safe, so threads record failures here.
  std::atomic<std::size_t> failed_lists{0};
  std::atomic<std::size_t> unexpected_errors{0};

  std::thread reader([&]() {
    while (!stop_flag.load(std::memory_order_acquire)) {
      const auto listed = analysis.list_plugins();
      (void)listed.size();
      auto bus_list = bus.send_request<ListPlugins::Response>(
          ListPlugins{}, {}, std::chrono::milliseconds{2000});
      if (!bus_list.has_value()) {
        failed_lists.fetch_add(1U, std::memory_order_relaxed);
      }
    }
  });

  std::thread reloader([&]() {
    for (int i = 0; i < 15; ++i) {
      const std::string list_json =
          (i % 2 == 0) ? R"(["test_voltage","test_diff","test_decoder"])"
                       : R"(["test_voltage","test_diff"])";
      const auto pub_res = bus.publish(ConfigChanged{
          .target = ConfigTarget::System,
          .system = "analysis",
          .diffs = {ConfigFieldDiff{
              .system = "analysis",
              .field_path = "enabled_plugins",
              .old_value_json = "[]",
              .new_value_json = list_json,
              .requires_restart = false,
          }},
          .revision = static_cast<std::uint64_t>(i + 1),
      });
      if (!pub_res.has_value()) {
        (void)pub_res.error().code;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds{2});
    }
  });

  constexpr std::array<std::string_view, 3> kWorkerPlugins = {
      "test_voltage", "test_diff", "test_decoder"};
  std::vector<std::thread> workers;
  workers.reserve(3U);
  for (std::size_t w = 0; w < 3U; ++w) {
    workers.emplace_back([&, w]() {
      const std::string plugin(kWorkerPlugins[w]);
      for (int i = 0; i < 12; ++i) {
        auto res =
            run_analysis_sync(bus,
                              RunAnalysis{.request =
                                              AnalyzeRequest{
                                                  .capture_id = "cap-tsan",
                                                  .plugin = plugin,
                                              }},
                              std::chrono::milliseconds{5000});
        // test_decoder may transiently observe PluginDisabled during reload.
        if (!res.has_value() &&
            (plugin != "test_decoder" ||
             res.error().error.code != AnalysisErrorCode::PluginDisabled)) {
          unexpected_errors.fetch_add(1U, std::memory_order_relaxed);
        }
        completed_calls.fetch_add(1U, std::memory_order_relaxed);
      }
    });
  }

  for (auto& t : workers) {
    t.join();
  }
  reloader.join();
  stop_flag.store(true, std::memory_order_release);
  reader.join();

  REQUIRE(completed_calls.load(std::memory_order_acquire) == 36U);
  REQUIRE(failed_lists.load(std::memory_order_relaxed) == 0U);
  REQUIRE(unexpected_errors.load(std::memory_order_relaxed) == 0U);
  REQUIRE(analysis.stop().has_value());
  mock_acq.stop();
  REQUIRE(bus.stop_and_drain().has_value());
}

TEST_CASE("AnalysisSystem default max_queue_depth and tier1_overrides_json",
          "[analysis][config]") {
  // Default max_queue_depth aligns with spec-mandated 32.
  REQUIRE(AnalysisSystemOptions{}.max_queue_depth == 32U);

  ws::Bus bus;
  EventCollector<ConfigRejected> rejected_events;
  auto obs_ep = bus.create_endpoint(ws::EndpointConfig{
      .name = "analysis_cfg_observer",
      .queue_capacity = 32,
      .overflow_policy = ws::OverflowPolicy::DropOldest,
  });
  REQUIRE(obs_ep.has_value());
  auto sub_rej = bus.subscribe<ConfigRejected>(
      *obs_ep, [&](const ws::EventEnvelope<ConfigRejected>& env) {
        rejected_events.push(env);
      });
  REQUIRE(sub_rej.has_value());
  REQUIRE((*obs_ep)->start_worker().has_value());

  // 1. Invalid JSON and non-object JSON in tier1_overrides_json fail loudly
  //    with ConfigRejected + InitFailed.
  for (const std::string_view bad_tier1 :
       {std::string_view("{bad-json"),
        std::string_view("[\"not-an-object\"]")}) {
    AnalysisSystemOptions bad_opts;
    bad_opts.tier1_overrides_json = std::string(bad_tier1);
    AnalysisSystem bad_analysis(bus, std::move(bad_opts));
    const std::size_t before = rejected_events.snapshot().size();
    const auto res =
        bad_analysis.initialize(default_analysis_config_path(), "{}");
    REQUIRE_FALSE(res.has_value());
    REQUIRE(res.error().code == SystemErrorCode::InitFailed);
    REQUIRE(rejected_events.wait_for_count(before + 1U,
                                           std::chrono::milliseconds{2000}));
  }

  // 2. Valid Tier-1 overrides merge before Tier-2 user overrides.
  AnalysisSystemOptions opts;
  opts.tier1_overrides_json =
      R"({"max_decoded_frames_per_call":2500,"enabled_plugins":["basic_voltage"]})";
  AnalysisSystem analysis(bus, std::move(opts));
  REQUIRE(
      analysis
          .initialize(default_analysis_config_path(),
                      R"({"enabled_plugins":["basic_voltage","timing_edges"]})")
          .has_value());
  const auto s = analysis.settings();
  REQUIRE(s.max_decoded_frames_per_call == 2500U);
  REQUIRE(s.enabled_plugins ==
          std::vector<std::string>{"basic_voltage", "timing_edges"});

  sub_rej->unsubscribe();
  REQUIRE((*obs_ep)->stop_and_drain().has_value());
  REQUIRE(bus.stop_and_drain().has_value());
}
