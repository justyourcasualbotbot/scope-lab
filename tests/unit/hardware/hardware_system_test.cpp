#include <systems/config/config_types.h>
#include <systems/hardware/hardware_system.h>
#include <systems/hardware/hardware_types.h>
#include <unistd.h>
#include <user_types.h>
#include <ws/bus/bus.h>

#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "details/systems/hardware/device_profile.h"
#include "details/systems/hardware/hardware_worker.h"
#include "details/systems/hardware/ioscilloscope.h"
#include "details/systems/hardware/lease_lock.h"
#include "details/systems/hardware/mock_driver.h"

namespace {

using ws::systems::Health;
using ws::systems::SystemErrorCode;
using ws::systems::hardware::AbortCapture;
using ws::systems::hardware::AcquireHardware;
using ws::systems::hardware::AcquireLease;
using ws::systems::hardware::AcquisitionConfig;
using ws::systems::hardware::AnalogChannelId;
using ws::systems::hardware::ApplyHardwareConfig;
using ws::systems::hardware::BlockCaptureCompleted;
using ws::systems::hardware::BlockCaptureFailed;
using ws::systems::hardware::CapabilitiesUpdated;
using ws::systems::hardware::CaptureBufferTarget;
using ws::systems::hardware::CapturedBlockMetadata;
using ws::systems::hardware::ControlMode;
using ws::systems::hardware::default_acquisition_config;
using ws::systems::hardware::DeviceCapabilities;
using ws::systems::hardware::ExecuteBlockCapture;
using ws::systems::hardware::ExecutePreviewCapture;
using ws::systems::hardware::FlexResBits;
using ws::systems::hardware::ForceReleaseLease;
using ws::systems::hardware::GetCapabilities;
using ws::systems::hardware::GetHardwareStatus;
using ws::systems::hardware::HardwareAcquiredEvent;
using ws::systems::hardware::HardwareConfigApplied;
using ws::systems::hardware::HardwareConfigOperationResult;
using ws::systems::hardware::HardwareErrorCode;
using ws::systems::hardware::HardwareLifecycleResult;
using ws::systems::hardware::HardwareReleasedEvent;
using ws::systems::hardware::HardwareResult;
using ws::systems::hardware::HardwareState;
using ws::systems::hardware::HardwareStatusChanged;
using ws::systems::hardware::HardwareStatusSnapshot;
using ws::systems::hardware::HardwareSystem;
using ws::systems::hardware::HardwareSystemOptions;
using ws::systems::hardware::LeaseChanged;
using ws::systems::hardware::LeaseOperationResult;
using ws::systems::hardware::NotifyWsClientDisconnected;
using ws::systems::hardware::ReleaseHardware;
using ws::systems::hardware::ReleaseLease;
using ws::systems::hardware::ValidateHardwareConfig;
using ws::systems::hardware::detail::HardwareWorker;
using ws::systems::hardware::detail::HardwareWorkerConfig;
using ws::systems::hardware::detail::IOscilloscope;
using ws::systems::hardware::detail::LeaseExpiryResult;
using ws::systems::hardware::detail::LeaseLock;
using ws::systems::hardware::detail::MockDriver;
using ws::systems::hardware::detail::MockDriverConfig;

class FakeClock {
 public:
  explicit FakeClock(std::int64_t start_ns = 1'000'000'000'000LL)
      : now_ns_(start_ns) {}

  [[nodiscard]] std::chrono::steady_clock::time_point now() const noexcept {
    return std::chrono::steady_clock::time_point{
        std::chrono::nanoseconds{now_ns_.load(std::memory_order_acquire)}};
  }

  void advance_ms(std::int64_t ms) noexcept {
    now_ns_.fetch_add(ms * 1'000'000LL, std::memory_order_acq_rel);
  }

  void advance_s(std::int64_t seconds) noexcept {
    advance_ms(seconds * 1000LL);
  }

  [[nodiscard]] ws::systems::hardware::ClockNowFn fn() const {
    return [this]() { return now(); };
  }

 private:
  std::atomic<std::int64_t> now_ns_;
};

class TempDir {
 public:
  TempDir() {
    std::string tmpl =
        (std::filesystem::temp_directory_path() / "scope_lab_hw_test_XXXXXX")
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

 private:
  mutable std::mutex mutex_;
  std::condition_variable cv_;
  std::vector<EventT> events_;
};

struct HardwareBusObserver {
  std::shared_ptr<ws::Endpoint> endpoint;
  EventCollector<HardwareConfigApplied> config_applied;
  EventCollector<HardwareStatusChanged> status_changed;
  EventCollector<CapabilitiesUpdated> caps_updated;
  EventCollector<LeaseChanged> lease_changed;
  EventCollector<HardwareReleasedEvent> released;
  EventCollector<HardwareAcquiredEvent> acquired;
  EventCollector<BlockCaptureCompleted> capture_completed;
  EventCollector<BlockCaptureFailed> capture_failed;
  EventCollector<ws::systems::config::ConfigRejected> config_rejected;
  std::vector<ws::SubscriptionHandle> handles;

  explicit HardwareBusObserver(ws::Bus& bus) {
    auto ep = bus.create_endpoint(ws::EndpointConfig{
        .name = "hw_test_observer",
        .queue_capacity = 256,
        .overflow_policy = ws::OverflowPolicy::DropOldest,
    });
    REQUIRE(ep.has_value());
    endpoint = std::move(*ep);

    auto sub = [&](auto res) {
      REQUIRE(res.has_value());
      handles.push_back(std::move(*res));
    };

    sub(bus.subscribe<HardwareConfigApplied>(
        endpoint,
        [this](const HardwareConfigApplied& ev) { config_applied.push(ev); }));
    sub(bus.subscribe<HardwareStatusChanged>(
        endpoint,
        [this](const HardwareStatusChanged& ev) { status_changed.push(ev); }));
    sub(bus.subscribe<CapabilitiesUpdated>(
        endpoint,
        [this](const CapabilitiesUpdated& ev) { caps_updated.push(ev); }));
    sub(bus.subscribe<LeaseChanged>(
        endpoint, [this](const LeaseChanged& ev) { lease_changed.push(ev); }));
    sub(bus.subscribe<HardwareReleasedEvent>(
        endpoint,
        [this](const HardwareReleasedEvent& ev) { released.push(ev); }));
    sub(bus.subscribe<HardwareAcquiredEvent>(
        endpoint,
        [this](const HardwareAcquiredEvent& ev) { acquired.push(ev); }));
    sub(bus.subscribe<BlockCaptureCompleted>(
        endpoint, [this](const BlockCaptureCompleted& ev) {
          capture_completed.push(ev);
        }));
    sub(bus.subscribe<BlockCaptureFailed>(
        endpoint,
        [this](const BlockCaptureFailed& ev) { capture_failed.push(ev); }));
    sub(bus.subscribe<ws::systems::config::ConfigRejected>(
        endpoint, [this](const ws::systems::config::ConfigRejected& ev) {
          config_rejected.push(ev);
        }));

    REQUIRE(endpoint->start_worker().has_value());
  }

