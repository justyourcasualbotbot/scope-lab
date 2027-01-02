#include <systems/acquisition/acquisition_system.h>
#include <systems/acquisition/acquisition_types.h>
#include <systems/config/config_types.h>
#include <systems/hardware/hardware_types.h>
#include <unistd.h>
#include <user_types.h>
#include <ws/bus/bus.h>

#include <atomic>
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
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "details/common/error_field_path.h"
#include "details/systems/acquisition/preview_decimator_hook.h"

namespace {

using ws::systems::Health;
using ws::systems::SystemErrorCode;
using ws::systems::acquisition::AcquisitionErrorCode;
using ws::systems::acquisition::AcquisitionLimits;
using ws::systems::acquisition::AcquisitionResult;
using ws::systems::acquisition::AcquisitionSystem;
using ws::systems::acquisition::AcquisitionSystemOptions;
using ws::systems::acquisition::AgentInspectionRecorded;
using ws::systems::acquisition::CaptureError;
using ws::systems::acquisition::CaptureFailed;
using ws::systems::acquisition::CaptureListResult;
using ws::systems::acquisition::CapturePersisted;
using ws::systems::acquisition::CapturePreviewFrame;
using ws::systems::acquisition::CaptureReady;
using ws::systems::acquisition::CaptureResult;
using ws::systems::acquisition::CaptureSubmission;
using ws::systems::acquisition::CaptureSummary;
using ws::systems::acquisition::CaptureViewRef;
using ws::systems::acquisition::EnvelopePayload;
using ws::systems::acquisition::format_acquisition_error;
using ws::systems::acquisition::format_capture_error;
using ws::systems::acquisition::GetAcquisitionLimits;
using ws::systems::acquisition::GetCaptureEnvelope;
using ws::systems::acquisition::GetCaptureMetadata;
using ws::systems::acquisition::GetCaptureSlice;
using ws::systems::acquisition::GetCaptureView;
using ws::systems::acquisition::kChannelA;
using ws::systems::acquisition::kDigitalPort0;
using ws::systems::acquisition::kSlabAlignmentBytes;
using ws::systems::acquisition::ListCaptures;
using ws::systems::acquisition::OpenCaptureRawStream;
using ws::systems::acquisition::PreviewEnvelopeReady;
using ws::systems::acquisition::RawCapturePart;
using ws::systems::acquisition::RawCaptureStreamInfo;
using ws::systems::acquisition::request_capture_sync;
using ws::systems::acquisition::RequestCapture;
using ws::systems::acquisition::SliceRequest;
using ws::systems::acquisition::SliceResult;
using ws::systems::acquisition::StartPreviewStream;
using ws::systems::acquisition::StopPreviewStream;
using ws::systems::config::ConfigChanged;
using ws::systems::config::ConfigFieldDiff;
using ws::systems::config::ConfigRejected;
using ws::systems::config::ConfigTarget;
using ws::systems::hardware::AbortCapture;
using ws::systems::hardware::AcquisitionConfig;
using ws::systems::hardware::AnalogChannelId;
using ws::systems::hardware::CaptureBufferTarget;
using ws::systems::hardware::CapturedBlockMetadata;
using ws::systems::hardware::Coupling;
using ws::systems::hardware::default_acquisition_config;
using ws::systems::hardware::DigitalPortId;
using ws::systems::hardware::ExecuteBlockCapture;
using ws::systems::hardware::ExecutePreviewCapture;
using ws::systems::hardware::FlexResBits;
using ws::systems::hardware::GetHardwareStatus;
using ws::systems::hardware::HardwareChannelScale;
using ws::systems::hardware::HardwareErrorCode;
using ws::systems::hardware::HardwareResult;
using ws::systems::hardware::HardwareState;
using ws::systems::hardware::HardwareStatusSnapshot;
using ws::systems::hardware::ProbeAttenuation;

class FakeClock {
 public:
  explicit FakeClock(std::int64_t start_ns = 1'000'000'000'000LL)
      : now_ns_(start_ns) {}

  [[nodiscard]] std::chrono::steady_clock::time_point now() const noexcept {
    return std::chrono::steady_clock::time_point{
        std::chrono::nanoseconds{now_ns_.load(std::memory_order_acquire)}};
  }

