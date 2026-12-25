#include <systems/config/config_system.h>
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
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "details/systems/hardware/mock_driver.h"

namespace {

using ws::systems::Health;
using ws::systems::config::ConfigChanged;
using ws::systems::config::ConfigSystem;
using ws::systems::hardware::AcquireLease;
using ws::systems::hardware::BlockCaptureCompleted;
using ws::systems::hardware::BlockCaptureFailed;
using ws::systems::hardware::CaptureBufferTarget;
using ws::systems::hardware::CapturedBlockMetadata;
using ws::systems::hardware::ControlMode;
using ws::systems::hardware::ExecuteBlockCapture;
using ws::systems::hardware::GetHardwareStatus;
using ws::systems::hardware::HardwareErrorCode;
using ws::systems::hardware::HardwareResult;
using ws::systems::hardware::HardwareState;
using ws::systems::hardware::HardwareStatusSnapshot;
using ws::systems::hardware::HardwareSystem;
using ws::systems::hardware::HardwareSystemOptions;
using ws::systems::hardware::LeaseChanged;
using ws::systems::hardware::LeaseOperationResult;
using ws::systems::hardware::detail::IOscilloscope;
using ws::systems::hardware::detail::MockDriver;
using ws::systems::hardware::detail::MockDriverConfig;

class FakeClock {
 public:
  explicit FakeClock(std::int64_t start_ns = 2'000'000'000'000LL)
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

class TempWorkspace {
 public:
  TempWorkspace() {
    std::string tmpl = (std::filesystem::temp_directory_path() /
                        "scope_lab_stage11_int_XXXXXX")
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
    "Stage 1.1 integration: ConfigSystem + HardwareSystem hot-reload, "
    "zero-copy capture, watchdog timeout & LeaseLock auto-expiry",
    "[integration][stage_1_1]") {
  TempWorkspace workspace;
  FakeClock clock;
  ws::Bus bus;

  // Observer endpoint verifying bus events across both systems.
  auto obs_ep_res = bus.create_endpoint(ws::EndpointConfig{
      .name = "stage_1_1_observer",
      .queue_capacity = 128,
      .overflow_policy = ws::OverflowPolicy::DropOldest,
  });
  REQUIRE(obs_ep_res.has_value());
  auto obs_ep = std::move(*obs_ep_res);

  EventCollector<ConfigChanged> cfg_changed;
  EventCollector<BlockCaptureCompleted> cap_completed;
  EventCollector<BlockCaptureFailed> cap_failed;
  EventCollector<LeaseChanged> lease_changed;

  auto h_cfg = bus.subscribe<ConfigChanged>(
      obs_ep, [&](const ConfigChanged& ev) { cfg_changed.push(ev); });
  auto h_ok = bus.subscribe<BlockCaptureCompleted>(
      obs_ep, [&](const BlockCaptureCompleted& ev) { cap_completed.push(ev); });
  auto h_fail = bus.subscribe<BlockCaptureFailed>(
      obs_ep, [&](const BlockCaptureFailed& ev) { cap_failed.push(ev); });
  auto h_lease = bus.subscribe<LeaseChanged>(
      obs_ep, [&](const LeaseChanged& ev) { lease_changed.push(ev); });
  REQUIRE(h_cfg.has_value());
  REQUIRE(h_ok.has_value());
  REQUIRE(h_fail.has_value());
  REQUIRE(h_lease.has_value());
  REQUIRE(obs_ep->start_worker().has_value());

  // 1. Load app.config.json + hardware.json + user.config.json via
  // ConfigSystem.
  ConfigSystem config_sys(bus);
  auto manifest =
      config_sys.load_app_config(workspace.root() / "config/app.config.json");
  REQUIRE(manifest.has_value());
  REQUIRE(manifest->systems.contains("config"));
  REQUIRE(manifest->systems.contains("hardware"));

  const auto& cfg_entry = manifest->systems.at("config");
  const auto& hw_entry = manifest->systems.at("hardware");

  REQUIRE(config_sys
              .initialize(cfg_entry.config_path,
                          config_sys.extract_system_overrides("config"))
              .has_value());
  REQUIRE(config_sys.start().has_value());
  REQUIRE(config_sys.health().state == Health::Healthy);

  // 2. Initialize & start HardwareSystem with overrides from ConfigSystem and
  //    injectable MockDriver + FakeClock.
  MockDriver* mock_ptr = nullptr;
  HardwareSystemOptions hw_opts;
  hw_opts.clock_now = clock.fn();
  hw_opts.driver_factory = [&]() -> std::unique_ptr<IOscilloscope> {
    MockDriverConfig mcfg;
    mcfg.variant = "5444DMSO";
    mcfg.profiles_dir = workspace.root() / "config/profiles";
    auto drv = std::make_unique<MockDriver>(std::move(mcfg));
    mock_ptr = drv.get();
    return drv;
  };

  HardwareSystem hardware_sys(bus, std::move(hw_opts));
  REQUIRE(hardware_sys
              .initialize(hw_entry.config_path,
                          config_sys.extract_system_overrides("hardware"))
              .has_value());
  REQUIRE(hardware_sys.start().has_value());
  REQUIRE(hardware_sys.health().state == Health::Healthy);
  REQUIRE(hardware_sys.capabilities().profile_matched);
  REQUIRE(mock_ptr != nullptr);

  // 3. Mutate hot-swappable fields in config/systems/hardware.json and trigger
  //    deterministic watcher poll -> verify HardwareSystem updates live.
  nlohmann::json hw_doc = read_json_file(hw_entry.config_path);
  hw_doc["values"]["capture_timeout_default_ms"] = 1200;
  hw_doc["values"]["manual_lock_idle_timeout_s"] = 45;
  hw_doc["values"]["ws_disconnect_grace_s"] = 20;
  write_json_file(hw_entry.config_path, hw_doc);

  REQUIRE(config_sys.poll_watched_files() >= 1U);
  REQUIRE(cfg_changed.wait_for_count(1, std::chrono::milliseconds{2000}));

  // Wait for HardwareSystem control endpoint to apply the ConfigChanged event
  // by issuing a round-trip GetHardwareStatus on the same control endpoint.
  auto post_reload_status = bus.send_request<HardwareStatusSnapshot>(
      GetHardwareStatus{}, {}, std::chrono::milliseconds{2000});
  REQUIRE(post_reload_status.has_value());
  REQUIRE(post_reload_status->state == HardwareState::Idle);

  const auto updated_settings = hardware_sys.settings();
  REQUIRE(updated_settings.capture_timeout_default_ms == 1200U);
  REQUIRE(updated_settings.manual_lock_idle_timeout_s == 45U);
  REQUIRE(updated_settings.ws_disconnect_grace_s == 20U);

  // 4. Execute zero-copy MockDriver block capture & verify deterministic data +
  //    BlockCaptureCompleted event.
  std::vector<std::int16_t> samples_a(4096, 0);
  const std::int16_t* buf_ptr = samples_a.data();
  CaptureBufferTarget target;
  target.analog[0] = std::span<std::int16_t>(samples_a);

  auto cap_res = bus.send_request<HardwareResult<CapturedBlockMetadata>>(
      ExecuteBlockCapture{.target = target, .request_id = "stage11-cap-1"}, {},
      std::chrono::milliseconds{2000});
  REQUIRE(cap_res.has_value());
  REQUIRE(cap_res->has_value());
  REQUIRE((*cap_res)->num_samples == 4096U);
  REQUIRE(samples_a.data() == buf_ptr);
  REQUIRE(cap_completed.wait_for_count(1, std::chrono::milliseconds{2000}));
  REQUIRE(cap_completed.snapshot().front().request_id == "stage11-cap-1");

  // Repeat capture to prove deterministic synthesis across identical configs.
  std::vector<std::int16_t> samples_a_repeat(4096, 0);
  CaptureBufferTarget target_repeat;
  target_repeat.analog[0] = std::span<std::int16_t>(samples_a_repeat);
  auto cap_repeat = bus.send_request<HardwareResult<CapturedBlockMetadata>>(
      ExecuteBlockCapture{.target = target_repeat,
                          .request_id = "stage11-cap-2"},
      {}, std::chrono::milliseconds{2000});
  REQUIRE(cap_repeat.has_value());
  REQUIRE(cap_repeat->has_value());
  REQUIRE(samples_a_repeat == samples_a);

  // 5. Exercise watchdog CaptureTimeout using hot-reloaded default timeout
  //    (1200 ms) + injectable FakeClock.
  mock_ptr->set_inject_timeout(true);
  auto timeout_fut = std::async(std::launch::async, [&]() {
    return bus.send_request<HardwareResult<CapturedBlockMetadata>>(
        ExecuteBlockCapture{.target = target, .request_id = "stage11-timeout"},
        {}, std::chrono::milliseconds{5000});
  });

  // Wait until HardwareSystem transitions into Capturing before advancing the
  // fake clock past the 1200 ms hot-reloaded default timeout.
  const auto poll_deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds{2000};
  while (hardware_sys.status_snapshot().state != HardwareState::Capturing &&
         std::chrono::steady_clock::now() < poll_deadline) {
    std::this_thread::yield();
  }
  REQUIRE(hardware_sys.status_snapshot().state == HardwareState::Capturing);

  clock.advance_ms(1250);
  auto timeout_res = timeout_fut.get();
  REQUIRE(timeout_res.has_value());
  REQUIRE_FALSE(timeout_res->has_value());
  REQUIRE(timeout_res->error().code == HardwareErrorCode::CaptureTimeout);
  REQUIRE(cap_failed.wait_for_count(1, std::chrono::milliseconds{2000}));
  REQUIRE(cap_failed.snapshot().front().error.code ==
          HardwareErrorCode::CaptureTimeout);
  mock_ptr->set_inject_timeout(false);

  // 6. Exercise LeaseLock Manual rejection + hot-reloaded idle timeout (45s)
  //    auto-expiry back to Observe + LeaseChanged event.
  auto lease_res = bus.send_request<HardwareResult<LeaseOperationResult>>(
      AcquireLease{.holder_id = "browser-operator"}, {},
      std::chrono::milliseconds{2000});
  REQUIRE(lease_res.has_value());
  REQUIRE(lease_res->has_value());
  REQUIRE((*lease_res)->lease.mode == ControlMode::Manual);
  REQUIRE((*lease_res)->lease.remaining_s == 45.0);
  REQUIRE(lease_changed.wait_for_count(1, std::chrono::milliseconds{2000}));

  auto locked_cap = bus.send_request<HardwareResult<CapturedBlockMetadata>>(
      ExecuteBlockCapture{.target = target, .request_id = "stage11-locked"}, {},
      std::chrono::milliseconds{2000});
  REQUIRE(locked_cap.has_value());
  REQUIRE_FALSE(locked_cap->has_value());
  REQUIRE(locked_cap->error().code == HardwareErrorCode::ManualLockActive);

  clock.advance_s(46);
  REQUIRE(lease_changed.wait_for_count(2, std::chrono::milliseconds{2000}));
  const auto lease_events = lease_changed.snapshot();
  REQUIRE(lease_events.back().lease.mode == ControlMode::Observe);
  REQUIRE(lease_events.back().reason == "idle_timeout");

  // Agent capture succeeds again after automatic lease expiry.
  auto post_expiry_cap =
      bus.send_request<HardwareResult<CapturedBlockMetadata>>(
          ExecuteBlockCapture{.target = target,
                              .request_id = "stage11-unlocked"},
          {}, std::chrono::milliseconds{2000});
  REQUIRE(post_expiry_cap.has_value());
  REQUIRE(post_expiry_cap->has_value());

  // 7. Clean shutdown of both systems and observer endpoint.
  REQUIRE(hardware_sys.stop().has_value());
  REQUIRE(config_sys.stop().has_value());
  REQUIRE(hardware_sys.health().state == Health::Stopped);
  REQUIRE(config_sys.health().state == Health::Stopped);

  h_cfg->unsubscribe();
  h_ok->unsubscribe();
  h_fail->unsubscribe();
  h_lease->unsubscribe();
  REQUIRE(obs_ep->stop_and_drain().has_value());
}