  ~HardwareBusObserver() {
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

// Fault-injectable hanging / DriverError IOscilloscope wrapper around
// MockDriver for deterministic watchdog, QueueFull, and DriverError tests.
class ControllableDriver final : public IOscilloscope {
 public:
  explicit ControllableDriver(MockDriverConfig cfg) : inner_(std::move(cfg)) {}

  HardwareResult<void> open() override { return inner_.open(); }
  HardwareResult<void> close() override { return inner_.close(); }
  [[nodiscard]] bool is_open() const noexcept override {
    return inner_.is_open();
  }
  [[nodiscard]] HardwareResult<DeviceCapabilities> query_capabilities()
      const override {
    return inner_.query_capabilities();
  }
  [[nodiscard]] HardwareResult<AcquisitionConfig> validate_config(
      const AcquisitionConfig& config) const override {
    return inner_.validate_config(config);
  }
  HardwareResult<AcquisitionConfig> apply_config(
      const AcquisitionConfig& config) override {
    if (fail_driver_error_.load(std::memory_order_acquire)) {
      return std::unexpected(ws::make_error(HardwareErrorCode::DriverError,
                                            "Injected driver error",
                                            "controllable_driver"));
    }
    return inner_.apply_config(config);
  }

  HardwareResult<CapturedBlockMetadata> arm_and_capture_into(
      const CaptureBufferTarget& target, std::uint32_t timeout_ms,
      std::stop_token stop_token) override {
    if (fail_driver_error_.load(std::memory_order_acquire)) {
      return std::unexpected(ws::make_error(HardwareErrorCode::DriverError,
                                            "Injected capture driver error",
                                            "controllable_driver"));
    }

    if (hang_until_abort_.load(std::memory_order_acquire)) {
      const std::uint32_t start_aborts =
          abort_count_.load(std::memory_order_acquire);
      std::stop_callback cb(stop_token, [this]() {
        {
          std::scoped_lock lk(mutex_);
        }
        cv_.notify_all();
      });

      std::unique_lock lk(mutex_);
      entered_capture_ = true;
      cv_.notify_all();
      cv_.wait(lk, [&]() {
        return abort_count_.load(std::memory_order_acquire) != start_aborts ||
               stop_token.stop_requested() ||
               !hang_until_abort_.load(std::memory_order_acquire);
      });
      const bool was_aborted =
          abort_count_.load(std::memory_order_acquire) != start_aborts ||
          stop_token.stop_requested();
      entered_capture_ = false;
      if (was_aborted) {
        return std::unexpected(ws::make_error(
            HardwareErrorCode::CaptureAborted,
            "ControllableDriver capture aborted", "controllable_driver"));
      }
    }

    return inner_.arm_and_capture_into(target, timeout_ms, stop_token);
  }

  void abort_capture() noexcept override {
    abort_count_.fetch_add(1, std::memory_order_acq_rel);
    {
      std::scoped_lock lk(mutex_);
    }
    cv_.notify_all();
    inner_.abort_capture();
  }

  void set_fail_driver_error(bool enabled) noexcept {
    fail_driver_error_.store(enabled, std::memory_order_release);
  }

  void set_hang_until_abort(bool enabled) noexcept {
    {
      std::scoped_lock lk(mutex_);
      hang_until_abort_.store(enabled, std::memory_order_release);
    }
    cv_.notify_all();
  }

  [[nodiscard]] bool wait_until_in_capture(std::chrono::milliseconds timeout) {
    std::unique_lock lk(mutex_);
    return cv_.wait_for(lk, timeout, [&]() { return entered_capture_; });
  }

  [[nodiscard]] std::uint32_t abort_count() const noexcept {
    return abort_count_.load(std::memory_order_acquire);
  }

  MockDriver& mock() noexcept { return inner_; }

 private:
  MockDriver inner_;
  std::atomic<bool> fail_driver_error_{false};
  std::atomic<bool> hang_until_abort_{false};
  std::atomic<std::uint32_t> abort_count_{0};
  std::mutex mutex_;
  std::condition_variable cv_;
  bool entered_capture_ = false;
};

template <typename ReplyT, typename ReqT>
ReplyT must_request(ws::Bus& bus, ReqT req) {
  auto res = bus.send_request<ReplyT>(std::move(req), {},
                                      std::chrono::milliseconds{5000});
  REQUIRE(res.has_value());
  return std::move(*res);
}

const std::filesystem::path kHardwareConfigPath =
    "config/systems/hardware.json";
const std::filesystem::path kProfilesDir = "config/profiles";

}  // namespace

TEST_CASE("HardwareSystem lifecycle, config validation & unknown variant",
          "[hardware][system][lifecycle]") {
  ws::Bus bus;
  HardwareSystem hw(bus);

  REQUIRE(hw.name() == "hardware");
  REQUIRE(hw.version() == "0.1.0");
  REQUIRE(hw.health().state == Health::Stopped);

  // Start before initialize must fail with InvalidState.
  auto early_start = hw.start();
  REQUIRE_FALSE(early_start.has_value());
  REQUIRE(early_start.error().code == SystemErrorCode::InvalidState);

  // Non-whitelisted override (profiles_dir) must fail loud with InitFailed.
  auto bad_override =
      hw.initialize(kHardwareConfigPath, R"({"profiles_dir": "/tmp/nope"})");
  REQUIRE_FALSE(bad_override.has_value());
  REQUIRE(bad_override.error().code == SystemErrorCode::InitFailed);
  REQUIRE(hw.health().state == Health::Failed);

  // PicoDriver requested when SCOPED_DRIVER_PICO=OFF must fail loud.
  auto pico_init = hw.initialize(kHardwareConfigPath, R"({"driver": "pico"})");
  REQUIRE_FALSE(pico_init.has_value());
  REQUIRE(pico_init.error().code == SystemErrorCode::InitFailed);

  // Valid initialize + start + double-start rejection + idempotent stop.
  REQUIRE(hw.initialize(kHardwareConfigPath, "{}").has_value());
  REQUIRE(hw.health().state == Health::Stopped);
  REQUIRE(hw.start().has_value());
  REQUIRE(hw.health().state == Health::Healthy);

  auto dup_start = hw.start();
  REQUIRE_FALSE(dup_start.has_value());
  REQUIRE(dup_start.error().code == SystemErrorCode::InvalidState);

  auto caps = must_request<DeviceCapabilities>(bus, GetCapabilities{});
  REQUIRE(caps.profile_matched);
  REQUIRE(caps.variant == "5444DMSO");
  REQUIRE(caps.digital_mso_supported);

  auto status = must_request<HardwareStatusSnapshot>(bus, GetHardwareStatus{});
  REQUIRE(status.state == HardwareState::Idle);
  REQUIRE(status.config_revision == 1);
  REQUIRE(status.lease.mode == ControlMode::Observe);

  REQUIRE(hw.stop().has_value());
  REQUIRE(hw.health().state == Health::Stopped);
  REQUIRE(hw.stop().has_value());  // Double-stop safe.

  // Unknown variant falls back conservatively with Health::Degraded.
  HardwareSystem unknown_hw(bus);
  REQUIRE(
      unknown_hw.initialize(kHardwareConfigPath, R"({"mock_profile": "9999X"})")
          .has_value());
  REQUIRE(unknown_hw.start().has_value());
  REQUIRE(unknown_hw.health().state == Health::Degraded);
  REQUIRE_FALSE(unknown_hw.capabilities().profile_matched);
  REQUIRE(unknown_hw.stop().has_value());
}

TEST_CASE("LeaseLock reports lease times as Unix time", "[hardware][lease]") {
  const auto unix_now_ns = []() {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::system_clock::now().time_since_epoch())
            .count());
  };
  LeaseLock lock(60, 10);
  const std::uint64_t before = unix_now_ns();
  const auto acquired = lock.acquire("holder");
  const std::uint64_t after = unix_now_ns();
  REQUIRE(acquired.has_value());
  constexpr std::uint64_t kSlackNs = 1'000'000'000ULL;
  CHECK(acquired->status.acquired_at_ns + kSlackNs >= before);
  CHECK(acquired->status.acquired_at_ns <= after + kSlackNs);
  CHECK(acquired->status.expires_at_ns - acquired->status.acquired_at_ns ==
        60'000'000'000ULL);
  // Repeated reads must not jitter.
  CHECK(lock.status().acquired_at_ns == acquired->status.acquired_at_ns);
  CHECK(lock.force_release().status.expires_at_ns == 0U);
}

TEST_CASE("LeaseLock injectable clock: Observe, Manual, idle & WS grace expiry",
          "[hardware][lease]") {
  FakeClock clock;
  LeaseLock lock(60, 10, clock.fn());

  // Default Observe mode.
  REQUIRE(lock.status().mode == ControlMode::Observe);
  REQUIRE(lock.check_write_allowed(std::nullopt).has_value());

  // Empty holder rejected with ConfigInvalid.
  auto empty_res = lock.acquire("", std::nullopt, false);
  REQUIRE_FALSE(empty_res.has_value());
  REQUIRE(empty_res.error().code == HardwareErrorCode::ConfigInvalid);

  // renew_only in Observe mode fails with LeaseNotOwned.
  auto renew_obs = lock.acquire("ui-1", std::nullopt, true);
  REQUIRE_FALSE(renew_obs.has_value());
  REQUIRE(renew_obs.error().code == HardwareErrorCode::LeaseNotOwned);

  // Acquire Manual lease.
  auto acq = lock.acquire("ui-1", std::optional<std::string>{"ws-1"}, false);
  REQUIRE(acq.has_value());
  REQUIRE(acq->state_changed);
  REQUIRE(acq->status.mode == ControlMode::Manual);
  REQUIRE(acq->status.holder_id == "ui-1");
  REQUIRE(acq->status.ws_client_id == "ws-1");
  REQUIRE(acq->status.remaining_s == 60.0);

  // Foreign acquire and foreign writes rejected with ManualLockActive.
  auto foreign_acq = lock.acquire("ui-2", std::nullopt, false);
  REQUIRE_FALSE(foreign_acq.has_value());
  REQUIRE(foreign_acq.error().code == HardwareErrorCode::ManualLockActive);

  auto agent_write = lock.check_write_allowed(std::nullopt);
  REQUIRE_FALSE(agent_write.has_value());
  REQUIRE(agent_write.error().code == HardwareErrorCode::ManualLockActive);

  // Owner write succeeds and extends idle deadline.
  clock.advance_s(40);
  REQUIRE(lock.check_write_allowed(std::string_view{"ui-1"}).has_value());
  REQUIRE(lock.status().remaining_s == 60.0);

  // Non-owner release rejected with LeaseNotOwned.
  auto bad_rel = lock.release("ui-2");
  REQUIRE_FALSE(bad_rel.has_value());
  REQUIRE(bad_rel.error().code == HardwareErrorCode::LeaseNotOwned);

  // WS disconnect tightens deadline to ws_disconnect_grace_s (10s).
  REQUIRE(lock.on_ws_client_disconnected("ws-1"));
  REQUIRE(lock.status().remaining_s == 10.0);

  clock.advance_s(10);
  const LeaseExpiryResult ws_exp = lock.evaluate_expiry();
  REQUIRE(ws_exp.expired);
  REQUIRE(ws_exp.reason == "ws_disconnect_grace_expired");
  REQUIRE(ws_exp.status.mode == ControlMode::Observe);

  // Re-acquire and verify idle_timeout auto-expiry.
  REQUIRE(lock.acquire("ui-1", std::nullopt, false).has_value());
  clock.advance_s(61);
  const LeaseExpiryResult idle_exp = lock.evaluate_expiry();
  REQUIRE(idle_exp.expired);
  REQUIRE(idle_exp.reason == "idle_timeout");
  REQUIRE(idle_exp.status.mode == ControlMode::Observe);

  // ForceReleaseLease unconditionally reverts Manual -> Observe.
  REQUIRE(lock.acquire("ui-1", std::nullopt, false).has_value());
  const auto forced = lock.force_release("admin override");
  REQUIRE(forced.state_changed);
  REQUIRE(forced.change_reason == "admin override");
  REQUIRE(forced.status.mode == ControlMode::Observe);
  REQUIRE_FALSE(lock.force_release("idempotent").state_changed);
}

TEST_CASE("HardwareSystem covers all 12 HardwareErrorCode values explicitly",
          "[hardware][errors]") {
  FakeClock clock;
  ws::Bus bus;
  HardwareBusObserver observer(bus);

  ControllableDriver* raw_driver = nullptr;
  HardwareSystemOptions opts;
  opts.clock_now = clock.fn();
  opts.driver_factory = [&]() -> std::unique_ptr<IOscilloscope> {
    MockDriverConfig cfg;
    cfg.variant = "5444DMSO";
    cfg.profiles_dir = kProfilesDir;
    auto drv = std::make_unique<ControllableDriver>(std::move(cfg));
    raw_driver = drv.get();
    return drv;
  };

  HardwareSystem hw(bus, std::move(opts));
  REQUIRE(hw.initialize(kHardwareConfigPath, "{}").has_value());
  REQUIRE(hw.start().has_value());
  REQUIRE(raw_driver != nullptr);

  std::vector<std::int16_t> ch_a(4096, 0);
  CaptureBufferTarget target;
  target.analog[0] = std::span<std::int16_t>(ch_a);

  // 1. ConfigInvalid (16-bit FlexRes with 2 analog channels; bad timeout_ms).
  {
    AcquisitionConfig bad_cfg = default_acquisition_config();
    bad_cfg.resolution_bits = FlexResBits::Bits16;
    bad_cfg.channels[1].enabled = true;
    auto val_res = must_request<HardwareResult<HardwareConfigOperationResult>>(
        bus, ValidateHardwareConfig{.config = bad_cfg});
    REQUIRE_FALSE(val_res.has_value());
    REQUIRE(val_res.error().code == HardwareErrorCode::ConfigInvalid);

    auto bad_timeout = must_request<HardwareResult<CapturedBlockMetadata>>(
        bus, ExecuteBlockCapture{
                 .target = target, .timeout_ms = 0U, .request_id = "bad-to"});
    REQUIRE_FALSE(bad_timeout.has_value());
    REQUIRE(bad_timeout.error().code == HardwareErrorCode::ConfigInvalid);
  }

  // 2. ConfigRevisionMismatch (Validate, Apply, ExecuteBlockCapture).
  {
    const AcquisitionConfig valid_cfg = default_acquisition_config();
    auto val_mismatch =
        must_request<HardwareResult<HardwareConfigOperationResult>>(
            bus, ValidateHardwareConfig{.config = valid_cfg,
                                        .expected_config_revision = 999});
    REQUIRE_FALSE(val_mismatch.has_value());
    REQUIRE(val_mismatch.error().code ==
            HardwareErrorCode::ConfigRevisionMismatch);

    auto app_mismatch =
        must_request<HardwareResult<HardwareConfigOperationResult>>(
            bus, ApplyHardwareConfig{.config = valid_cfg,
                                     .expected_config_revision = 999});
    REQUIRE_FALSE(app_mismatch.has_value());
    REQUIRE(app_mismatch.error().code ==
            HardwareErrorCode::ConfigRevisionMismatch);

    auto cap_mismatch = must_request<HardwareResult<CapturedBlockMetadata>>(
        bus, ExecuteBlockCapture{.target = target,
                                 .expected_config_revision = 999,
                                 .request_id = "bad-rev"});
    REQUIRE_FALSE(cap_mismatch.has_value());
    REQUIRE(cap_mismatch.error().code ==
            HardwareErrorCode::ConfigRevisionMismatch);
  }

  // 3. LeaseNotOwned + 4. ManualLockActive.
  {
    auto not_owned = must_request<HardwareResult<LeaseOperationResult>>(
        bus, ReleaseLease{.holder_id = "nobody"});
    REQUIRE_FALSE(not_owned.has_value());
    REQUIRE(not_owned.error().code == HardwareErrorCode::LeaseNotOwned);

    auto acq = must_request<HardwareResult<LeaseOperationResult>>(
        bus, AcquireLease{.holder_id = "browser-1",
                          .ws_client_id = std::string("ws-42")});
    REQUIRE(acq.has_value());
    REQUIRE(acq->lease.mode == ControlMode::Manual);

    auto blocked_apply =
        must_request<HardwareResult<HardwareConfigOperationResult>>(
            bus, ApplyHardwareConfig{.config = default_acquisition_config()});
    REQUIRE_FALSE(blocked_apply.has_value());
    REQUIRE(blocked_apply.error().code == HardwareErrorCode::ManualLockActive);

    auto blocked_cap = must_request<HardwareResult<CapturedBlockMetadata>>(
        bus, ExecuteBlockCapture{.target = target, .request_id = "locked-cap"});
    REQUIRE_FALSE(blocked_cap.has_value());
    REQUIRE(blocked_cap.error().code == HardwareErrorCode::ManualLockActive);

    // NotifyWsClientDisconnected + clock advance triggers ws_disconnect_grace.
    REQUIRE(
        bus.send_command(NotifyWsClientDisconnected{.ws_client_id = "ws-42"})
            .has_value());
    // Wait until control endpoint processed disconnect command before advancing
    // clock by observing status.
    auto mid_status =
        must_request<HardwareStatusSnapshot>(bus, GetHardwareStatus{});
    REQUIRE(mid_status.lease.remaining_s <= 15.0);

    clock.advance_s(16);
    REQUIRE(observer.lease_changed.wait_for_count(
        2, std::chrono::milliseconds{1000}));
    const auto lease_events = observer.lease_changed.snapshot();
    REQUIRE(lease_events.back().lease.mode == ControlMode::Observe);
    REQUIRE(lease_events.back().reason == "ws_disconnect_grace_expired");
  }

  // 5. DriverError (fault-injected IOscilloscope failure).
  {
    raw_driver->set_fail_driver_error(true);
    auto drv_err = must_request<HardwareResult<CapturedBlockMetadata>>(
        bus, ExecuteBlockCapture{.target = target, .request_id = "drv-err"});
    REQUIRE_FALSE(drv_err.has_value());
    REQUIRE(drv_err.error().code == HardwareErrorCode::DriverError);
    REQUIRE(hw.health().state == Health::Degraded);
    raw_driver->set_fail_driver_error(false);
  }

  // 6. DeviceNotFound (fault-injected disconnect).
  {
    raw_driver->mock().set_inject_disconnect(true);
    auto disc_err = must_request<HardwareResult<CapturedBlockMetadata>>(
        bus, ExecuteBlockCapture{.target = target, .request_id = "disc-err"});
    REQUIRE_FALSE(disc_err.has_value());
    REQUIRE(disc_err.error().code == HardwareErrorCode::DeviceNotFound);
    raw_driver->mock().set_inject_disconnect(false);
  }

  // 7. CaptureTimeout (deterministic watchdog firing via FakeClock).
  {
    raw_driver->set_hang_until_abort(true);
    const std::uint32_t aborts_before = raw_driver->abort_count();
    auto cap_future = std::async(std::launch::async, [&]() {
      return must_request<HardwareResult<CapturedBlockMetadata>>(
          bus, ExecuteBlockCapture{
                   .target = target,
                   .timeout_ms = 5000U,
                   .request_id = "watchdog-timeout",
               });
    });

    REQUIRE(raw_driver->wait_until_in_capture(std::chrono::milliseconds{2000}));
    clock.advance_ms(5001);

    auto timeout_res = cap_future.get();
    REQUIRE_FALSE(timeout_res.has_value());
    REQUIRE(timeout_res.error().code == HardwareErrorCode::CaptureTimeout);
    REQUIRE(raw_driver->abort_count() > aborts_before);
    raw_driver->set_hang_until_abort(false);
  }

  // 8. CaptureAborted + 9. HardwareReleased + 10. DeviceBusy.
  {
    raw_driver->set_hang_until_abort(true);
    auto cap_future = std::async(std::launch::async, [&]() {
      return must_request<HardwareResult<CapturedBlockMetadata>>(
          bus, ExecuteBlockCapture{
                   .target = target,
                   .timeout_ms = 30000U,
                   .request_id = "abort-via-release",
               });
    });

    REQUIRE(raw_driver->wait_until_in_capture(std::chrono::milliseconds{2000}));
    auto rel_res = must_request<HardwareResult<HardwareLifecycleResult>>(
        bus, ReleaseHardware{.reason = "picoscope7 handoff"});
    REQUIRE(rel_res.has_value());
    REQUIRE(rel_res->released);
    REQUIRE(rel_res->hardware_state == HardwareState::Released);

    auto aborted_res = cap_future.get();
    REQUIRE_FALSE(aborted_res.has_value());
    REQUIRE(aborted_res.error().code == HardwareErrorCode::CaptureAborted);
    raw_driver->set_hang_until_abort(false);

    // Mutating operations fail fast with HardwareReleased.
    auto rel_apply =
        must_request<HardwareResult<HardwareConfigOperationResult>>(
            bus, ApplyHardwareConfig{.config = default_acquisition_config()});
    REQUIRE_FALSE(rel_apply.has_value());
    REQUIRE(rel_apply.error().code == HardwareErrorCode::HardwareReleased);

    auto rel_cap = must_request<HardwareResult<CapturedBlockMetadata>>(
        bus, ExecuteBlockCapture{.target = target, .request_id = "rel-cap"});
    REQUIRE_FALSE(rel_cap.has_value());
    REQUIRE(rel_cap.error().code == HardwareErrorCode::HardwareReleased);

    // AcquireHardware while busy fails with DeviceBusy.
    raw_driver->mock().set_inject_open_busy(true);
    auto busy_acq = must_request<HardwareResult<HardwareLifecycleResult>>(
        bus, AcquireHardware{.reason = "reclaim"});
    REQUIRE_FALSE(busy_acq.has_value());
    REQUIRE(busy_acq.error().code == HardwareErrorCode::DeviceBusy);
    raw_driver->mock().set_inject_open_busy(false);

    // AcquireHardware recovers cleanly.
    auto ok_acq = must_request<HardwareResult<HardwareLifecycleResult>>(
        bus, AcquireHardware{.reason = "reclaim"});
    REQUIRE(ok_acq.has_value());
    REQUIRE_FALSE(ok_acq->released);
    REQUIRE(ok_acq->hardware_state == HardwareState::Idle);
    REQUIRE(hw.health().state == Health::Healthy);
  }

  REQUIRE(hw.stop().has_value());

  // 11. ProfileLoadFailed (corrupt profile dir).
  {
    TempDir tmp;
    (void)tmp.write_file("profiles/corrupt.json", "{ not valid json");
    auto bad_profile =
        ws::systems::hardware::detail::find_device_profile_for_variant(
            tmp.path() / "profiles", "5444DMSO");
    REQUIRE_FALSE(bad_profile.has_value());
    REQUIRE(bad_profile.error().code == HardwareErrorCode::ProfileLoadFailed);
  }

  // 12. QueueFull (bounded HardwareWorker queue saturation).
  {
    MockDriverConfig cfg;
    cfg.variant = "5444DMSO";
    cfg.profiles_dir = kProfilesDir;
    auto drv = std::make_unique<ControllableDriver>(std::move(cfg));
    ControllableDriver* drv_ptr = drv.get();

    HardwareWorkerConfig wcfg;
    wcfg.max_queue_depth = 2;
    wcfg.profiles_dir = kProfilesDir;
    HardwareWorker worker(std::move(drv), std::move(wcfg));
    REQUIRE(worker.start(default_acquisition_config()).has_value());

    drv_ptr->set_hang_until_abort(true);
    auto f1 = worker.enqueue_block_capture(target, std::nullopt, 30000);
    REQUIRE(f1.has_value());
    REQUIRE(drv_ptr->wait_until_in_capture(std::chrono::milliseconds{2000}));

    // Fill bounded queue (capacity = 2).
    auto f2 = worker.enqueue_block_capture(target, std::nullopt, 5000);
    auto f3 = worker.enqueue_block_capture(target, std::nullopt, 5000);
    REQUIRE(f2.has_value());
    REQUIRE(f3.has_value());

    // Next submission must immediately fail with QueueFull without blocking.
    auto f4 = worker.enqueue_block_capture(target, std::nullopt, 5000);
    REQUIRE_FALSE(f4.has_value());
    REQUIRE(f4.error().code == HardwareErrorCode::QueueFull);

    // Stop aborts in-flight capture and fails queued captures cleanly.
    worker.stop();
    auto r1 = f1->get();
    auto r2 = f2->get();
    auto r3 = f3->get();
    REQUIRE_FALSE(r1.has_value());
    REQUIRE(r1.error().code == HardwareErrorCode::CaptureAborted);
    REQUIRE_FALSE(r2.has_value());
    REQUIRE(r2.error().code == HardwareErrorCode::CaptureAborted);
    REQUIRE_FALSE(r3.has_value());
    REQUIRE(r3.error().code == HardwareErrorCode::CaptureAborted);
  }
}

TEST_CASE("HardwareSystem zero-copy capture & preview pause/resume",
          "[hardware][capture][preview]") {
  ws::Bus bus;
  HardwareBusObserver observer(bus);
  HardwareSystem hw(bus);
  REQUIRE(hw.initialize(kHardwareConfigPath, "{}").has_value());
  REQUIRE(hw.start().has_value());

  std::vector<std::int16_t> analog_a(4096, 0);
  const std::int16_t* original_ptr = analog_a.data();
  CaptureBufferTarget target;
  target.analog[0] = std::span<std::int16_t>(analog_a);

  const auto preview_frames = [&](int count) {
    for (int i = 0; i < count; ++i) {
      REQUIRE(must_request<HardwareResult<CapturedBlockMetadata>>(
                  bus, ExecutePreviewCapture{.target = target})
                  .has_value());
    }
  };
  preview_frames(5);

  auto cap = must_request<HardwareResult<CapturedBlockMetadata>>(
      bus, ExecuteBlockCapture{.target = target, .request_id = "zc-1"});
  REQUIRE(cap.has_value());
  REQUIRE(cap->num_samples == 4096);
  REQUIRE(cap->analog_scale_count == 1);
  REQUIRE(analog_a.data() == original_ptr);

  bool has_nonzero = false;
  for (std::int16_t sample : analog_a) {
    if (sample != 0) {
      has_nonzero = true;
      break;
    }
  }
  REQUIRE(has_nonzero);

  // The state holds Previewing between frames and around the block capture,
  // and returns to Idle by itself once the frames stop.
  CHECK(hw.status_snapshot().state == HardwareState::Previewing);
  preview_frames(5);
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds{4000};
  // The state is set before its event is published, so wait for the event.
  const auto last_event_is_idle = [&observer]() {
    const auto events = observer.status_changed.snapshot();
    return !events.empty() && events.back().state == HardwareState::Idle;
  };
  while (!last_event_is_idle() && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds{5});
  }
  REQUIRE(hw.status_snapshot().state == HardwareState::Idle);
  std::vector<HardwareState> states;
  for (const auto& ev : observer.status_changed.snapshot()) {
    if (states.empty() || states.back() != ev.state) {
      states.push_back(ev.state);
    }
  }
  const std::vector<HardwareState> expected_tail{
      HardwareState::Previewing, HardwareState::Capturing,
      HardwareState::Previewing, HardwareState::Idle};
  REQUIRE(states.size() >= expected_tail.size());
  CHECK(std::equal(expected_tail.rbegin(), expected_tail.rend(),
                   states.rbegin()));
  REQUIRE(hw.stop().has_value());
}

TEST_CASE("HardwareSystem TSan concurrent bus stress",
          "[hardware][concurrency]") {
  ws::Bus bus;
  HardwareSystem hw(bus);
  REQUIRE(hw.initialize(kHardwareConfigPath, "{}").has_value());
  REQUIRE(hw.start().has_value());

  std::atomic<bool> failed{false};
  constexpr int kIterations = 25;

  std::thread t_status([&]() {
    for (int i = 0; i < kIterations; ++i) {
      auto st = bus.send_request<HardwareStatusSnapshot>(
          GetHardwareStatus{}, {}, std::chrono::milliseconds{2000});
      auto caps = bus.send_request<DeviceCapabilities>(
          GetCapabilities{}, {}, std::chrono::milliseconds{2000});
      if (!st.has_value() || !caps.has_value()) {
        failed.store(true, std::memory_order_release);
      }
    }
  });

  std::thread t_validate([&]() {
    const AcquisitionConfig cfg = default_acquisition_config();
    for (int i = 0; i < kIterations; ++i) {
      auto res =
          bus.send_request<HardwareResult<HardwareConfigOperationResult>>(
              ValidateHardwareConfig{.config = cfg}, {},
              std::chrono::milliseconds{2000});
      if (!res.has_value() || !res->has_value()) {
        failed.store(true, std::memory_order_release);
      }
    }
  });

  std::thread t_lease([&]() {
    for (int i = 0; i < kIterations; ++i) {
      auto acq = bus.send_request<HardwareResult<LeaseOperationResult>>(
          AcquireLease{.holder_id = "stress-ui"}, {},
          std::chrono::milliseconds{2000});
      auto rel = bus.send_request<HardwareResult<LeaseOperationResult>>(
          ReleaseLease{.holder_id = "stress-ui"}, {},
          std::chrono::milliseconds{2000});
      if (!acq.has_value() || !rel.has_value()) {
        failed.store(true, std::memory_order_release);
      }
    }
  });

  std::thread t_capture([&]() {
    std::vector<std::int16_t> buf(4096, 0);
    CaptureBufferTarget target;
    target.analog[0] = std::span<std::int16_t>(buf);
    for (int i = 0; i < kIterations; ++i) {
      auto res = bus.send_request<HardwareResult<CapturedBlockMetadata>>(
          ExecuteBlockCapture{.target = target, .request_id = "stress"}, {},
          std::chrono::milliseconds{2000});
      if (!res.has_value() ||
          (!res->has_value() &&
           res->error().code != HardwareErrorCode::ManualLockActive)) {
        failed.store(true, std::memory_order_release);
      }
    }
  });

  t_status.join();
  t_validate.join();
  t_lease.join();
  t_capture.join();

  REQUIRE_FALSE(failed.load(std::memory_order_acquire));
  REQUIRE(hw.stop().has_value());
}

namespace {

// Strict IOscilloscope wrapper asserting abort_capture() never overlaps close()
// and never runs while closed, for Gate 3.5 Findings #1 & #8 TSan testing.
class StrictLifecycleDriver final : public IOscilloscope {
 public:
  explicit StrictLifecycleDriver(MockDriverConfig cfg)
      : inner_(std::move(cfg)) {}