  void advance_s(std::int64_t seconds) noexcept {
    now_ns_.fetch_add(seconds * 1'000'000'000LL, std::memory_order_acq_rel);
  }

  [[nodiscard]] ws::systems::acquisition::ClockNowFn fn() const {
    return [this]() { return now(); };
  }

 private:
  std::atomic<std::int64_t> now_ns_;
};

class TempDir {
 public:
  TempDir() {
    std::string tmpl =
        (std::filesystem::temp_directory_path() / "scope_lab_acq_test_XXXXXX")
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

struct AcquisitionBusObserver {
  std::shared_ptr<ws::Endpoint> endpoint;
  EventCollector<CaptureReady> capture_ready;
  EventCollector<CaptureFailed> capture_failed;
  EventCollector<CapturePersisted> capture_persisted;
  EventCollector<PreviewEnvelopeReady> preview_ready;
  EventCollector<AgentInspectionRecorded> agent_inspections;
  EventCollector<ConfigRejected> config_rejected;
  std::vector<ws::SubscriptionHandle> handles;

  explicit AcquisitionBusObserver(ws::Bus& bus) {
    auto ep = bus.create_endpoint(ws::EndpointConfig{
        .name = "acq_test_observer",
        .queue_capacity = 256,
        .overflow_policy = ws::OverflowPolicy::DropOldest,
    });
    REQUIRE(ep.has_value());
    endpoint = std::move(*ep);

    auto sub = [&](auto res) {
      REQUIRE(res.has_value());
      handles.push_back(std::move(*res));
    };
    sub(bus.subscribe<CaptureReady>(
        endpoint, [this](const CaptureReady& ev) { capture_ready.push(ev); }));
    sub(bus.subscribe<CaptureFailed>(endpoint, [this](const CaptureFailed& ev) {
      capture_failed.push(ev);
    }));
    sub(bus.subscribe<CapturePersisted>(
        endpoint,
        [this](const CapturePersisted& ev) { capture_persisted.push(ev); }));
    sub(bus.subscribe<PreviewEnvelopeReady>(
        endpoint,
        [this](const PreviewEnvelopeReady& ev) { preview_ready.push(ev); }));
    sub(bus.subscribe<AgentInspectionRecorded>(
        endpoint, [this](const AgentInspectionRecorded& ev) {
          agent_inspections.push(ev);
        }));
    sub(bus.subscribe<ConfigRejected>(
        endpoint,
        [this](const ConfigRejected& ev) { config_rejected.push(ev); }));
    REQUIRE(endpoint->start_worker().has_value());
  }

  ~AcquisitionBusObserver() {
    for (auto& h : handles) {
      h.unsubscribe();
    }
    if (endpoint) {
      const auto res = endpoint->stop_and_drain();
      if (!res.has_value()) {
        (void)res.error().code;
      }
    }
  }
};

// Lightweight mock hardware bus responder for isolated AcquisitionSystem tests.
class MockHardwareBusResponder {
 public:
  explicit MockHardwareBusResponder(ws::Bus& bus) {
    active_config_ = default_acquisition_config();
    active_config_.num_samples = 1024;
    active_config_.digital_ports[0].enabled = true;

    auto ctrl_res = bus.create_endpoint(ws::EndpointConfig{
        .name = "mock_hw.control",
        .queue_capacity = 64,
        .overflow_policy = ws::OverflowPolicy::DropOldest,
    });
    REQUIRE(ctrl_res.has_value());
    ctrl_ep_ = std::move(*ctrl_res);

    auto work_res = bus.create_endpoint(ws::EndpointConfig{
        .name = "mock_hw.work",
        .queue_capacity = 64,
        .overflow_policy = ws::OverflowPolicy::Reject,
    });
    REQUIRE(work_res.has_value());
    work_ep_ = std::move(*work_res);

    auto prv_res = bus.create_endpoint(ws::EndpointConfig{
        .name = "mock_hw.preview",
        .queue_capacity = 16,
        .overflow_policy = ws::OverflowPolicy::Reject,
    });
    REQUIRE(prv_res.has_value());
    preview_ep_ = std::move(*prv_res);

    auto h_status = bus.register_request_handler<GetHardwareStatus>(
        ctrl_ep_, [this](const GetHardwareStatus&) -> HardwareStatusSnapshot {
          std::scoped_lock lk(mutex_);
          HardwareStatusSnapshot snap;
          snap.state = HardwareState::Idle;
          snap.profile_matched = true;
          snap.variant = "5444DMSO";
          snap.config_revision = config_revision_;
          snap.active_config = active_config_;
          return snap;
        });
    REQUIRE(h_status.has_value());
    handles_.push_back(std::move(*h_status));

    auto h_abort = bus.register_command_handler<AbortCapture>(
        ctrl_ep_, [this](const AbortCapture&) {
          {
            std::scoped_lock lk(mutex_);
            abort_requested_ = true;
            abort_calls_.fetch_add(1U, std::memory_order_acq_rel);
          }
          cv_.notify_all();
        });
    REQUIRE(h_abort.has_value());
    handles_.push_back(std::move(*h_abort));

    auto h_cap = bus.register_request_handler<ExecuteBlockCapture>(
        work_ep_,
        [this](const ExecuteBlockCapture& req)
            -> HardwareResult<CapturedBlockMetadata> {
          return handle_capture(req);
        });
    REQUIRE(h_cap.has_value());
    handles_.push_back(std::move(*h_cap));

    auto h_prv = bus.register_request_handler<ExecutePreviewCapture>(
        preview_ep_,
        [this](const ExecutePreviewCapture& req)
            -> HardwareResult<CapturedBlockMetadata> {
          return handle_preview_capture(req);
        });
    REQUIRE(h_prv.has_value());
    handles_.push_back(std::move(*h_prv));

    REQUIRE(ctrl_ep_->start_worker().has_value());
    REQUIRE(work_ep_->start_worker().has_value());
    REQUIRE(preview_ep_->start_worker().has_value());
  }

  ~MockHardwareBusResponder() {
    release_block();
    for (auto& h : handles_) {
      h.unsubscribe();
    }
    if (preview_ep_) {
      const auto r = preview_ep_->stop_and_drain();
      if (!r.has_value()) {
        (void)r.error().code;
      }
    }
    if (work_ep_) {
      const auto r = work_ep_->stop_and_drain();
      if (!r.has_value()) {
        (void)r.error().code;
      }
    }
    if (ctrl_ep_) {
      const auto r = ctrl_ep_->stop_and_drain();
      if (!r.has_value()) {
        (void)r.error().code;
      }
    }
  }

  void set_inject_error(std::optional<HardwareErrorCode> err) {
    std::scoped_lock lk(mutex_);
    inject_error_ = err;
  }

  void set_block_captures(bool block) {
    {
      std::scoped_lock lk(mutex_);
      block_captures_ = block;
      if (block) {
        abort_requested_ = false;
      } else {
        in_capture_ = false;
      }
    }
    cv_.notify_all();
  }

  void release_block() { set_block_captures(false); }

  [[nodiscard]] bool wait_until_in_capture(std::chrono::milliseconds timeout) {
    std::unique_lock lk(mutex_);
    return cv_.wait_for(lk, timeout, [&]() { return in_capture_; });
  }

  [[nodiscard]] std::uint32_t capture_calls() const noexcept {
    return capture_calls_.load(std::memory_order_acquire);
  }

  [[nodiscard]] std::uint32_t preview_calls() const noexcept {
    return preview_calls_.load(std::memory_order_acquire);
  }

  [[nodiscard]] std::uint32_t abort_calls() const noexcept {
    return abort_calls_.load(std::memory_order_acquire);
  }

  [[nodiscard]] bool all_targets_64b_aligned() const noexcept {
    return all_aligned_.load(std::memory_order_acquire);
  }

 private:
  HardwareResult<CapturedBlockMetadata> fill_target_from_config(
      const CaptureBufferTarget& target, const AcquisitionConfig& cfg,
      std::uint64_t seq) {
    const auto n = static_cast<std::size_t>(cfg.num_samples);
    CapturedBlockMetadata meta;
    meta.config_revision = config_revision_;
    meta.captured_at_ns = 1'700'000'000'000'000'000ULL + (seq * 1'000'000ULL);
    meta.sample_rate_hz = cfg.sample_rate_hz;
    meta.sample_interval_ns = 1.0e9 / cfg.sample_rate_hz;
    meta.num_samples = cfg.num_samples;
    meta.trigger_index = cfg.num_samples / 4U;
    meta.t_start_ns = -static_cast<std::int64_t>(std::llround(
        static_cast<double>(meta.trigger_index) * meta.sample_interval_ns));
    meta.t_end_ns = static_cast<std::int64_t>(std::llround(
        static_cast<double>(cfg.num_samples - 1U - meta.trigger_index) *
        meta.sample_interval_ns));
    meta.resolution_bits = cfg.resolution_bits;
    meta.trigger_fired = true;

    for (const auto& ch : cfg.channels) {
      if (!ch.enabled) {
        continue;
      }
      const std::size_t idx =
          ws::systems::hardware::analog_channel_index(ch.channel);
      if (target.analog[idx].size() < n) {
        return std::unexpected(ws::make_error(HardwareErrorCode::ConfigInvalid,
                                              "Analog buffer too small",
                                              "mock_hw"));
      }
      if (reinterpret_cast<std::uintptr_t>(target.analog[idx].data()) %
              kSlabAlignmentBytes !=
          0U) {
        all_aligned_.store(false, std::memory_order_release);
      }
      for (std::size_t i = 0; i < n; ++i) {
        const auto sample = static_cast<std::int16_t>(
            -16000 +
            static_cast<int>((i * 32000U) / std::max<std::size_t>(1U, n - 1U)));
        target.analog[idx][i] = sample;
      }
      const auto atten = static_cast<double>(
          ws::systems::hardware::to_factor(ch.probe_attenuation));
      const double full_scale_v =
          (static_cast<double>(ch.range_mv) * 1.0e-3) * atten;
      meta.analog_scales[meta.analog_scale_count++] = HardwareChannelScale{
          .channel = ch.channel,
          .volts_per_count = full_scale_v / 32512.0,
          .offset_volts = ch.offset_v * atten,
          .range_mv = ch.range_mv,
          .probe_attenuation = ch.probe_attenuation,
          .coupling = ch.coupling,
          .clip_low = -32512,
          .clip_high = 32512,
      };
    }

    for (const auto& dp : cfg.digital_ports) {
      if (!dp.enabled) {
        continue;
      }
      const std::size_t idx =
          ws::systems::hardware::digital_port_index(dp.port);
      if (target.digital[idx].size() < n) {
        return std::unexpected(ws::make_error(HardwareErrorCode::ConfigInvalid,
                                              "Digital buffer too small",
                                              "mock_hw"));
      }
      if (reinterpret_cast<std::uintptr_t>(target.digital[idx].data()) %
              kSlabAlignmentBytes !=
          0U) {
        all_aligned_.store(false, std::memory_order_release);
      }
      for (std::size_t i = 0; i < n; ++i) {
        target.digital[idx][i] =
            static_cast<std::int16_t>((i >> idx) & 0x00FFU);
      }
      meta.enabled_digital_ports[meta.enabled_digital_port_count++] = dp.port;
    }

    return meta;
  }

  HardwareResult<CapturedBlockMetadata> handle_capture(
      const ExecuteBlockCapture& req) {
    const std::uint32_t seq =
        capture_calls_.fetch_add(1U, std::memory_order_acq_rel) + 1U;

    {
      std::unique_lock lk(mutex_);
      if (block_captures_) {
        in_capture_ = true;
        cv_.notify_all();
        cv_.wait(lk, [&]() { return !block_captures_ || abort_requested_; });
        in_capture_ = false;
        if (abort_requested_) {
          abort_requested_ = false;
          return std::unexpected(
              ws::make_error(HardwareErrorCode::CaptureAborted,
                             "Mock hardware capture aborted", "mock_hw"));
        }
      }
      if (inject_error_.has_value()) {
        return std::unexpected(ws::make_error(
            *inject_error_, "Injected mock hardware error", "mock_hw"));
      }
    }

    AcquisitionConfig cfg;
    {
      std::scoped_lock lk(mutex_);
      cfg = req.config_override.value_or(active_config_);
    }
    return fill_target_from_config(req.target, cfg, seq);
  }

  HardwareResult<CapturedBlockMetadata> handle_preview_capture(
      const ExecutePreviewCapture& req) {
    const std::uint32_t seq =
        preview_calls_.fetch_add(1U, std::memory_order_acq_rel) + 1U;

    AcquisitionConfig cfg;
    {
      std::scoped_lock lk(mutex_);
      if (inject_error_.has_value()) {
        return std::unexpected(ws::make_error(
            *inject_error_, "Injected mock preview error", "mock_hw"));
      }
      cfg = active_config_;
    }
    if (req.num_samples.has_value()) {
      cfg.num_samples = *req.num_samples;
    }
    return fill_target_from_config(req.target, cfg, seq);
  }

  mutable std::mutex mutex_;
  std::condition_variable cv_;
  AcquisitionConfig active_config_;
  std::uint64_t config_revision_ = 1;
  std::optional<HardwareErrorCode> inject_error_;
  bool block_captures_ = false;
  bool abort_requested_ = false;
  bool in_capture_ = false;
  std::atomic<std::uint32_t> capture_calls_{0};
  std::atomic<std::uint32_t> preview_calls_{0};
  std::atomic<std::uint32_t> abort_calls_{0};
  std::atomic<bool> all_aligned_{true};

  std::shared_ptr<ws::Endpoint> ctrl_ep_;
  std::shared_ptr<ws::Endpoint> work_ep_;
  std::shared_ptr<ws::Endpoint> preview_ep_;
  std::vector<ws::RegistrationHandle> handles_;
};

template <typename ReplyT, typename ReqT>
ReplyT must_request(ws::Bus& bus, ReqT req) {
  auto res = bus.send_request<ReplyT>(std::move(req), {},
                                      std::chrono::milliseconds{5000});
  REQUIRE(res.has_value());
  return std::move(*res);
}

[[nodiscard]] std::filesystem::path write_test_acq_config(
    const TempDir& tmp, std::uint64_t max_samples = 4096,
    std::uint32_t ring_slabs = 4, bool persist = true) {
  nlohmann::json doc = {
      {"system", "acquisition"},
      {"schema_version", "0.1.0"},
      {"values",
       {
           {"max_samples_per_capture", max_samples},
           {"preview_slab_count", 2},
           {"capture_ring_slabs", ring_slabs},
           {"data_dir", (tmp.path() / "captures").string()},
           {"persist_captures", persist},
           {"default_envelope_bins", 128},
           {"request_id_cache_size", 16},
           {"request_id_ttl_s", 60},
       }},
  };
  return tmp.write_file("acquisition.json", doc.dump(2));
}

}  // namespace

TEST_CASE(
    "AcquisitionSystem lifecycle, whitelist rejection & atomic hot-reload",
    "[acquisition][system][lifecycle]") {
  TempDir tmp;
  const auto cfg_path = write_test_acq_config(tmp);

  ws::Bus bus;
  AcquisitionBusObserver observer(bus);
  AcquisitionSystem acq(bus);

  REQUIRE(acq.name() == "acquisition");
  REQUIRE(acq.version() == "0.1.0");
  REQUIRE(acq.health().state == Health::Stopped);

  // Start before initialize must fail with InvalidState.
  auto early_start = acq.start();
  REQUIRE_FALSE(early_start.has_value());
  REQUIRE(early_start.error().code == SystemErrorCode::InvalidState);

  // Non-whitelisted override emits ConfigRejected and returns InitFailed.
  auto bad_override = acq.initialize(cfg_path, R"({"capture_ring_slabs": 16})");
  REQUIRE_FALSE(bad_override.has_value());
  REQUIRE(bad_override.error().code == SystemErrorCode::InitFailed);
  REQUIRE(acq.health().state == Health::Failed);
  REQUIRE(observer.config_rejected.wait_for_count(
      1, std::chrono::milliseconds{2000}));
  REQUIRE(observer.config_rejected.snapshot().back().system == "acquisition");
  REQUIRE(observer.config_rejected.snapshot().back().field_path ==
          "acquisition.capture_ring_slabs");

  // Whitelisted overrides succeed and start transitions to Healthy.
  const std::string valid_overrides =
      R"({"max_samples_per_capture": 8192, "persist_captures": false})";
  REQUIRE(acq.initialize(cfg_path, valid_overrides).has_value());
  REQUIRE(acq.settings().max_samples_per_capture == 8192U);
  REQUIRE_FALSE(acq.settings().persist_captures);
  REQUIRE(acq.start().has_value());
  REQUIRE(acq.health().state == Health::Healthy);

  // Double-start fails with InvalidState.
  auto dup_start = acq.start();
  REQUIRE_FALSE(dup_start.has_value());
  REQUIRE(dup_start.error().code == SystemErrorCode::InvalidState);

  // Valid atomic hot-reload via ConfigChanged.
  REQUIRE(bus.publish(ConfigChanged{
                          .target = ConfigTarget::System,
                          .system = "acquisition",
                          .diffs =
                              {
                                  ConfigFieldDiff{
                                      .system = "acquisition",
                                      .field_path = "persist_captures",
                                      .old_value_json = "false",
                                      .new_value_json = "true",
                                      .requires_restart = false,
                                  },
                                  ConfigFieldDiff{
                                      .system = "acquisition",
                                      .field_path = "default_envelope_bins",
                                      .old_value_json = "128",
                                      .new_value_json = "256",
                                      .requires_restart = false,
                                  },
                                  ConfigFieldDiff{
                                      .system = "acquisition",
                                      .field_path = "request_id_ttl_s",
                                      .old_value_json = "60",
                                      .new_value_json = "120",
                                      .requires_restart = false,
                                  },
                              },
                          .revision = 1,
                      })
              .has_value());
  // Synchronize against acquisition.control endpoint via ListCaptures.
  REQUIRE(
      must_request<AcquisitionResult<CaptureListResult>>(bus, ListCaptures{})
          .has_value());
  REQUIRE(acq.settings().persist_captures);
  REQUIRE(acq.settings().default_envelope_bins == 256U);
  REQUIRE(acq.settings().request_id_ttl_s == 120U);

  // Out-of-range hot-reload batch must fail ATOMICALLY (no partial mutation)
  // and publish ConfigRejected naming acquisition.default_envelope_bins.
  REQUIRE(bus.publish(ConfigChanged{
                          .target = ConfigTarget::System,
                          .system = "acquisition",
                          .diffs =
                              {
                                  ConfigFieldDiff{
                                      .system = "acquisition",
                                      .field_path = "persist_captures",
                                      .old_value_json = "true",
                                      .new_value_json = "false",
                                      .requires_restart = false,
                                  },
                                  ConfigFieldDiff{
                                      .system = "acquisition",
                                      .field_path = "default_envelope_bins",
                                      .old_value_json = "256",
                                      .new_value_json = "16",
                                      .requires_restart = false,
                                  },
                              },
                          .revision = 2,
                      })
              .has_value());
  REQUIRE(observer.config_rejected.wait_for_count(
      2, std::chrono::milliseconds{2000}));
  REQUIRE(observer.config_rejected.snapshot().back().field_path ==
          "acquisition.default_envelope_bins");
  REQUIRE(
      must_request<AcquisitionResult<CaptureListResult>>(bus, ListCaptures{})
          .has_value());
  REQUIRE(acq.settings().persist_captures);
  REQUIRE(acq.settings().default_envelope_bins == 256U);

  REQUIRE(acq.stop().has_value());
  REQUIRE(acq.health().state == Health::Stopped);
  REQUIRE(acq.stop().has_value());
}

TEST_CASE("AcquisitionSystem triggers all 9 AcquisitionErrorCode values on bus",
          "[acquisition][errors]") {
  TempDir tmp;
  const auto cfg_path = write_test_acq_config(tmp, 2048, 2, true);

  ws::Bus bus;
  AcquisitionBusObserver observer(bus);
  MockHardwareBusResponder mock_hw(bus);

  AcquisitionSystemOptions opts;
  opts.max_queue_depth = 2;
  AcquisitionSystem acq(bus, std::move(opts));
  REQUIRE(acq.initialize(cfg_path, "{}").has_value());
  REQUIRE(acq.start().has_value());

  // 1. SampleLimitExceeded (rejected BEFORE arming hardware).
  for (const std::uint64_t refused : {0U, 2049U}) {
    const auto res =
        request_capture_sync(bus, RequestCapture{.num_samples = refused});
    REQUIRE_FALSE(res.has_value());
    CHECK(ws::details::common::field_path_of(res.error().error) ==
          "num_samples");
  }
  {
    const auto res =
        request_capture_sync(bus, RequestCapture{.num_samples = 2049U},
                             std::chrono::milliseconds{5000});
    REQUIRE_FALSE(res.has_value());
    REQUIRE_FALSE(res.error().is_upstream_error());
    REQUIRE(res.error().error.code ==
            AcquisitionErrorCode::SampleLimitExceeded);
    REQUIRE(res.error().wire_code() == "SampleLimitExceeded");
    REQUIRE(format_capture_error(res.error()) ==
            format_acquisition_error(res.error().error));
    REQUIRE(mock_hw.capture_calls() == 0U);
  }

  // 2. TimeoutOutOfRange (0 and > max rejected BEFORE arming hardware).
  {
    const auto zero_to = request_capture_sync(
        bus, RequestCapture{.timeout_ms = 0U}, std::chrono::milliseconds{5000});
    REQUIRE_FALSE(zero_to.has_value());
    REQUIRE(zero_to.error().error.code ==
            AcquisitionErrorCode::TimeoutOutOfRange);

    const auto huge_to =
        request_capture_sync(bus, RequestCapture{.timeout_ms = 500'000U},
                             std::chrono::milliseconds{5000});
    REQUIRE_FALSE(huge_to.has_value());
    REQUIRE(huge_to.error().error.code ==
            AcquisitionErrorCode::TimeoutOutOfRange);
    REQUIRE(mock_hw.capture_calls() == 0U);
  }

  // 3. NoFreeSlab (pin all 2 capture slabs via GetCaptureView) — MUST NOT
  //    evict or destroy pinned r1/r2! And when only r1 is pinned while r2 is
  //    unpinned, r3 MUST evict r2 and preserve r1 in RAM!
  CaptureSummary cap1;
  {
    auto r1 = request_capture_sync(bus, RequestCapture{.persist = false},
                                   std::chrono::milliseconds{5000});
    REQUIRE(r1.has_value());
    cap1 = *r1;
    REQUIRE(mock_hw.all_targets_64b_aligned());

    auto r2 = request_capture_sync(bus, RequestCapture{.persist = false},
                                   std::chrono::milliseconds{5000});
    REQUIRE(r2.has_value());

    auto v1 = must_request<AcquisitionResult<CaptureViewRef>>(
        bus, GetCaptureView{.capture_id = r1->capture_id});
    auto v2 = must_request<AcquisitionResult<CaptureViewRef>>(
        bus, GetCaptureView{.capture_id = r2->capture_id});
    REQUIRE(v1.has_value());
    REQUIRE(v2.has_value());

    // All 2 capture slabs are pinned by v1 and v2 -> 3rd capture fails fast.
    auto r3 = request_capture_sync(bus, RequestCapture{.persist = false},
                                   std::chrono::milliseconds{5000});
    REQUIRE_FALSE(r3.has_value());
    REQUIRE(r3.error().error.code == AcquisitionErrorCode::NoFreeSlab);
    REQUIRE(r3.error().wire_code() == "NoFreeSlab");

    // Non-destructive invariant: r1 and r2 MUST remain queryable & in_ram!
    auto m1 = must_request<AcquisitionResult<CaptureSummary>>(
        bus, GetCaptureMetadata{.capture_id = r1->capture_id});
    auto m2 = must_request<AcquisitionResult<CaptureSummary>>(
        bus, GetCaptureMetadata{.capture_id = r2->capture_id});
    REQUIRE(m1.has_value());
    REQUIRE(m2.has_value());
    REQUIRE(m1->in_ram);
    REQUIRE(m2->in_ram);

    auto listed =
        must_request<AcquisitionResult<CaptureListResult>>(bus, ListCaptures{});
    REQUIRE(listed.has_value());
    REQUIRE(listed->captures.size() == 2U);

    // Unpin r2 while keeping r1 pinned -> r3 succeeds by evicting r2 and
    // keeping r1 intact and in RAM!
    *v2 = CaptureViewRef{};
    auto r3_ok = request_capture_sync(bus, RequestCapture{.persist = false},
                                      std::chrono::milliseconds{5000});
    REQUIRE(r3_ok.has_value());

    auto m1_after = must_request<AcquisitionResult<CaptureSummary>>(
        bus, GetCaptureMetadata{.capture_id = r1->capture_id});
    REQUIRE(m1_after.has_value());
    REQUIRE(m1_after->in_ram);
    auto m2_after = must_request<AcquisitionResult<CaptureSummary>>(
        bus, GetCaptureMetadata{.capture_id = r2->capture_id});
    REQUIRE_FALSE(m2_after.has_value());
    REQUIRE(m2_after.error().code == AcquisitionErrorCode::CaptureNotFound);
  }
  // Once v1 drops, slabs return and capture succeeds again.
  {
    auto r_ok = request_capture_sync(bus, RequestCapture{.persist = true},
                                     std::chrono::milliseconds{5000});
    REQUIRE(r_ok.has_value());
    cap1 = *r_ok;
    REQUIRE(acq.flush_persistence());
  }

  // 4. CaptureNotFound.
  {
    auto not_found = must_request<AcquisitionResult<CaptureSummary>>(
        bus, GetCaptureMetadata{.capture_id = "cap-missing-999"});
    REQUIRE_FALSE(not_found.has_value());
    REQUIRE(not_found.error().code == AcquisitionErrorCode::CaptureNotFound);
  }

  // 5. InvalidCaptureId.
  {
    auto bad_id = must_request<AcquisitionResult<CaptureViewRef>>(
        bus, GetCaptureView{.capture_id = "../etc/passwd"});
    REQUIRE_FALSE(bad_id.has_value());
    REQUIRE(bad_id.error().code == AcquisitionErrorCode::InvalidCaptureId);

    auto bad_env_id = must_request<AcquisitionResult<EnvelopePayload>>(
        bus, GetCaptureEnvelope{.capture_id = "foo/bar", .channels = {}});
    REQUIRE_FALSE(bad_env_id.has_value());
    REQUIRE(bad_env_id.error().code == AcquisitionErrorCode::InvalidCaptureId);
  }

  // 6. InvalidViewport (reversed time, 0 bins, out-of-range time).
  {
    auto rev_t = must_request<AcquisitionResult<EnvelopePayload>>(
        bus, GetCaptureEnvelope{.capture_id = cap1.capture_id,
                                .t_start_ns = 1000,
                                .t_end_ns = 1000,
                                .channels = {}});
    REQUIRE_FALSE(rev_t.has_value());
    REQUIRE(rev_t.error().code == AcquisitionErrorCode::InvalidViewport);

    auto zero_bins = must_request<AcquisitionResult<EnvelopePayload>>(
        bus, GetCaptureEnvelope{
                 .capture_id = cap1.capture_id, .bins = 0U, .channels = {}});
    REQUIRE_FALSE(zero_bins.has_value());
    REQUIRE(zero_bins.error().code == AcquisitionErrorCode::InvalidViewport);

    auto disjoint = must_request<AcquisitionResult<EnvelopePayload>>(
        bus, GetCaptureEnvelope{.capture_id = cap1.capture_id,
                                .t_start_ns = 900'000'000,
                                .t_end_ns = 900'100'000,
                                .channels = {}});
    REQUIRE_FALSE(disjoint.has_value());
    REQUIRE(disjoint.error().code == AcquisitionErrorCode::InvalidViewport);
  }

  // 7. InvalidChannel (unknown and disabled channels).
  {
    auto unknown_ch = must_request<AcquisitionResult<EnvelopePayload>>(
        bus,
        GetCaptureEnvelope{.capture_id = cap1.capture_id, .channels = {"Z"}});
    REQUIRE_FALSE(unknown_ch.has_value());
    REQUIRE(unknown_ch.error().code == AcquisitionErrorCode::InvalidChannel);

    auto disabled_ch = must_request<AcquisitionResult<EnvelopePayload>>(
        bus,
        GetCaptureEnvelope{.capture_id = cap1.capture_id, .channels = {"D"}});
    REQUIRE_FALSE(disabled_ch.has_value());
    REQUIRE(disabled_ch.error().code == AcquisitionErrorCode::InvalidChannel);
  }

  // 8. QueueFull: both hardware QueueFull translation -> AcquisitionErrorCode
  //    AND AcquisitionSystem capture-worker queue saturation (max_queue_depth
  //    = 2).
  {
    mock_hw.set_inject_error(HardwareErrorCode::QueueFull);
    auto hw_qf = request_capture_sync(bus, RequestCapture{.persist = false},
                                      std::chrono::milliseconds{5000});
    REQUIRE_FALSE(hw_qf.has_value());
    REQUIRE(hw_qf.error().is_upstream_error());
    REQUIRE(hw_qf.error().error.code == AcquisitionErrorCode::QueueFull);
    REQUIRE(hw_qf.error().wire_domain() == "hardware");
    REQUIRE(hw_qf.error().wire_code() == "QueueFull");
    REQUIRE(format_capture_error(hw_qf.error()) ==
            "QueueFull: Injected mock hardware error [mock_hw]");
    mock_hw.set_inject_error(std::nullopt);

    // Saturate capture worker queue (1 in-flight + 2 queued = capacity 2).
    mock_hw.set_block_captures(true);
    auto sub1 = must_request<AcquisitionResult<CaptureSubmission>>(
        bus, RequestCapture{.persist = false});
    REQUIRE(sub1.has_value());
    REQUIRE(mock_hw.wait_until_in_capture(std::chrono::milliseconds{2000}));

    auto sub2 = must_request<AcquisitionResult<CaptureSubmission>>(
        bus, RequestCapture{.persist = false});
    REQUIRE(sub2.has_value());
    auto sub3 = must_request<AcquisitionResult<CaptureSubmission>>(
        bus, RequestCapture{.persist = false});
    REQUIRE(sub3.has_value());

    // 4th distinct request MUST immediately fail admission with QueueFull.
    const auto overflow = must_request<AcquisitionResult<CaptureSubmission>>(
        bus, RequestCapture{.persist = false});
    REQUIRE_FALSE(overflow.has_value());
    REQUIRE(overflow.error().code == AcquisitionErrorCode::QueueFull);

    mock_hw.release_block();
    REQUIRE(sub1->wait_for(std::chrono::milliseconds{5000}).has_value());
    REQUIRE(sub2->wait_for(std::chrono::milliseconds{5000}).has_value());
    REQUIRE(sub3->wait_for(std::chrono::milliseconds{5000}).has_value());
  }

  REQUIRE(acq.stop().has_value());

  // 9. PersistenceFailed (unwritable/non-directory data_dir degrades health
  //    while keeping RAM copy intact and queryable).
  {
    const auto not_a_dir = tmp.write_file("blocked_dir_file", "not a dir");
    ws::Bus bus2;
    MockHardwareBusResponder mock_hw2(bus2);
    AcquisitionSystem acq2(bus2);

    const std::string overrides = nlohmann::json{
        {"data_dir", not_a_dir.string()},
        {"persist_captures", true}}.dump();
    REQUIRE(acq2.initialize(cfg_path, overrides).has_value());
    REQUIRE(acq2.start().has_value());

    auto cap_ram = request_capture_sync(bus2, RequestCapture{.persist = true},
                                        std::chrono::milliseconds{5000});
    REQUIRE(cap_ram.has_value());
    REQUIRE(acq2.flush_persistence());
    REQUIRE(acq2.health().state == Health::Degraded);
    REQUIRE(acq2.health().detail.value_or("").find("PersistenceFailed") !=
            std::string::npos);

    // RAM copy remains queryable despite persistence failure.
    auto meta = must_request<AcquisitionResult<CaptureSummary>>(
        bus2, GetCaptureMetadata{.capture_id = cap_ram->capture_id});
    REQUIRE(meta.has_value());
    REQUIRE(meta->in_ram);
    REQUIRE_FALSE(meta->persisted);

    auto env = must_request<AcquisitionResult<EnvelopePayload>>(
        bus2,
        GetCaptureEnvelope{
            .capture_id = cap_ram->capture_id, .bins = 32U, .channels = {}});
    REQUIRE(env.has_value());
    REQUIRE(env->bin_count == 32U);

    REQUIRE(acq2.stop().has_value());
  }
}

TEST_CASE("A capture that cannot be saved is reported after it is ready",
          "[acquisition][persistence]") {
  TempDir tmp;
  const auto not_a_dir = tmp.write_file("blocked", "not a dir");
  ws::Bus bus;
  MockHardwareBusResponder mock_hw(bus);
  AcquisitionSystem acq(bus);
  REQUIRE(
      acq.initialize(write_test_acq_config(tmp),
                     nlohmann::json{{"data_dir", not_a_dir.string()}}.dump())
          .has_value());

  struct Seen {
    std::string capture_id;
    ws::CorrelationId correlation_id = ws::kNoCorrelationId;
    std::optional<CaptureFailed> failure = std::nullopt;
  };
  EventCollector<Seen> seen;
  auto ep = bus.create_endpoint(
      ws::EndpointConfig{.name = "save_observer", .queue_capacity = 256});
  REQUIRE(ep.has_value());
  auto on_ready = bus.subscribe<CaptureReady>(
      *ep, [&](const ws::EventEnvelope<CaptureReady>& env) {
        seen.push({.capture_id = env.payload.summary.capture_id,
                   .correlation_id = env.meta.correlation_id});
      });
  auto on_failed = bus.subscribe<CaptureFailed>(
      *ep, [&](const ws::EventEnvelope<CaptureFailed>& env) {
        seen.push({.capture_id = env.payload.capture_id.value_or(""),
                   .correlation_id = env.meta.correlation_id,
                   .failure = env.payload});
      });
  REQUIRE(on_ready.has_value());
  REQUIRE(on_failed.has_value());
  REQUIRE((*ep)->start_worker().has_value());
  REQUIRE(acq.start().has_value());

  // Repeated because the write can fail before the capture is announced.
  constexpr std::size_t kCaptures = 20;
  for (std::size_t i = 0; i < kCaptures; ++i) {
    CAPTURE(i);
    RequestCapture req{.persist = true};
    if (i % 2U == 0U) {
      req.request_id = "save-" + std::to_string(i);
    }
    ws::CommandOptions opts;
    opts.correlation_id = 1000U + i;
    const auto submitted =
        bus.send_request<AcquisitionResult<CaptureSubmission>>(
            req, std::move(opts), std::chrono::milliseconds{5000});
    REQUIRE(submitted.has_value());
    REQUIRE(submitted->has_value());
    const auto done = (*submitted)->wait_for(std::chrono::milliseconds{5000});
    REQUIRE(done.has_value());
    REQUIRE(
        seen.wait_for_count(2U * (i + 1U), std::chrono::milliseconds{5000}));
    const auto events = seen.snapshot();
    REQUIRE(events.size() == 2U * (i + 1U));
    const auto& ready = events[events.size() - 2U];
    const auto& failed = events.back();
    CHECK_FALSE(ready.failure.has_value());
    CHECK(ready.capture_id == done->capture_id);
    REQUIRE(failed.failure.has_value());
    const CaptureFailed failure = failed.failure.value_or(CaptureFailed{});
    CHECK(failed.capture_id == done->capture_id);
    CHECK(failed.correlation_id == 1000U + i);
    CHECK(failure.request_id == req.request_id);
    CHECK(failure.error.code == AcquisitionErrorCode::PersistenceFailed);
    CHECK_FALSE(failure.is_upstream_error());
  }

  // The capture itself succeeded, so a retry gets it instead of a new one.
  const auto retry = request_capture_sync(
      bus, RequestCapture{.request_id = "save-18", .persist = true},
      std::chrono::milliseconds{5000});
  REQUIRE(retry.has_value());
  CHECK(retry->deduplicated);
  CHECK(mock_hw.capture_calls() == kCaptures);

  REQUIRE(acq.stop().has_value());
  REQUIRE((*ep)->stop_and_drain().has_value());
}

TEST_CASE(
    "AcquisitionSystem request_id dedup, AgentInspectionRecorded & raw stream",
    "[acquisition][dedup][slice]") {
  TempDir tmp;
  FakeClock clock;
  const auto cfg_path = write_test_acq_config(tmp, 4096, 4, true);

  ws::Bus bus;
  AcquisitionBusObserver observer(bus);
  MockHardwareBusResponder mock_hw(bus);

  AcquisitionSystemOptions opts;
  opts.clock_now = clock.fn();
  AcquisitionSystem acq(bus, std::move(opts));
  REQUIRE(acq.initialize(cfg_path, "{}").has_value());
  REQUIRE(acq.start().has_value());

  // 1. Completed request_id cache hit.
  auto first = request_capture_sync(
      bus, RequestCapture{.request_id = std::string("req-alpha")},
      std::chrono::milliseconds{5000});
  REQUIRE(first.has_value());
  REQUIRE_FALSE(first->deduplicated);
  REQUIRE(mock_hw.capture_calls() == 1U);

  auto dup = request_capture_sync(
      bus, RequestCapture{.request_id = std::string("req-alpha")},
      std::chrono::milliseconds{5000});
  REQUIRE(dup.has_value());
  REQUIRE(dup->deduplicated);
  REQUIRE(dup->capture_id == first->capture_id);
  REQUIRE(mock_hw.capture_calls() == 1U);

  // 2. Concurrent in-flight duplicate request_id attaches immediately without
  //    blocking acquisition.work, AND CachedHit returns in < 50 ms while
  //    another capture is blocked in-flight!
  mock_hw.set_block_captures(true);
  auto sub1 = must_request<AcquisitionResult<CaptureSubmission>>(
      bus, RequestCapture{.request_id = std::string("req-concurrent")});
  REQUIRE(sub1.has_value());
  REQUIRE_FALSE(sub1->deduplicated);
  REQUIRE(mock_hw.wait_until_in_capture(std::chrono::milliseconds{2000}));

  // Duplicate in-flight request attaches immediately (non-blocking admission).
  auto sub2 = must_request<AcquisitionResult<CaptureSubmission>>(
      bus, RequestCapture{.request_id = std::string("req-concurrent")});
  REQUIRE(sub2.has_value());
  REQUIRE(sub2->deduplicated);

  // CachedHit for req-alpha returns immediately (< 50 ms) while req-concurrent
  // is still blocked on hardware!
  {
    const auto t0 = std::chrono::steady_clock::now();
    auto fast_hit = request_capture_sync(
        bus, RequestCapture{.request_id = std::string("req-alpha")},
        std::chrono::milliseconds{500});
    const auto elapsed_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - t0)
            .count();
    REQUIRE(fast_hit.has_value());
    REQUIRE(fast_hit->deduplicated);
    REQUIRE(fast_hit->capture_id == first->capture_id);
    REQUIRE(elapsed_ms < 50);
  }

  mock_hw.release_block();

  const auto r_c1 = sub1->wait_for(std::chrono::milliseconds{5000});
  const auto r_c2 = sub2->wait_for(std::chrono::milliseconds{5000});
  REQUIRE(r_c1.has_value());
  REQUIRE(r_c2.has_value());
  REQUIRE(r_c1->capture_id == r_c2->capture_id);
  REQUIRE_FALSE(r_c1->deduplicated);
  REQUIRE(r_c2->deduplicated);
  REQUIRE(mock_hw.capture_calls() == 2U);

  // 3. Concurrent in-flight duplicate request_id attaching to a FAILING capture
  //    receives the exact same structured failure with hardware called ONCE,
  //    and the failure is NOT cached for subsequent retries.
  mock_hw.set_inject_error(HardwareErrorCode::ManualLockActive);
  mock_hw.set_block_captures(true);
  auto fail_sub1 = must_request<AcquisitionResult<CaptureSubmission>>(
      bus, RequestCapture{.request_id = std::string("req-retry")});
  REQUIRE(fail_sub1.has_value());
  REQUIRE(mock_hw.wait_until_in_capture(std::chrono::milliseconds{2000}));

  auto fail_sub2 = must_request<AcquisitionResult<CaptureSubmission>>(
      bus, RequestCapture{.request_id = std::string("req-retry")});
  REQUIRE(fail_sub2.has_value());
  REQUIRE(fail_sub2->deduplicated);

  mock_hw.release_block();
  const auto fail_r1 = fail_sub1->wait_for(std::chrono::milliseconds{5000});
  const auto fail_r2 = fail_sub2->wait_for(std::chrono::milliseconds{5000});
  REQUIRE_FALSE(fail_r1.has_value());
  REQUIRE_FALSE(fail_r2.has_value());
  REQUIRE(fail_r1.error().wire_domain() == "hardware");
  REQUIRE(fail_r1.error().wire_code() == "ManualLockActive");
  REQUIRE(fail_r2.error().wire_domain() == "hardware");
  REQUIRE(fail_r2.error().wire_code() == "ManualLockActive");
  REQUIRE(mock_hw.capture_calls() == 3U);

  mock_hw.set_inject_error(std::nullopt);
  auto retry_ok = request_capture_sync(
      bus, RequestCapture{.request_id = std::string("req-retry")},
      std::chrono::milliseconds{5000});
  REQUIRE(retry_ok.has_value());
  REQUIRE_FALSE(retry_ok->deduplicated);
  REQUIRE(mock_hw.capture_calls() == 4U);

  // 4. Injectable clock TTL expiry (default TTL = 60s).
  clock.advance_s(61);
  auto after_ttl = request_capture_sync(
      bus, RequestCapture{.request_id = std::string("req-alpha")},
      std::chrono::milliseconds{5000});
  REQUIRE(after_ttl.has_value());
  REQUIRE_FALSE(after_ttl->deduplicated);
  REQUIRE(after_ttl->capture_id != first->capture_id);
  REQUIRE(mock_hw.capture_calls() == 5U);

  // 5. GetCaptureSlice publishes AgentInspectionRecorded iff
  //    is_agent_inspection == true.
  auto ui_slice = must_request<AcquisitionResult<SliceResult>>(
      bus, GetCaptureSlice{.request = SliceRequest{
                               .capture_id = first->capture_id,
                               .bins = 64U,
                               .channels = {"A", "PORT0"},
                               .source_tool = "browser-ui",
                               .is_agent_inspection = false,
                           }});
  REQUIRE(ui_slice.has_value());
  REQUIRE(ui_slice->envelope.bin_count == 64U);
  REQUIRE(ui_slice->analog_stats.size() == 1U);
  REQUIRE(ui_slice->digital_summary.size() == 1U);
  REQUIRE(observer.agent_inspections.snapshot().empty());

  auto agent_slice = must_request<AcquisitionResult<SliceResult>>(
      bus, GetCaptureSlice{.request = SliceRequest{
                               .capture_id = first->capture_id,
                               .t_start_ns = first->metadata.t_start_ns / 2,
                               .t_end_ns = first->metadata.t_end_ns / 2,
                               .bins = 32U,
                               .channels = {"A", "PORT0"},
                               .source_tool = "scope-cli slice",
                               .is_agent_inspection = true,
                           }});
  REQUIRE(agent_slice.has_value());
  REQUIRE(agent_slice->envelope.bin_count == 32U);
  REQUIRE(observer.agent_inspections.wait_for_count(
      1, std::chrono::milliseconds{2000}));
  const auto insp = observer.agent_inspections.snapshot().front().inspection;
  REQUIRE(insp.capture_id == first->capture_id);
  REQUIRE(insp.source_tool == "scope-cli slice");
  REQUIRE(insp.bins == 32U);
  REQUIRE(insp.channels == std::vector<std::string>{"A", "PORT0"});

  // 6. OpenCaptureRawStream (Bin & Json) after persistence flush.
  REQUIRE(acq.flush_persistence());
  REQUIRE(observer.capture_persisted.wait_for_count(
      1, std::chrono::milliseconds{2000}));

  auto bin_stream = must_request<AcquisitionResult<RawCaptureStreamInfo>>(
      bus, OpenCaptureRawStream{.capture_id = first->capture_id,
                                .part = RawCapturePart::Bin});
  REQUIRE(bin_stream.has_value());
  REQUIRE(bin_stream->content_type == "application/octet-stream");
  REQUIRE(bin_stream->total_bytes > 64U);
  auto hdr_chunk = bin_stream->read_chunk(0U, 8U);
  REQUIRE(hdr_chunk.has_value());
  REQUIRE(
      std::string_view(reinterpret_cast<const char*>(hdr_chunk->data.data()),
                       hdr_chunk->data.size()) == "SCOPBIN1");

  auto json_stream = must_request<AcquisitionResult<RawCaptureStreamInfo>>(
      bus, OpenCaptureRawStream{.capture_id = first->capture_id,
                                .part = RawCapturePart::Json});
  REQUIRE(json_stream.has_value());
  REQUIRE(json_stream->content_type == "application/json");
  auto json_chunk = json_stream->read_chunk(0U, json_stream->total_bytes + 16U);
  REQUIRE(json_chunk.has_value());
  REQUIRE(json_chunk->eof);
  const auto parsed =
      nlohmann::json::parse(json_chunk->data.begin(), json_chunk->data.end());
  REQUIRE(parsed.at("capture_id").get<std::string>() == first->capture_id);

  REQUIRE(acq.stop().has_value());
}

TEST_CASE("AcquisitionSystem TSan concurrent bus stress",
          "[acquisition][concurrency]") {
  TempDir tmp;
  const auto cfg_path = write_test_acq_config(tmp, 2048, 4, true);

  ws::Bus bus;
  MockHardwareBusResponder mock_hw(bus);
  AcquisitionSystem acq(bus);
  REQUIRE(acq.initialize(cfg_path, "{}").has_value());
  REQUIRE(acq.start().has_value());

  // Seed one capture so concurrent readers always have a valid capture_id.
  auto seed = request_capture_sync(bus, RequestCapture{.persist = true},
                                   std::chrono::milliseconds{5000});
  REQUIRE(seed.has_value());
  const std::string seed_id = seed->capture_id;
  REQUIRE(acq.flush_persistence());

  std::atomic<bool> failed{false};
  std::vector<std::thread> threads;
  threads.reserve(5);

  // Writer threads issuing captures concurrently.
  for (int t = 0; t < 2; ++t) {
    threads.emplace_back([&, t]() {
      for (int i = 0; i < 6; ++i) {
        auto res = request_capture_sync(
            bus,
            RequestCapture{.request_id = "stress-" + std::to_string(t) + "-" +
                                         std::to_string(i),
                           .persist = true},
            std::chrono::milliseconds{5000});
        if (!res.has_value()) {
          failed.store(true, std::memory_order_release);
        }
      }
    });
  }

  // Reader threads issuing envelopes, slices, lists, and views concurrently.
  for (int t = 0; t < 3; ++t) {
    threads.emplace_back([&]() {
      for (int i = 0; i < 12; ++i) {
        auto env = bus.send_request<AcquisitionResult<EnvelopePayload>>(
            GetCaptureEnvelope{
                .capture_id = seed_id, .bins = 64U, .channels = {}},
            {}, std::chrono::milliseconds{5000});
        auto slice = bus.send_request<AcquisitionResult<SliceResult>>(
            GetCaptureSlice{.request =
                                SliceRequest{.capture_id = seed_id,
                                             .bins = 32U,
                                             .channels = {},
                                             .source_tool = {},
                                             .is_agent_inspection = false}},
            {}, std::chrono::milliseconds{5000});
        auto list = bus.send_request<AcquisitionResult<CaptureListResult>>(
            ListCaptures{}, {}, std::chrono::milliseconds{5000});
        auto view = bus.send_request<AcquisitionResult<CaptureViewRef>>(
            GetCaptureView{.capture_id = seed_id}, {},
            std::chrono::milliseconds{5000});
        if (!env.has_value() || !env->has_value() || !slice.has_value() ||
            !slice->has_value() || !list.has_value() || !list->has_value() ||
            !view.has_value() || !view->has_value()) {
          failed.store(true, std::memory_order_release);
        }
      }
    });
  }

  for (auto& th : threads) {
    th.join();
  }

  REQUIRE_FALSE(failed.load(std::memory_order_acquire));
  REQUIRE(acq.flush_persistence());
  REQUIRE(acq.stop().has_value());
}

TEST_CASE(
    "AcquisitionSystem preserves all 12 HardwareErrorCodes structurally across "
    "RequestCapture and CaptureFailed",
    "[acquisition][errors][hardware_propagation]") {
  TempDir tmp;
  const auto cfg_path = write_test_acq_config(tmp, 2048, 2, false);

  ws::Bus bus;
  AcquisitionBusObserver observer(bus);
  MockHardwareBusResponder mock_hw(bus);
  AcquisitionSystem acq(bus);
  REQUIRE(acq.initialize(cfg_path, "{}").has_value());
  REQUIRE(acq.start().has_value());

  const std::vector<std::pair<HardwareErrorCode, std::string_view>> cases = {
      {HardwareErrorCode::ManualLockActive, "ManualLockActive"},
      {HardwareErrorCode::ConfigRevisionMismatch, "ConfigRevisionMismatch"},
      {HardwareErrorCode::CaptureTimeout, "CaptureTimeout"},
      {HardwareErrorCode::HardwareReleased, "HardwareReleased"},
      {HardwareErrorCode::DeviceNotFound, "DeviceNotFound"},
      {HardwareErrorCode::DeviceBusy, "DeviceBusy"},
      {HardwareErrorCode::DriverError, "DriverError"},
      {HardwareErrorCode::ConfigInvalid, "ConfigInvalid"},
      {HardwareErrorCode::CaptureAborted, "CaptureAborted"},
      {HardwareErrorCode::LeaseNotOwned, "LeaseNotOwned"},
      {HardwareErrorCode::ProfileLoadFailed, "ProfileLoadFailed"},
      {HardwareErrorCode::QueueFull, "QueueFull"},
  };

  std::size_t expected_events = 0;
  for (const auto& [hw_code, expected_name] : cases) {
    mock_hw.set_inject_error(hw_code);
    const std::string req_id = "err-" + std::string(expected_name);
    auto res = request_capture_sync(
        bus, RequestCapture{.request_id = req_id, .persist = false},
        std::chrono::milliseconds{5000});
    REQUIRE_FALSE(res.has_value());
    REQUIRE(res.error().is_upstream_error());
    REQUIRE(res.error().upstream_domain.value_or("") == "hardware");
    REQUIRE(res.error().upstream_code.value_or("") == expected_name);
    REQUIRE(res.error().wire_domain() == "hardware");
    REQUIRE(res.error().wire_code() == expected_name);
    REQUIRE(res.error().error.message.value_or("") ==
            "Injected mock hardware error");
    REQUIRE(res.error().error.source.value_or("") == "mock_hw");

    const std::string formatted = format_capture_error(res.error());
    REQUIRE(formatted == std::string(expected_name) +
                             ": Injected mock hardware error [mock_hw]");
    REQUIRE(formatted.find(expected_name) == 0U);
    REQUIRE(formatted.find(expected_name, expected_name.size()) ==
            std::string::npos);

    // Empty error.source falls back to wire_domain() without duplication.
    CaptureError no_source_err = res.error();
    no_source_err.error.source = std::nullopt;
    REQUIRE(format_capture_error(no_source_err) ==
            std::string(expected_name) +
                ": Injected mock hardware error [hardware]");

    ++expected_events;
    REQUIRE(observer.capture_failed.wait_for_count(
        expected_events, std::chrono::milliseconds{2000}));
    const auto ev = observer.capture_failed.snapshot().back();
    REQUIRE(ev.request_id == req_id);
    REQUIRE(ev.is_upstream_error());
    REQUIRE(ev.wire_domain() == "hardware");
    REQUIRE(ev.wire_code() == expected_name);
  }

  REQUIRE(acq.stop().has_value());
}

TEST_CASE(
    "AcquisitionSystem handles extreme INT64_MIN/INT64_MAX viewport bounds "
    "without signed overflow UB",
    "[acquisition][viewport][ubsan]") {
  TempDir tmp;
  const auto cfg_path = write_test_acq_config(tmp, 2048, 2, false);

  ws::Bus bus;
  MockHardwareBusResponder mock_hw(bus);
  AcquisitionSystem acq(bus);
  REQUIRE(acq.initialize(cfg_path, "{}").has_value());
  REQUIRE(acq.start().has_value());

  auto cap = request_capture_sync(bus, RequestCapture{.persist = false},
                                  std::chrono::milliseconds{5000});
  REQUIRE(cap.has_value());
  REQUIRE(cap->metadata.t_start_ns < 0);

  constexpr std::int64_t kMin = std::numeric_limits<std::int64_t>::min();
  constexpr std::int64_t kMax = std::numeric_limits<std::int64_t>::max();

  // (0, INT64_MAX) with negative pre-trigger t_start_ns previously triggered
  // signed int64_t overflow UB.
  {
    auto env = must_request<AcquisitionResult<EnvelopePayload>>(
        bus, GetCaptureEnvelope{.capture_id = cap->capture_id,
                                .t_start_ns = 0,
                                .t_end_ns = kMax,
                                .bins = 32U,
                                .channels = {}});
    REQUIRE(env.has_value());
    REQUIRE(env->bin_count == 32U);
    REQUIRE(env->t_end_ns == cap->metadata.t_end_ns);
  }

  // (INT64_MIN, INT64_MAX) clamps cleanly to full capture range.
  {
    auto slice = must_request<AcquisitionResult<SliceResult>>(
        bus, GetCaptureSlice{.request = SliceRequest{
                                 .capture_id = cap->capture_id,
                                 .t_start_ns = kMin,
                                 .t_end_ns = kMax,
                                 .bins = 64U,
                                 .channels = {},
                                 .source_tool = "ubsan-test",
                                 .is_agent_inspection = false,
                             }});
    REQUIRE(slice.has_value());
    REQUIRE(slice->envelope.bin_count == 64U);
    REQUIRE(slice->envelope.t_start_ns == cap->metadata.t_start_ns);
    REQUIRE(slice->envelope.t_end_ns == cap->metadata.t_end_ns);
  }

  // (INT64_MIN, 0) clamps cleanly to pre-trigger portion.
  {
    auto env = must_request<AcquisitionResult<EnvelopePayload>>(
        bus, GetCaptureEnvelope{.capture_id = cap->capture_id,
                                .t_start_ns = kMin,
                                .t_end_ns = 0,
                                .bins = 16U,
                                .channels = {}});
    REQUIRE(env.has_value());
    REQUIRE(env->bin_count == 16U);
    REQUIRE(env->t_start_ns == cap->metadata.t_start_ns);
  }

  REQUIRE(acq.stop().has_value());
}

TEST_CASE(
    "AcquisitionSystem stop() completes in < 1 s during a 30 s in-flight "
    "capture via AbortCapture",
    "[acquisition][shutdown][abort]") {
  TempDir tmp;
  const auto cfg_path = write_test_acq_config(tmp, 2048, 2, false);

  ws::Bus bus;
  MockHardwareBusResponder mock_hw(bus);
  AcquisitionSystem acq(bus);
  REQUIRE(acq.initialize(cfg_path, "{}").has_value());
  REQUIRE(acq.start().has_value());

  mock_hw.set_block_captures(true);
  auto sub = must_request<AcquisitionResult<CaptureSubmission>>(
      bus, RequestCapture{.timeout_ms = 30'000U, .persist = false});
  REQUIRE(sub.has_value());
  REQUIRE(mock_hw.wait_until_in_capture(std::chrono::milliseconds{2000}));

  const auto t0 = std::chrono::steady_clock::now();
  REQUIRE(acq.stop().has_value());
  const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                              std::chrono::steady_clock::now() - t0)
                              .count();
  REQUIRE(elapsed_ms < 1000);
  REQUIRE(mock_hw.abort_calls() >= 1U);

  const auto res = sub->wait_for(std::chrono::milliseconds{1000});
  REQUIRE_FALSE(res.has_value());
  REQUIRE(res.error().wire_code() == "CaptureAborted");
}

TEST_CASE(
    "AcquisitionSystem zero-copy 2-slab preview handoff, 1-slot drop-oldest "
    "mailbox, and capture-slab isolation",
    "[acquisition][preview]") {
  TempDir tmp;
  const auto cfg_path = write_test_acq_config(tmp, 2048, 2, false);

  ws::Bus bus;
  AcquisitionBusObserver observer(bus);
  MockHardwareBusResponder mock_hw(bus);

  std::mutex hook_mutex;
  std::condition_variable hook_cv;
  bool block_decimator = false;
  bool decimator_blocked = false;

  AcquisitionSystem acq(bus);
  ws::systems::acquisition::detail::ScopedPreviewDecimateHook preview_hook(
      acq, [&]() {
        std::unique_lock lk(hook_mutex);
        if (block_decimator) {
          decimator_blocked = true;
          hook_cv.notify_all();
          hook_cv.wait(lk, [&]() { return !block_decimator; });
          decimator_blocked = false;
        }
      });
  struct UnblockGuard {
    std::mutex& mu;
    std::condition_variable& cv;
    bool& block;
    ~UnblockGuard() {
      {
        std::scoped_lock lk(mu);
        block = false;
      }
      cv.notify_all();
    }
  } unblock_guard{.mu = hook_mutex, .cv = hook_cv, .block = block_decimator};

  REQUIRE(acq.initialize(cfg_path, "{}").has_value());
  REQUIRE(acq.start().has_value());

  // 1. Deterministic CapturePreviewFrame fills 64B-aligned preview slab and
  //    publishes PreviewEnvelopeReady with raw bins, scale, digital & stats.
  {
    auto prv = must_request<AcquisitionResult<PreviewEnvelopeReady>>(
        bus, CapturePreviewFrame{.bins = 64U});
    REQUIRE(prv.has_value());
    REQUIRE(mock_hw.all_targets_64b_aligned());
    REQUIRE(prv->sequence == 1U);
    REQUIRE(prv->config_revision == 1U);
    REQUIRE(prv->trigger_fired);
    REQUIRE(prv->metadata.num_samples == 1024U);
    REQUIRE(prv->envelope.bin_count == 64U);
    REQUIRE(prv->envelope.analog.size() == 1U);
    REQUIRE(prv->envelope.analog[0].min_raw.size() == 64U);
    REQUIRE(prv->envelope.analog[0].max_raw.size() == 64U);
    REQUIRE(prv->envelope.analog[0].scale.volts_per_count > 0.0);
    REQUIRE(prv->envelope.digital_envelope.has_value());
    REQUIRE(prv->analog_stats.size() == 1U);
    REQUIRE(prv->digital_summary.size() == 1U);
    REQUIRE(observer.preview_ready.wait_for_count(
        1, std::chrono::milliseconds{2000}));
  }

  // 2. Preview isolation: pin ALL 2 capture slabs so RequestCapture returns
  //    NoFreeSlab, yet CapturePreviewFrame MUST still succeed!
  {
    auto r1 = request_capture_sync(bus, RequestCapture{.persist = false},
                                   std::chrono::milliseconds{5000});
    auto r2 = request_capture_sync(bus, RequestCapture{.persist = false},
                                   std::chrono::milliseconds{5000});
    REQUIRE(r1.has_value());
    REQUIRE(r2.has_value());

    auto v1 = must_request<AcquisitionResult<CaptureViewRef>>(
        bus, GetCaptureView{.capture_id = r1->capture_id});
    auto v2 = must_request<AcquisitionResult<CaptureViewRef>>(
        bus, GetCaptureView{.capture_id = r2->capture_id});
    REQUIRE(v1.has_value());
    REQUIRE(v2.has_value());

    auto r3 = request_capture_sync(bus, RequestCapture{.persist = false},
                                   std::chrono::milliseconds{5000});
    REQUIRE_FALSE(r3.has_value());
    REQUIRE(r3.error().error.code == AcquisitionErrorCode::NoFreeSlab);

    // Preview uses isolated preview slabs -> succeeds cleanly!
    auto prv_isolated = must_request<AcquisitionResult<PreviewEnvelopeReady>>(
        bus, CapturePreviewFrame{.bins = 32U});
    REQUIRE(prv_isolated.has_value());
    REQUIRE(prv_isolated->envelope.bin_count == 32U);
  }

  // 3. Continuous StartPreviewStream / StopPreviewStream with blocked
  //    decimator deterministically exercises 1-slot drop-oldest mailbox.
  {
    {
      std::scoped_lock lk(hook_mutex);
      block_decimator = true;
    }
    REQUIRE(must_request<AcquisitionResult<void>>(
                bus, StartPreviewStream{.target_fps = 60U, .bins = 32U})
                .has_value());

    // Wait for Frame 1 to enter the decimator hook.
    {
      std::unique_lock lk(hook_mutex);
      REQUIRE(hook_cv.wait_for(lk, std::chrono::milliseconds{2000},
                               [&]() { return decimator_blocked; }));
    }

    // Wait for producer to capture subsequent frames and drop at least 1
    // undecimated slab in the 1-slot mailbox.
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds{2000};
    while (acq.preview_frames_dropped() == 0U &&
           std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds{5});
    }
    REQUIRE(acq.preview_frames_dropped() >= 1U);

    // Stop stream and release decimator hook cleanly.
    REQUIRE(must_request<AcquisitionResult<void>>(bus, StopPreviewStream{})
                .has_value());
    {
      std::scoped_lock lk(hook_mutex);
      block_decimator = false;
    }
    hook_cv.notify_all();

    REQUIRE(observer.preview_ready.wait_for_count(
        3, std::chrono::milliseconds{2000}));
  }

  REQUIRE(acq.stop().has_value());
}

TEST_CASE(
    "AcquisitionSystem tier1_overrides_json and GetAcquisitionLimits bus query",
    "[acquisition][config][limits]") {
  TempDir tmp;
  const auto cfg_path = write_test_acq_config(tmp, 4096, 4, true);

  ws::Bus bus;
  AcquisitionBusObserver observer(bus);
  MockHardwareBusResponder mock_hw(bus);

  // 1. Invalid JSON and non-object JSON in tier1_overrides_json fail loudly
  //    with ConfigRejected + InitFailed.
  for (const std::string_view bad_tier1 :
       {std::string_view("{bad-json"), std::string_view("[1, 2, 3]")}) {
    AcquisitionSystemOptions bad_opts;
    bad_opts.tier1_overrides_json = std::string(bad_tier1);
    AcquisitionSystem bad_acq(bus, std::move(bad_opts));
    const std::size_t before = observer.config_rejected.snapshot().size();
    const auto res = bad_acq.initialize(cfg_path, "{}");
    REQUIRE_FALSE(res.has_value());
    REQUIRE(res.error().code == SystemErrorCode::InitFailed);
    REQUIRE(observer.config_rejected.wait_for_count(
        before + 1U, std::chrono::milliseconds{2000}));
  }

  // 2. Non-whitelisted Tier-1 overrides (preview_slab_count,
  //    capture_ring_slabs) succeed via tier1_overrides_json, while Tier-2
  //    user_overrides_json still strictly enforces the user_override whitelist.
  {
    AcquisitionSystemOptions opts;
    opts.tier1_overrides_json =
        R"({"max_samples_per_capture":262144,"preview_slab_count":3,"capture_ring_slabs":5})";
    AcquisitionSystem acq_reject(bus, std::move(opts));
    const std::size_t before = observer.config_rejected.snapshot().size();
    const auto res =
        acq_reject.initialize(cfg_path, R"({"capture_ring_slabs":6})");
    REQUIRE_FALSE(res.has_value());
    REQUIRE(res.error().code == SystemErrorCode::InitFailed);
    REQUIRE(observer.config_rejected.wait_for_count(
        before + 1U, std::chrono::milliseconds{2000}));
  }

  // 3. Valid Tier-1 overrides + whitelisted Tier-2 override combine cleanly,
  //    and GetAcquisitionLimits returns active limits over acquisition.control
  //    both at startup and after hot-reload ConfigChanged.
  AcquisitionSystemOptions opts;
  opts.tier1_overrides_json =
      R"({"max_samples_per_capture":262144,"preview_slab_count":2,"capture_ring_slabs":4,"default_envelope_bins":512})";
  AcquisitionSystem acq(bus, std::move(opts));
  REQUIRE(
      acq.initialize(cfg_path, R"({"persist_captures":false})").has_value());
  REQUIRE(acq.start().has_value());

  const auto initial_limits =
      must_request<GetAcquisitionLimits::Response>(bus, GetAcquisitionLimits{});
  REQUIRE(initial_limits.max_samples_per_capture == 262144U);
  REQUIRE(initial_limits.preview_slab_count == 2U);
  REQUIRE(initial_limits.capture_ring_slabs == 4U);
  REQUIRE(initial_limits.default_envelope_bins == 512U);
  REQUIRE_FALSE(initial_limits.persist_captures);

  // Hot-reload default_envelope_bins & persist_captures -> reflected in
  // GetAcquisitionLimits immediately (FIFO-ordered on acquisition.control).
  REQUIRE(bus.publish(ConfigChanged{
                          .target = ConfigTarget::System,
                          .system = "acquisition",
                          .diffs =
                              {
                                  ConfigFieldDiff{
                                      .system = "acquisition",
                                      .field_path = "default_envelope_bins",
                                      .old_value_json = "512",
                                      .new_value_json = "1024",
                                      .requires_restart = false,
                                  },
                                  ConfigFieldDiff{
                                      .system = "acquisition",
                                      .field_path = "persist_captures",
                                      .old_value_json = "false",
                                      .new_value_json = "true",
                                      .requires_restart = false,
                                  },
                              },
                          .revision = 2,
                      })
              .has_value());

  const auto updated_limits =
      must_request<GetAcquisitionLimits::Response>(bus, GetAcquisitionLimits{});
  REQUIRE(updated_limits.max_samples_per_capture == 262144U);
  REQUIRE(updated_limits.preview_slab_count == 2U);
  REQUIRE(updated_limits.capture_ring_slabs == 4U);
  REQUIRE(updated_limits.default_envelope_bins == 1024U);
  REQUIRE(updated_limits.persist_captures);

  REQUIRE(acq.stop().has_value());
}