  HardwareResult<void> open() override { return inner_.open(); }

  HardwareResult<void> close() override {
    in_close_.store(true, std::memory_order_release);
    if (in_abort_.load(std::memory_order_acquire)) {
      overlap_detected_.store(true, std::memory_order_release);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds{2});
    auto res = inner_.close();
    if (in_abort_.load(std::memory_order_acquire)) {
      overlap_detected_.store(true, std::memory_order_release);
    }
    in_close_.store(false, std::memory_order_release);
    return res;
  }

  [[nodiscard]] bool is_open() const noexcept override {
    return inner_.is_open();
  }

  [[nodiscard]] HardwareResult<DeviceCapabilities> query_capabilities()
      const override {
    return inner_.query_capabilities();
  }

  [[nodiscard]] HardwareResult<AcquisitionConfig> validate_config(
      const AcquisitionConfig& config) const override {
    return inner_.validate_config(config);
  }

  HardwareResult<AcquisitionConfig> apply_config(
      const AcquisitionConfig& config) override {
    return inner_.apply_config(config);
  }

  HardwareResult<CapturedBlockMetadata> arm_and_capture_into(
      const CaptureBufferTarget& target, std::uint32_t timeout_ms,
      std::stop_token stop_token) override {
    if (hang_next_.exchange(false, std::memory_order_acq_rel)) {
      std::stop_callback cb(stop_token, [this]() {
        {
          std::scoped_lock lk(mutex_);
          aborted_flag_ = true;
        }
        cv_.notify_all();
      });
      std::unique_lock lk(mutex_);
      entered_capture_ = true;
      cv_.notify_all();
      cv_.wait(lk,
               [&]() { return aborted_flag_ || stop_token.stop_requested(); });
      aborted_flag_ = false;
      entered_capture_ = false;
      return std::unexpected(ws::make_error(HardwareErrorCode::CaptureAborted,
                                            "StrictLifecycleDriver aborted",
                                            "strict_driver"));
    }
    return inner_.arm_and_capture_into(target, timeout_ms, stop_token);
  }

  void abort_capture() noexcept override {
    in_abort_.store(true, std::memory_order_release);
    if (in_close_.load(std::memory_order_acquire)) {
      overlap_detected_.store(true, std::memory_order_release);
    }
    if (!inner_.is_open()) {
      abort_while_closed_.store(true, std::memory_order_release);
    }
    {
      std::scoped_lock lk(mutex_);
      aborted_flag_ = true;
    }
    cv_.notify_all();
    inner_.abort_capture();
    if (in_close_.load(std::memory_order_acquire)) {
      overlap_detected_.store(true, std::memory_order_release);
    }
    in_abort_.store(false, std::memory_order_release);
  }

  void arm_hang_next() noexcept {
    std::scoped_lock lk(mutex_);
    aborted_flag_ = false;
    hang_next_.store(true, std::memory_order_release);
  }

  [[nodiscard]] bool wait_until_in_capture(std::chrono::milliseconds timeout) {
    std::unique_lock lk(mutex_);
    return cv_.wait_for(lk, timeout, [&]() { return entered_capture_; });
  }

  [[nodiscard]] bool overlap_detected() const noexcept {
    return overlap_detected_.load(std::memory_order_acquire);
  }

  [[nodiscard]] bool abort_while_closed() const noexcept {
    return abort_while_closed_.load(std::memory_order_acquire);
  }

 private:
  MockDriver inner_;
  std::atomic<bool> hang_next_{false};
  std::atomic<bool> in_close_{false};
  std::atomic<bool> in_abort_{false};
  std::atomic<bool> overlap_detected_{false};
  std::atomic<bool> abort_while_closed_{false};
  std::mutex mutex_;
  std::condition_variable cv_;
  bool entered_capture_ = false;
  bool aborted_flag_ = false;
};

// Custom IOscilloscope exposing live capabilities wider than ps5444d_mso.json
// (extra 50000 mV voltage range with profile_matched == false) for Finding #5.
class WiderCapabilitiesDriver final : public IOscilloscope {
 public:
  HardwareResult<void> open() override {
    open_ = true;
    return {};
  }

  HardwareResult<void> close() override {
    open_ = false;
    return {};
  }

  [[nodiscard]] bool is_open() const noexcept override { return open_; }

  [[nodiscard]] HardwareResult<DeviceCapabilities> query_capabilities()
      const override {
    DeviceCapabilities caps = MockDriver::build_live_capabilities("5444DMSO");
    caps.profile_matched = false;
    caps.voltage_ranges_mv.push_back(50000U);
    return caps;
  }

  [[nodiscard]] HardwareResult<AcquisitionConfig> validate_config(
      const AcquisitionConfig& config) const override {
    return config;
  }

  HardwareResult<AcquisitionConfig> apply_config(
      const AcquisitionConfig& config) override {
    apply_calls_.fetch_add(1, std::memory_order_acq_rel);
    active_ = config;
    return config;
  }

  HardwareResult<CapturedBlockMetadata> arm_and_capture_into(
      const CaptureBufferTarget& /*target*/, std::uint32_t /*timeout_ms*/,
      std::stop_token /*stop_token*/) override {
    CapturedBlockMetadata meta;
    meta.num_samples = active_.num_samples;
    meta.sample_rate_hz = active_.sample_rate_hz;
    meta.resolution_bits = active_.resolution_bits;
    return meta;
  }

  void abort_capture() noexcept override {}

  [[nodiscard]] std::uint32_t apply_calls() const noexcept {
    return apply_calls_.load(std::memory_order_acquire);
  }

 private:
  bool open_ = false;
  AcquisitionConfig active_ = default_acquisition_config();
  std::atomic<std::uint32_t> apply_calls_{0};
};

}  // namespace

TEST_CASE(
    "HardwareWorker synchronizes abort_capture against close, next capture, "
    "and release_hardware",
    "[hardware][concurrency][gate3_5]") {
  FakeClock clock;
  MockDriverConfig mcfg;
  mcfg.variant = "5444DMSO";
  mcfg.profiles_dir = kProfilesDir;
  auto drv = std::make_unique<StrictLifecycleDriver>(std::move(mcfg));
  StrictLifecycleDriver* raw = drv.get();

  HardwareWorkerConfig wcfg;
  wcfg.profiles_dir = kProfilesDir;
  wcfg.clock_now = clock.fn();
  HardwareWorker worker(std::move(drv), std::move(wcfg));
  REQUIRE(worker.start(default_acquisition_config()).has_value());

  std::vector<std::int16_t> buf(4096, 0);
  CaptureBufferTarget target;
  target.analog[0] = std::span<std::int16_t>(buf);

  // 1. Watchdog timeout on Capture #1 must never spuriously abort Capture #2.
  for (int i = 0; i < 6; ++i) {
    raw->arm_hang_next();
    auto f1 = worker.enqueue_block_capture(target, std::nullopt, 500);
    REQUIRE(f1.has_value());
    REQUIRE(raw->wait_until_in_capture(std::chrono::milliseconds{2000}));

    // Enqueue Capture #2 before firing watchdog on Capture #1 so worker
    // immediately transitions to Capture #2 upon abort.
    auto f2 = worker.enqueue_block_capture(target, std::nullopt, 5000);
    REQUIRE(f2.has_value());

    clock.advance_ms(600);
    const auto r1 = f1->get();
    REQUIRE_FALSE(r1.has_value());
    REQUIRE(r1.error().code == HardwareErrorCode::CaptureTimeout);

    const auto r2 = f2->get();
    REQUIRE(r2.has_value());
    REQUIRE(r2->num_samples == 4096U);
  }

  // 2. Concurrent release_hardware() with freshly queued / active capture must
  // complete immediately without stalling for timeout_ms or overlapping close.
  for (int i = 0; i < 5; ++i) {
    raw->arm_hang_next();
    auto f_cap = worker.enqueue_block_capture(target, std::nullopt, 30000);
    REQUIRE(f_cap.has_value());

    const auto t0 = std::chrono::steady_clock::now();
    const auto rel_res = worker.release_hardware();
    const auto elapsed_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - t0)
            .count();
    REQUIRE(rel_res.has_value());
    REQUIRE(elapsed_ms < 2000);

    const auto cap_res = f_cap->get();
    REQUIRE_FALSE(cap_res.has_value());
    REQUIRE((cap_res.error().code == HardwareErrorCode::CaptureAborted ||
             cap_res.error().code == HardwareErrorCode::HardwareReleased));

    REQUIRE(worker.acquire_hardware(default_acquisition_config()).has_value());
  }

  worker.stop();
  REQUIRE_FALSE(raw->overlap_detected());
  REQUIRE_FALSE(raw->abort_while_closed());
}

TEST_CASE("HardwareWorker stamps captures with the revision they really used",
          "[hardware][revision]") {
  MockDriverConfig mcfg;
  mcfg.variant = "5444DMSO";
  mcfg.profiles_dir = kProfilesDir;
  auto drv = std::make_unique<ControllableDriver>(std::move(mcfg));
  // Everything below queues up behind the first capture.
  drv->mock().set_simulated_delay_ms(100);
  HardwareWorkerConfig wcfg;
  wcfg.profiles_dir = kProfilesDir;
  HardwareWorker worker(std::move(drv), std::move(wcfg));
  REQUIRE(worker.start(default_acquisition_config()).has_value());

  std::vector<std::int16_t> buf(4096, 0);
  CaptureBufferTarget target;
  target.analog[0] = std::span<std::int16_t>(buf);
  auto before = worker.enqueue_block_capture(target, std::nullopt, 5000);
  auto stale = worker.enqueue_block_capture(target, std::nullopt, 5000, 1U);
  auto applied = worker.enqueue_apply_config(default_acquisition_config());
  auto after = worker.enqueue_block_capture(target, std::nullopt, 5000);
  auto outdated = worker.enqueue_block_capture(target, std::nullopt, 5000, 1U);
  auto current = worker.enqueue_block_capture(target, std::nullopt, 5000, 2U);
  auto preview = worker.enqueue_preview_capture(target, std::nullopt, 5000);
  REQUIRE(
      (before && stale && applied && after && outdated && current && preview));

  const auto revision_of = [](auto& future) {
    const auto res = future->get();
    REQUIRE(res.has_value());
    return res->config_revision;
  };
  // The change completes before "after" runs, and never touches "before".
  CHECK(revision_of(before) == 1U);
  CHECK(revision_of(stale) == 1U);
  CHECK(applied->get().has_value());
  CHECK(revision_of(after) == 2U);
  const auto rejected = outdated->get();
  REQUIRE_FALSE(rejected.has_value());
  CHECK(rejected.error().code == HardwareErrorCode::ConfigRevisionMismatch);
  CHECK(revision_of(current) == 2U);
  CHECK(revision_of(preview) == 2U);
  worker.stop();
}

TEST_CASE("HardwareWorker keeps Previewing only for a running preview",
          "[hardware][preview]") {
  MockDriverConfig mcfg;
  mcfg.variant = "5444DMSO";
  mcfg.profiles_dir = kProfilesDir;
  auto drv = std::make_unique<ControllableDriver>(std::move(mcfg));
  ControllableDriver* raw = drv.get();
  HardwareWorkerConfig wcfg;
  wcfg.profiles_dir = kProfilesDir;
  HardwareWorker worker(std::move(drv), std::move(wcfg));
  REQUIRE(worker.start(default_acquisition_config()).has_value());
  std::vector<std::int16_t> buf(4096, 0);
  CaptureBufferTarget target;
  target.analog[0] = std::span<std::int16_t>(buf);

  // Aborted before any frame arrived.
  raw->set_hang_until_abort(true);
  auto aborted = worker.enqueue_preview_capture(target, std::nullopt, 30000);
  REQUIRE(aborted.has_value());
  REQUIRE(raw->wait_until_in_capture(std::chrono::milliseconds{2000}));
  CHECK(worker.state() == HardwareState::Previewing);
  worker.request_abort_active_capture();
  const auto abort_res = aborted->get();
  REQUIRE_FALSE(abort_res.has_value());
  CHECK(abort_res.error().code == HardwareErrorCode::CaptureAborted);
  CHECK(worker.state() == HardwareState::Idle);

  // Still waiting for its trigger.
  const auto timeout = worker.execute_preview_capture(target, std::nullopt, 20);
  REQUIRE_FALSE(timeout.has_value());
  CHECK(timeout.error().code == HardwareErrorCode::CaptureTimeout);
  CHECK(worker.state() == HardwareState::Previewing);

  // Aborted soon after a preview that was fine: that one does not count.
  auto again = worker.enqueue_preview_capture(target, std::nullopt, 30000);
  REQUIRE(again.has_value());
  while (again->wait_for(std::chrono::milliseconds{5}) !=
         std::future_status::ready) {
    worker.request_abort_active_capture();
  }
  CHECK(again->get().error().code == HardwareErrorCode::CaptureAborted);
  CHECK(worker.state() == HardwareState::Idle);
  worker.stop();
}

TEST_CASE(
    "HardwareSystem preview state never sticks in Previewing across concurrent "
    "ExecutePreviewCapture and ExecuteBlockCapture",
    "[hardware][preview][concurrency][gate3_5]") {
  ws::Bus bus;
  ControllableDriver* raw_driver = nullptr;
  HardwareSystemOptions opts;
  opts.driver_factory = [&]() -> std::unique_ptr<IOscilloscope> {
    MockDriverConfig cfg;
    cfg.variant = "5444DMSO";
    cfg.profiles_dir = kProfilesDir;
    auto drv = std::make_unique<ControllableDriver>(std::move(cfg));
    drv->mock().set_simulated_delay_ms(5);
    raw_driver = drv.get();
    return drv;
  };

  HardwareSystem hw(bus, std::move(opts));
  REQUIRE(hw.initialize(kHardwareConfigPath, "{}").has_value());
  REQUIRE(hw.start().has_value());
  REQUIRE(raw_driver != nullptr);

  std::atomic<bool> failed{false};
  std::thread t_preview([&]() {
    std::vector<std::int16_t> buf(4096, 0);
    CaptureBufferTarget target;
    target.analog[0] = std::span<std::int16_t>(buf);
    for (int i = 0; i < 20; ++i) {
      auto r = bus.send_request<HardwareResult<CapturedBlockMetadata>>(
          ExecutePreviewCapture{.target = target}, {},
          std::chrono::milliseconds{2000});
      // A block capture may preempt a frame.
      if (!r.has_value() ||
          (!r->has_value() &&
           r->error().code != HardwareErrorCode::CaptureAborted)) {
        failed.store(true, std::memory_order_release);
      }
    }
  });

  std::thread t_cap([&]() {
    std::vector<std::int16_t> buf(4096, 0);
    CaptureBufferTarget target;
    target.analog[0] = std::span<std::int16_t>(buf);
    for (int i = 0; i < 10; ++i) {
      auto r = bus.send_request<HardwareResult<CapturedBlockMetadata>>(
          ExecuteBlockCapture{.target = target, .request_id = "prev-race"}, {},
          std::chrono::milliseconds{2000});
      if (!r.has_value() || !r->has_value()) {
        failed.store(true, std::memory_order_release);
      }
    }
  });

  t_preview.join();
  t_cap.join();
  REQUIRE_FALSE(failed.load(std::memory_order_acquire));

  // Without further frames the state must return to Idle.
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds{4000};
  while (hw.status_snapshot().state != HardwareState::Idle &&
         std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds{5});
  }
  REQUIRE(hw.status_snapshot().state == HardwareState::Idle);
  REQUIRE(hw.stop().has_value());
}

TEST_CASE("ExecuteBlockCapture config_override applies to that capture only",
          "[hardware][capture][gate3_5]") {
  FakeClock clock;
  ws::Bus bus;
  HardwareBusObserver observer(bus);

  ControllableDriver* raw_driver = nullptr;
  HardwareSystemOptions opts;
  opts.clock_now = clock.fn();
  opts.driver_factory = [&]() -> std::unique_ptr<IOscilloscope> {
    MockDriverConfig cfg;
    cfg.variant = "5444DMSO";
    cfg.profiles_dir = kProfilesDir;
    auto drv = std::make_unique<ControllableDriver>(std::move(cfg));
    raw_driver = drv.get();
    return drv;
  };

  HardwareSystem hw(bus, std::move(opts));
  REQUIRE(hw.initialize(kHardwareConfigPath, "{}").has_value());
  REQUIRE(hw.start().has_value());
  REQUIRE(raw_driver != nullptr);
  REQUIRE(observer.config_applied.wait_for_count(
      1, std::chrono::milliseconds{1000}));

  AcquisitionConfig override_cfg = default_acquisition_config();
  override_cfg.num_samples = 8192;
  override_cfg.channels[0].range_mv = 5000;

  std::vector<std::int16_t> buf(8192, 0);
  CaptureBufferTarget target;
  target.analog[0] = std::span<std::int16_t>(buf);

  raw_driver->set_hang_until_abort(true);
  auto cap_future = std::async(std::launch::async, [&]() {
    return must_request<HardwareResult<CapturedBlockMetadata>>(
        bus, ExecuteBlockCapture{
                 .target = target,
                 .config_override = override_cfg,
                 .expected_config_revision = 1U,
                 .timeout_ms = 5000U,
                 .request_id = "override-timeout",
             });
  });

  REQUIRE(raw_driver->wait_until_in_capture(std::chrono::milliseconds{2000}));
  clock.advance_ms(5001);

  const auto cap_res = cap_future.get();
  REQUIRE_FALSE(cap_res.has_value());
  REQUIRE(cap_res.error().code == HardwareErrorCode::CaptureTimeout);
  raw_driver->set_hang_until_abort(false);

  REQUIRE(observer.capture_failed.wait_for_count(
      1, std::chrono::milliseconds{1000}));
  REQUIRE(observer.capture_failed.snapshot().back().error.code ==
          HardwareErrorCode::CaptureTimeout);

  const auto capture = [&](std::optional<AcquisitionConfig> own_config) {
    const auto res = must_request<HardwareResult<CapturedBlockMetadata>>(
        bus, ExecuteBlockCapture{.target = target,
                                 .config_override = std::move(own_config),
                                 .expected_config_revision = 1U,
                                 .request_id = {}});
    REQUIRE(res.has_value());
    CHECK(res->config_revision == 1U);
    return res->num_samples;
  };
  const auto preview = [&](std::optional<std::uint64_t> num_samples) {
    const auto res = must_request<HardwareResult<CapturedBlockMetadata>>(
        bus,
        ExecutePreviewCapture{.target = target, .num_samples = num_samples});
    REQUIRE(res.has_value());
    CHECK(res->config_revision == 1U);
    return res->num_samples;
  };

  // Neither a failed nor a successful override may leak into what follows.
  CHECK(capture(std::nullopt) == 4096U);
  CHECK(capture(override_cfg) == 8192U);
  CHECK(preview(std::nullopt) == 4096U);
  CHECK(capture(override_cfg) == 8192U);
  CHECK(preview(1024U) == 1024U);
  CHECK(capture(std::nullopt) == 4096U);

  const auto status =
      must_request<HardwareStatusSnapshot>(bus, GetHardwareStatus{});
  CHECK(status.config_revision == 1U);
  CHECK(status.active_config == default_acquisition_config());
  CHECK(observer.config_applied.snapshot().size() == 1U);

  REQUIRE(hw.stop().has_value());
}

TEST_CASE(
    "HardwareSystem emits ConfigRejected on startup override failure and "
    "atomically rejects invalid hot-reload batches",
    "[hardware][config][gate3_5]") {
  using ws::systems::config::ConfigChanged;
  using ws::systems::config::ConfigFieldDiff;
  using ws::systems::config::ConfigTarget;

  ws::Bus bus;
  HardwareBusObserver observer(bus);
  HardwareSystem hw(bus);

  // 1. Startup non-whitelisted override emits ConfigRejected + InitFailed.
  const auto bad_init =
      hw.initialize(kHardwareConfigPath, R"({"profiles_dir": "/tmp/nope"})");
  REQUIRE_FALSE(bad_init.has_value());
  REQUIRE(bad_init.error().code == SystemErrorCode::InitFailed);
  REQUIRE(observer.config_rejected.wait_for_count(
      1, std::chrono::milliseconds{1000}));
  REQUIRE(observer.config_rejected.snapshot().back().system == "hardware");
  REQUIRE(observer.config_rejected.snapshot().back().field_path ==
          "hardware.profiles_dir");

  // 2. Startup out-of-range override emits ConfigRejected + InitFailed.
  const auto bad_range = hw.initialize(kHardwareConfigPath,
                                       R"({"manual_lock_idle_timeout_s": 0})");
  REQUIRE_FALSE(bad_range.has_value());
  REQUIRE(bad_range.error().code == SystemErrorCode::InitFailed);
  REQUIRE(observer.config_rejected.wait_for_count(
      2, std::chrono::milliseconds{1000}));
  REQUIRE(observer.config_rejected.snapshot().back().field_path ==
          "hardware.manual_lock_idle_timeout_s");

  REQUIRE(hw.initialize(kHardwareConfigPath, "{}").has_value());
  REQUIRE(hw.start().has_value());
  REQUIRE(hw.settings().manual_lock_idle_timeout_s == 300U);
  REQUIRE(hw.settings().capture_timeout_default_ms == 5000U);
  REQUIRE(hw.settings().capture_timeout_max_ms == 60000U);

  // 3. Mixed valid + out-of-range hot-reload batch must be rejected atomically
  // without mutating manual_lock_idle_timeout_s.
  REQUIRE(
      bus.publish(ConfigChanged{
                      .target = ConfigTarget::System,
                      .system = "hardware",
                      .diffs =
                          {
                              ConfigFieldDiff{
                                  .system = "hardware",
                                  .field_path = "manual_lock_idle_timeout_s",
                                  .old_value_json = "300",
                                  .new_value_json = "20",
                                  .requires_restart = false,
                              },
                              ConfigFieldDiff{
                                  .system = "hardware",
                                  .field_path = "capture_timeout_default_ms",
                                  .old_value_json = "5000",
                                  .new_value_json = "999999",
                                  .requires_restart = false,
                              },
                          },
                      .revision = 2,
                  })
          .has_value());
  REQUIRE(observer.config_rejected.wait_for_count(
      3, std::chrono::milliseconds{1000}));
  REQUIRE(observer.config_rejected.snapshot().back().field_path ==
          "hardware.capture_timeout_default_ms");
  (void)must_request<HardwareStatusSnapshot>(bus, GetHardwareStatus{});
  REQUIRE(hw.settings().manual_lock_idle_timeout_s == 300U);
  REQUIRE(hw.settings().capture_timeout_default_ms == 5000U);

  // 4. Cross-field inversion (default_ms > max_ms) rejected atomically +
  // emits ConfigRejected.
  REQUIRE(
      bus.publish(ConfigChanged{
                      .target = ConfigTarget::System,
                      .system = "hardware",
                      .diffs =
                          {
                              ConfigFieldDiff{
                                  .system = "hardware",
                                  .field_path = "capture_timeout_default_ms",
                                  .old_value_json = "5000",
                                  .new_value_json = "50000",
                                  .requires_restart = false,
                              },
                              ConfigFieldDiff{
                                  .system = "hardware",
                                  .field_path = "capture_timeout_max_ms",
                                  .old_value_json = "60000",
                                  .new_value_json = "10000",
                                  .requires_restart = false,
                              },
                          },
                      .revision = 3,
                  })
          .has_value());
  REQUIRE(observer.config_rejected.wait_for_count(
      4, std::chrono::milliseconds{1000}));
  REQUIRE(observer.config_rejected.snapshot().back().field_path ==
          "hardware.capture_timeout_default_ms");
  (void)must_request<HardwareStatusSnapshot>(bus, GetHardwareStatus{});
  REQUIRE(hw.settings().capture_timeout_default_ms == 5000U);
  REQUIRE(hw.settings().capture_timeout_max_ms == 60000U);

  REQUIRE(hw.stop().has_value());
}

TEST_CASE(
    "ApplyHardwareConfig and ExecuteBlockCapture enforce intersected "
    "DeviceCapabilities",
    "[hardware][profile][gate3_5]") {
  ws::Bus bus;
  WiderCapabilitiesDriver* raw_driver = nullptr;
  HardwareSystemOptions opts;
  opts.driver_factory = [&]() -> std::unique_ptr<IOscilloscope> {
    auto drv = std::make_unique<WiderCapabilitiesDriver>();
    raw_driver = drv.get();
    return drv;
  };

  HardwareSystem hw(bus, std::move(opts));
  REQUIRE(hw.initialize(kHardwareConfigPath, "{}").has_value());
  REQUIRE(hw.start().has_value());
  REQUIRE(raw_driver != nullptr);
  REQUIRE(hw.capabilities().profile_matched);

  const std::uint32_t apply_calls_before = raw_driver->apply_calls();

  // 50000 mV is accepted by WiderCapabilitiesDriver directly, but intersected
  // out by config/profiles/ps5444d_mso.json (max 20000 mV).
  AcquisitionConfig out_of_profile = default_acquisition_config();
  out_of_profile.channels[0].range_mv = 50000U;

  const auto dry_run =
      must_request<HardwareResult<HardwareConfigOperationResult>>(
          bus, ValidateHardwareConfig{.config = out_of_profile});
  REQUIRE_FALSE(dry_run.has_value());
  REQUIRE(dry_run.error().code == HardwareErrorCode::ConfigInvalid);

  const auto apply_res =
      must_request<HardwareResult<HardwareConfigOperationResult>>(
          bus, ApplyHardwareConfig{.config = out_of_profile});
  REQUIRE_FALSE(apply_res.has_value());
  REQUIRE(apply_res.error().code == HardwareErrorCode::ConfigInvalid);

  std::vector<std::int16_t> buf(4096, 0);
  CaptureBufferTarget target;
  target.analog[0] = std::span<std::int16_t>(buf);
  const auto cap_res = must_request<HardwareResult<CapturedBlockMetadata>>(
      bus, ExecuteBlockCapture{.target = target,
                               .config_override = out_of_profile,
                               .request_id = "out-of-profile-override"});
  REQUIRE_FALSE(cap_res.has_value());
  REQUIRE(cap_res.error().code == HardwareErrorCode::ConfigInvalid);

  // Driver apply_config must never have been invoked for the rejected configs.
  REQUIRE(raw_driver->apply_calls() == apply_calls_before);
  REQUIRE(hw.status_snapshot().config_revision == 1U);
  REQUIRE(hw.stop().has_value());
}

TEST_CASE(
    "HardwareSystem degrades startup health on corrupt profiles_dir, enforces "
    "max_queue_depth on hardware.work, and bounds preview num_samples",
    "[hardware][errors][gate3_5]") {
  // 1. Corrupt profiles_dir startup through HardwareSystem -> Degraded +
  // ProfileLoadFailed.
  {
    TempDir tmp;
    (void)tmp.write_file("profiles/corrupt.json", "{ not valid json");
    const auto cfg_path = tmp.write_file("hardware.json", R"({
      "system": "hardware",
      "schema_version": "0.1.0",
      "values": {
        "driver": "mock",
        "mock_profile": "5444DMSO",
        "profiles_dir": "profiles",
        "capture_timeout_default_ms": 5000,
        "capture_timeout_max_ms": 60000,
        "manual_lock_idle_timeout_s": 300,
        "ws_disconnect_grace_s": 15
      }
    })");

    ws::Bus bus;
    HardwareSystem hw(bus);
    REQUIRE(hw.initialize(cfg_path, "{}").has_value());
    REQUIRE(hw.start().has_value());
    REQUIRE(hw.health().state == Health::Degraded);
    REQUIRE_FALSE(hw.capabilities().profile_matched);
    REQUIRE(hw.health().detail.has_value());
    REQUIRE(hw.health().detail.value_or("").find("ProfileLoadFailed") !=
            std::string::npos);
    REQUIRE(hw.stop().has_value());
  }

  // 2. HardwareSystemOptions::max_queue_depth enforces bounded admission on
  // hardware.work over ws::Bus + ExecutePreviewCapture::num_samples bounds.
  {
    ws::Bus bus;
    ControllableDriver* raw_driver = nullptr;
    HardwareSystemOptions opts;
    opts.max_queue_depth = 2;
    opts.driver_factory = [&]() -> std::unique_ptr<IOscilloscope> {
      MockDriverConfig cfg;
      cfg.variant = "5444DMSO";
      cfg.profiles_dir = kProfilesDir;
      auto drv = std::make_unique<ControllableDriver>(std::move(cfg));
      raw_driver = drv.get();
      return drv;
    };

    HardwareSystem hw(bus, std::move(opts));
    REQUIRE(hw.initialize(kHardwareConfigPath, "{}").has_value());
    REQUIRE(hw.start().has_value());
    REQUIRE(raw_driver != nullptr);

    // Saturate hardware.work (1 in-flight + 2 queued = capacity 2).
    std::vector<std::int16_t> buf(4096, 0);
    CaptureBufferTarget target;
    target.analog[0] = std::span<std::int16_t>(buf);

    for (const std::uint64_t bad : {0ULL, 4'000'001ULL}) {
      const auto res = must_request<HardwareResult<CapturedBlockMetadata>>(
          bus, ExecutePreviewCapture{.target = target, .num_samples = bad});
      REQUIRE_FALSE(res.has_value());
      REQUIRE(res.error().code == HardwareErrorCode::ConfigInvalid);
    }

    raw_driver->set_hang_until_abort(true);
    auto f1 = std::async(std::launch::async, [&]() {
      return bus.send_request<HardwareResult<CapturedBlockMetadata>>(
          ExecuteBlockCapture{.target = target, .request_id = "sat-1"}, {},
          std::chrono::milliseconds{5000});
    });
    REQUIRE(raw_driver->wait_until_in_capture(std::chrono::milliseconds{2000}));

    // Fill the 2-slot hardware.work queue, then issue an overflow request and
    // verify immediate bounded rejection with ws::BusErrorCode::QueueFull.
    std::atomic<int> queued_callers_started{0};
    auto f2 = std::async(std::launch::async, [&]() {
      queued_callers_started.fetch_add(1, std::memory_order_release);
      return bus.send_request<HardwareResult<CapturedBlockMetadata>>(
          ExecuteBlockCapture{.target = target, .request_id = "sat-2"}, {},
          std::chrono::milliseconds{5000});
    });
    auto f3 = std::async(std::launch::async, [&]() {
      queued_callers_started.fetch_add(1, std::memory_order_release);
      return bus.send_request<HardwareResult<CapturedBlockMetadata>>(
          ExecuteBlockCapture{.target = target, .request_id = "sat-3"}, {},
          std::chrono::milliseconds{5000});
    });

    while (queued_callers_started.load(std::memory_order_acquire) < 2) {
      std::this_thread::yield();
    }
    std::this_thread::sleep_for(std::chrono::milliseconds{25});

    const auto t0 = std::chrono::steady_clock::now();
    const auto overflow =
        bus.send_request<HardwareResult<CapturedBlockMetadata>>(
            ExecuteBlockCapture{.target = target, .request_id = "sat-overflow"},
            {}, std::chrono::milliseconds{5000});
    const auto elapsed_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - t0)
            .count();
    REQUIRE_FALSE(overflow.has_value());
    REQUIRE(overflow.error().code == ws::BusErrorCode::QueueFull);
    REQUIRE(elapsed_ms < 500);

    // Stop unblocks all in-flight and queued work requests cleanly.
    REQUIRE(hw.stop().has_value());
    const auto r1 = f1.get();
    const auto r2 = f2.get();
    const auto r3 = f3.get();
    REQUIRE((!r1.has_value() || !r1->has_value()));
    REQUIRE((!r2.has_value() || !r2->has_value()));
    REQUIRE((!r3.has_value() || !r3->has_value()));
  }
}

TEST_CASE(
    "HardwareSystem AbortCapture & zero-copy ExecutePreviewCapture handoff",
    "[hardware][system][preview][abort]") {
  ws::Bus bus;
  ControllableDriver* raw_driver = nullptr;
  HardwareSystemOptions opts;
  opts.driver_factory = [&]() -> std::unique_ptr<IOscilloscope> {
    MockDriverConfig cfg;
    cfg.variant = "5444DMSO";
    cfg.profiles_dir = kProfilesDir;
    auto drv = std::make_unique<ControllableDriver>(std::move(cfg));
    raw_driver = drv.get();
    return drv;
  };
  HardwareSystem hw(bus, std::move(opts));
  REQUIRE(hw.initialize(kHardwareConfigPath, "{}").has_value());
  REQUIRE(hw.start().has_value());
  REQUIRE(raw_driver != nullptr);

  alignas(64) std::array<std::int16_t, 4096> analog_a{};
  alignas(64) std::array<std::int16_t, 4096> digital_p0{};
  CaptureBufferTarget target;
  target.analog[0] = std::span<std::int16_t>(analog_a);
  target.digital[0] = std::span<std::int16_t>(digital_p0);

  // 1. ExecutePreviewCapture fills caller-provided 64B-aligned spans directly.
  {
    auto prv_res = must_request<HardwareResult<CapturedBlockMetadata>>(
        bus, ExecutePreviewCapture{.target = target, .timeout_ms = 2000U});
    REQUIRE(prv_res.has_value());
    REQUIRE(prv_res->num_samples == 4096U);
    REQUIRE(prv_res->analog_scale_count >= 1U);
  }

  // 2. AbortCapture command on hardware.control immediately aborts an in-flight
  //    30 s ExecuteBlockCapture in < 1 s with CaptureAborted.
  {
    raw_driver->set_hang_until_abort(true);
    auto cap_fut = std::async(std::launch::async, [&]() {
      return bus.send_request<HardwareResult<CapturedBlockMetadata>>(
          ExecuteBlockCapture{
              .target = target, .timeout_ms = 30'000U, .request_id = "abort-1"},
          {}, std::chrono::milliseconds{35'000});
    });
    REQUIRE(raw_driver->wait_until_in_capture(std::chrono::milliseconds{2000}));

    const auto t0 = std::chrono::steady_clock::now();
    REQUIRE(bus.send_command(AbortCapture{.reason = "unit test abort"})
                .has_value());
    auto cap_res = cap_fut.get();
    const auto elapsed_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - t0)
            .count();
    REQUIRE(cap_res.has_value());
    REQUIRE_FALSE(cap_res->has_value());
    REQUIRE(cap_res->error().code == HardwareErrorCode::CaptureAborted);
    REQUIRE(elapsed_ms < 1000);
    raw_driver->set_hang_until_abort(false);
  }

  // 3. ExecutePreviewCapture yields cleanly to ExecuteBlockCapture while
  //    blocked inside the driver.
  {
    raw_driver->set_hang_until_abort(true);
    auto prv_fut = std::async(std::launch::async, [&]() {
      return bus.send_request<HardwareResult<CapturedBlockMetadata>>(
          ExecutePreviewCapture{.target = target, .timeout_ms = 10'000U}, {},
          std::chrono::milliseconds{15'000});
    });
    REQUIRE(raw_driver->wait_until_in_capture(std::chrono::milliseconds{2000}));

    // Submit ExecuteBlockCapture while preview is hung; HardwareWorker MUST
    // immediately abort the active preview capture with CaptureAborted!
    auto blk_fut = std::async(std::launch::async, [&]() {
      return bus.send_request<HardwareResult<CapturedBlockMetadata>>(
          ExecuteBlockCapture{
              .target = target, .timeout_ms = 2000U, .request_id = "preempt"},
          {}, std::chrono::milliseconds{5000});
    });

    auto prv_res = prv_fut.get();
    REQUIRE(prv_res.has_value());
    REQUIRE_FALSE(prv_res->has_value());
    REQUIRE(prv_res->error().code == HardwareErrorCode::CaptureAborted);

    // Unblock the preempting block capture and confirm it completes cleanly.
    raw_driver->set_hang_until_abort(false);
    auto blk_res = blk_fut.get();
    REQUIRE(blk_res.has_value());
    REQUIRE(blk_res->has_value());
  }

  // 4. ExecutePreviewCapture honors HardwareState::Released.
  {
    auto rel = must_request<HardwareResult<HardwareLifecycleResult>>(
        bus, ReleaseHardware{.reason = "test preview release"});
    REQUIRE(rel.has_value());

    auto prv_rel = must_request<HardwareResult<CapturedBlockMetadata>>(
        bus, ExecutePreviewCapture{.target = target, .timeout_ms = 2000U});
    REQUIRE_FALSE(prv_rel.has_value());
    REQUIRE(prv_rel.error().code == HardwareErrorCode::HardwareReleased);

    auto acq = must_request<HardwareResult<HardwareLifecycleResult>>(
        bus, AcquireHardware{.reason = "test preview reacquire"});
    REQUIRE(acq.has_value());
  }

  REQUIRE(hw.stop().has_value());
}

TEST_CASE("Lease renewals are announced, at most once per second",
          "[hardware][lease]") {
  FakeClock clock;
  ws::Bus bus;
  HardwareBusObserver observer(bus);
  HardwareSystemOptions opts;
  opts.clock_now = clock.fn();
  opts.tier1_overrides_json = R"({"manual_lock_idle_timeout_s":60})";
  HardwareSystem hw(bus, std::move(opts));
  REQUIRE(hw.initialize(kHardwareConfigPath, "{}").has_value());
  REQUIRE(hw.start().has_value());

  const auto apply_config = [&](std::optional<std::string> holder) {
    return must_request<HardwareResult<HardwareConfigOperationResult>>(
               bus, ApplyHardwareConfig{.config = default_acquisition_config(),
                                        .holder_id = std::move(holder)})
        .has_value();
  };
  const auto lock = [&](bool renew_only) {
    return must_request<HardwareResult<LeaseOperationResult>>(
               bus, AcquireLease{.holder_id = "ui-1", .renew_only = renew_only})
        .has_value();
  };
  std::vector<std::int16_t> samples(default_acquisition_config().num_samples);
  CaptureBufferTarget target;
  target.analog[0] = std::span<std::int16_t>(samples);
  const auto capture = [&] {
    return must_request<HardwareResult<CapturedBlockMetadata>>(
               bus, ExecuteBlockCapture{.target = target,
                                        .holder_id = "ui-1",
                                        .request_id = "renew"})
        .has_value();
  };

  REQUIRE(lock(false));
  // Each way to renew, with a burst that must stay silent after it.
  clock.advance_s(40);
  for (int i = 0; i < 20; ++i) {
    REQUIRE(apply_config("ui-1"));
  }
  clock.advance_ms(999);
  REQUIRE(capture());
  clock.advance_ms(1);
  REQUIRE(capture());
  clock.advance_s(30);
  REQUIRE(lock(true));
  REQUIRE(lock(true));
  // Someone else's refused change renews nothing.
  clock.advance_s(10);
  REQUIRE_FALSE(apply_config(std::nullopt));
  REQUIRE(must_request<HardwareResult<LeaseOperationResult>>(
              bus, ReleaseLease{.holder_id = "ui-1"})
              .has_value());
  // No longer locked, so there is nothing to renew.
  REQUIRE(apply_config("ui-1"));

  REQUIRE(observer.lease_changed.wait_for_count(
      5, std::chrono::milliseconds{2000}));
  REQUIRE(hw.stop().has_value());
  REQUIRE(bus.stop_and_drain().has_value());
  const auto events = observer.lease_changed.snapshot();
  std::vector<std::string> reasons;
  reasons.reserve(events.size());
  for (const auto& ev : events) {
    reasons.push_back(ev.reason);
  }
  REQUIRE(reasons == std::vector<std::string>{"acquired", "renewed", "renewed",
                                              "renewed", "released"});
  for (std::size_t i = 1; i <= 3; ++i) {
    CHECK(events[i].lease.mode == ControlMode::Manual);
    CHECK(events[i].lease.holder_id == "ui-1");
    CHECK(events[i].lease.remaining_s == 60.0);
  }
}

TEST_CASE("HardwareSystem tier1_overrides_json merges before Tier-2 whitelist",
          "[hardware][config]") {
  ws::Bus bus;
  HardwareBusObserver observer(bus);

  // 1. Invalid JSON and non-object JSON in tier1_overrides_json fail loudly
  //    with ConfigRejected + InitFailed.
  for (const std::string_view bad_tier1 :
       {std::string_view("{broken"), std::string_view("12345")}) {
    HardwareSystemOptions bad_opts;
    bad_opts.tier1_overrides_json = std::string(bad_tier1);
    HardwareSystem bad_hw(bus, std::move(bad_opts));
    const std::size_t before = observer.config_rejected.snapshot().size();
    const auto res = bad_hw.initialize(kHardwareConfigPath, "{}");
    REQUIRE_FALSE(res.has_value());
    REQUIRE(res.error().code == SystemErrorCode::InitFailed);
    REQUIRE(observer.config_rejected.wait_for_count(
        before + 1U, std::chrono::milliseconds{2000}));
  }

  // 2. Tier-2 non-whitelisted override still rejected strictly on top of
  //    valid tier1_overrides_json.
  {
    HardwareSystemOptions opts;
    opts.tier1_overrides_json =
        R"({"capture_timeout_max_ms":10000,"ws_disconnect_grace_s":2})";
    HardwareSystem hw_reject(bus, std::move(opts));
    const std::size_t before = observer.config_rejected.snapshot().size();
    const auto res = hw_reject.initialize(kHardwareConfigPath,
                                          R"({"ws_disconnect_grace_s":5})");
    REQUIRE_FALSE(res.has_value());
    REQUIRE(res.error().code == SystemErrorCode::InitFailed);
    REQUIRE(observer.config_rejected.wait_for_count(
        before + 1U, std::chrono::milliseconds{2000}));
  }

  // 3. Valid non-whitelisted Tier-1 CI overrides + whitelisted Tier-2 override.
  HardwareSystemOptions opts;
  opts.tier1_overrides_json =
      R"({"capture_timeout_default_ms":2000,"capture_timeout_max_ms":10000,"manual_lock_idle_timeout_s":5,"ws_disconnect_grace_s":2})";
  HardwareSystem hw(bus, std::move(opts));
  REQUIRE(
      hw.initialize(kHardwareConfigPath, R"({"manual_lock_idle_timeout_s":15})")
          .has_value());
  const auto s = hw.settings();
  REQUIRE(s.capture_timeout_default_ms == 2000U);
  REQUIRE(s.capture_timeout_max_ms == 10000U);
  REQUIRE(s.manual_lock_idle_timeout_s == 15U);  // Tier 2 wins.
  REQUIRE(s.ws_disconnect_grace_s == 2U);
}

TEST_CASE("The mock_motion setting reaches the mock driver",
          "[hardware][config][motion]") {
  for (const bool motion : {false, true}) {
    CAPTURE(motion);
    ws::Bus bus;
    HardwareSystemOptions opts;
    if (motion) {
      opts.tier1_overrides_json = R"({"mock_motion":true})";
    }
    HardwareSystem hw(bus, std::move(opts));
    REQUIRE(hw.initialize(kHardwareConfigPath, "{}").has_value());
    CHECK(hw.settings().mock_motion == motion);
    REQUIRE(hw.start().has_value());

    std::array<std::vector<std::int16_t>, 2> shots;
    for (auto& samples : shots) {
      samples.assign(default_acquisition_config().num_samples, 0);
      CaptureBufferTarget target;
      target.analog[0] = std::span<std::int16_t>(samples);
      REQUIRE(must_request<HardwareResult<CapturedBlockMetadata>>(
                  bus,
                  ExecuteBlockCapture{.target = target, .request_id = "motion"})
                  .has_value());
    }
    CHECK((shots[0] != shots[1]) == motion);
    REQUIRE(hw.stop().has_value());
    REQUIRE(bus.stop_and_drain().has_value());
  }
}

namespace {

// Nothing reaches 1.9 V in a range of 2 V, and Normal mode never gives up by
// itself.
[[nodiscard]] AcquisitionConfig never_triggers() {
  AcquisitionConfig config = default_acquisition_config();
  config.channels[0].range_mv = 2000;
  config.trigger.mode = ws::systems::hardware::TriggerMode::Normal;
  config.trigger.threshold_v = 1.9;
  return config;
}

}  // namespace

TEST_CASE("A preview waiting for its trigger makes way for other work",
          "[hardware][preview][trigger]") {
  MockDriverConfig mcfg;
  mcfg.profiles_dir = kProfilesDir;
  std::mutex states_mutex;
  std::vector<HardwareState> states;
  HardwareWorkerConfig wcfg;
  wcfg.profiles_dir = kProfilesDir;
  wcfg.on_state_change = [&](HardwareState state,
                             const std::optional<std::string>&) {
    std::scoped_lock lock(states_mutex);
    states.push_back(state);
  };
  HardwareWorker worker(std::make_unique<MockDriver>(mcfg), std::move(wcfg));
  REQUIRE(worker.start(never_triggers()).has_value());
  std::vector<std::int16_t> buf(4096, 0);
  CaptureBufferTarget target;
  target.analog[0] = std::span<std::int16_t>(buf);

  const auto waiting_preview = [&] {
    auto preview = worker.enqueue_preview_capture(target, std::nullopt, 30000);
    REQUIRE(preview.has_value());
    return std::move(*preview);
  };
  const auto aborted_soon = [](auto& future) {
    REQUIRE(future.wait_for(std::chrono::seconds{5}) ==
            std::future_status::ready);
    const auto result = future.get();
    REQUIRE_FALSE(result.has_value());
    CHECK(result.error().code == HardwareErrorCode::CaptureAborted);
  };

  auto running = waiting_preview();
  REQUIRE(running.wait_for(std::chrono::milliseconds{50}) ==
          std::future_status::timeout);
  {
    auto change = worker.enqueue_apply_config(never_triggers());
    REQUIRE(change.has_value());
    REQUIRE(change->wait_for(std::chrono::seconds{5}) ==
            std::future_status::ready);
    REQUIRE(change->get().has_value());
  }
  aborted_soon(running);
  // Live view goes on: the state does not drop to Idle and back.
  CHECK(worker.state() == HardwareState::Previewing);
  {
    std::scoped_lock lock(states_mutex);
    CHECK(states == std::vector<HardwareState>{HardwareState::Idle,
                                               HardwareState::Previewing});
  }

  // A preview that had not started yet must not hold up what came after it.
  auto first = worker.enqueue_block_capture(target, std::nullopt, 30000);
  REQUIRE(first.has_value());
  auto queued = waiting_preview();
  auto change = worker.enqueue_apply_config(never_triggers());
  REQUIRE(change.has_value());
  worker.request_abort_active_capture();
  // The abort may come before the block capture is armed: repeat it.
  while (first->wait_for(std::chrono::milliseconds{5}) !=
         std::future_status::ready) {
    worker.request_abort_active_capture();
  }
  aborted_soon(queued);
  REQUIRE(change->wait_for(std::chrono::seconds{5}) ==
          std::future_status::ready);
  worker.stop();
}

TEST_CASE("Waiting for a preview trigger is not a hardware error",
          "[hardware][preview][trigger]") {
  ws::Bus bus;
  HardwareSystem hw(bus);
  REQUIRE(hw.initialize(kHardwareConfigPath, "{}").has_value());
  REQUIRE(hw.start().has_value());
  REQUIRE(must_request<HardwareResult<HardwareConfigOperationResult>>(
              bus, ApplyHardwareConfig{.config = never_triggers()})
              .has_value());
  std::vector<std::int16_t> buf(4096, 0);
  CaptureBufferTarget target;
  target.analog[0] = std::span<std::int16_t>(buf);
  for (int i = 0; i < 3; ++i) {
    const auto preview = must_request<HardwareResult<CapturedBlockMetadata>>(
        bus, ExecutePreviewCapture{.target = target, .timeout_ms = 20U});
    REQUIRE_FALSE(preview.has_value());
    CHECK(preview.error().code == HardwareErrorCode::CaptureTimeout);
    CHECK(hw.status_snapshot().state == HardwareState::Previewing);
  }
  CHECK_FALSE(hw.status_snapshot().last_error.has_value());
  REQUIRE(hw.stop().has_value());
}

TEST_CASE("USB release and acquire respect the manual lock",
          "[hardware][lease][usb]") {
  FakeClock clock;
  ws::Bus bus;
  HardwareBusObserver observer(bus);
  HardwareSystemOptions opts;
  opts.clock_now = clock.fn();
  opts.tier1_overrides_json = R"({"manual_lock_idle_timeout_s":60})";
  HardwareSystem hw(bus, std::move(opts));
  REQUIRE(hw.initialize(kHardwareConfigPath, "{}").has_value());
  REQUIRE(hw.start().has_value());

  using Lifecycle = HardwareResult<HardwareLifecycleResult>;
  const auto release = [&](std::optional<std::string> holder) {
    return must_request<Lifecycle>(
        bus, ReleaseHardware{.reason = "x", .holder_id = std::move(holder)});
  };
  const auto acquire = [&](std::optional<std::string> holder) {
    return must_request<Lifecycle>(
        bus, AcquireHardware{.reason = "x", .holder_id = std::move(holder)});
  };
  const auto lock = [&] {
    REQUIRE(must_request<HardwareResult<LeaseOperationResult>>(
                bus, AcquireLease{.holder_id = "ui-1"})
                .has_value());
  };
  const auto refused = [](const Lifecycle& result) {
    REQUIRE_FALSE(result.has_value());
    CHECK(result.error().code == HardwareErrorCode::ManualLockActive);
    CHECK(result.error().message->find("scope-cli lock release-admin") !=
          std::string::npos);
  };

  lock();
  for (const auto& other :
       {std::optional<std::string>{}, std::optional<std::string>{"agent"}}) {
    refused(release(other));
    CHECK(hw.status_snapshot().state == HardwareState::Idle);
  }
  CHECK(observer.released.snapshot().empty());

  // The holder may do both, and doing so keeps the lease alive.
  clock.advance_s(50);
  REQUIRE(release("ui-1").has_value());
  clock.advance_s(50);
  for (const auto& other :
       {std::optional<std::string>{}, std::optional<std::string>{"agent"}}) {
    refused(acquire(other));
    CHECK(hw.status_snapshot().state == HardwareState::Released);
  }
  REQUIRE(acquire("ui-1").has_value());

  // An expired lease blocks nobody.
  clock.advance_s(61);
  REQUIRE(release("agent").has_value());
  REQUIRE(acquire(std::nullopt).has_value());

  lock();
  refused(release(std::nullopt));
  REQUIRE(must_request<HardwareResult<LeaseOperationResult>>(
              bus, ForceReleaseLease{.reason = "admin"})
              .has_value());
  REQUIRE(release(std::nullopt).has_value());
  REQUIRE(acquire(std::nullopt).has_value());
  REQUIRE(hw.stop().has_value());
}

TEST_CASE("A refused release leaves the running preview alone",
          "[hardware][lease][usb]") {
  ws::Bus bus;
  HardwareSystem hw(bus);
  REQUIRE(hw.initialize(kHardwareConfigPath, "{}").has_value());
  REQUIRE(hw.start().has_value());
  REQUIRE(must_request<HardwareResult<HardwareConfigOperationResult>>(
              bus, ApplyHardwareConfig{.config = never_triggers()})
              .has_value());
  REQUIRE(must_request<HardwareResult<LeaseOperationResult>>(
              bus, AcquireLease{.holder_id = "ui-1"})
              .has_value());
  std::vector<std::int16_t> buf(4096, 0);
  CaptureBufferTarget target;
  target.analog[0] = std::span<std::int16_t>(buf);
  auto preview = std::async(std::launch::async, [&] {
    return must_request<HardwareResult<CapturedBlockMetadata>>(
        bus, ExecutePreviewCapture{.target = target, .timeout_ms = 2000U});
  });
  while (hw.status_snapshot().state != HardwareState::Previewing) {
    REQUIRE(preview.wait_for(std::chrono::milliseconds{2}) ==
            std::future_status::timeout);
  }
  const auto refused = must_request<HardwareResult<HardwareLifecycleResult>>(
      bus, ReleaseHardware{.reason = "x"});
  REQUIRE_FALSE(refused.has_value());
  // It ran to its own end: nothing aborted it.
  CHECK(preview.get().error().code == HardwareErrorCode::CaptureTimeout);
  REQUIRE(hw.stop().has_value());
}
