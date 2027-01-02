// AcquisitionSystem and HardwareSystem together while the trigger does not come
// or the driver hangs.

#include <systems/acquisition/acquisition_system.h>
#include <systems/acquisition/acquisition_types.h>
#include <systems/hardware/hardware_system.h>
#include <systems/hardware/hardware_types.h>
#include <unistd.h>
#include <ws/bus/bus.h>

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <format>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>

#include "details/systems/hardware/ioscilloscope.h"
#include "details/systems/hardware/mock_driver.h"

namespace {

namespace acq = ws::systems::acquisition;
namespace hw = ws::systems::hardware;
using std::chrono::milliseconds;
using std::chrono::steady_clock;

constexpr milliseconds kSoon{5000};
constexpr std::uint32_t kLongMs = 30'000;

[[nodiscard]] hw::AcquisitionConfig no_trigger(hw::TriggerMode mode,
                                               std::uint32_t auto_ms = 0) {
  auto config = hw::default_acquisition_config();
  config.trigger.mode = mode;
  config.channels[0].range_mv = 2000;
  config.trigger.threshold_v = 1.9;  // The signal stays below.
  config.trigger.auto_trigger_ms = auto_ms;
  return config;
}

// Ignores aborts and timeouts until let_go(), then writes to the buffers.
class StuckDriver final : public hw::detail::IOscilloscope {
 public:
  struct Control {
    std::mutex mutex;
    std::condition_variable cv;
    bool stuck = true;
    int finished = 0;

    void let_go() {
      {
        std::scoped_lock lock(mutex);
        stuck = false;
      }
      cv.notify_all();
    }
    [[nodiscard]] bool finishes_one() {
      std::unique_lock lock(mutex);
      return cv.wait_for(lock, kSoon, [this] { return finished > 0; });
    }
  };

  explicit StuckDriver(std::shared_ptr<Control> control)
      : control_(std::move(control)), inner_(mock_config()) {}

  hw::HardwareResult<void> open() override { return inner_.open(); }
  hw::HardwareResult<void> close() override { return inner_.close(); }
  [[nodiscard]] bool is_open() const noexcept override {
    return inner_.is_open();
  }
  [[nodiscard]] hw::HardwareResult<hw::DeviceCapabilities> query_capabilities()
      const override {
    return inner_.query_capabilities();
  }
  [[nodiscard]] hw::HardwareResult<hw::AcquisitionConfig> validate_config(
      const hw::AcquisitionConfig& config) const override {
    return inner_.validate_config(config);
  }
  hw::HardwareResult<hw::AcquisitionConfig> apply_config(
      const hw::AcquisitionConfig& config) override {
    return inner_.apply_config(config);
  }
  hw::HardwareResult<hw::CapturedBlockMetadata> arm_and_capture_into(
      const hw::CaptureBufferTarget& target, std::uint32_t /*timeout_ms*/,
      std::stop_token /*stop_token*/) override {
    {
      std::unique_lock lock(control_->mutex);
      control_->cv.wait_for(lock, 2 * kSoon,
                            [this] { return !control_->stuck; });
    }
    for (const auto plane : target.analog) {
      std::ranges::fill(plane, std::int16_t{1});
    }
    auto result = inner_.arm_and_capture_into(target, kLongMs, {});
    {
      std::scoped_lock lock(control_->mutex);
      ++control_->finished;
    }
    control_->cv.notify_all();
    return result;
  }
  void abort_capture() noexcept override {}

 private:
  static hw::detail::MockDriverConfig mock_config() {
    hw::detail::MockDriverConfig config;
    config.profiles_dir = "config/profiles";
    return config;
  }
  std::shared_ptr<Control> control_;
  hw::detail::MockDriver inner_;
};

// Both systems on one bus, counting the pictures.
class Rig {
 public:
  explicit Rig(std::uint32_t preview_timeout_ms,
               const std::string& hardware_overrides = "",
               const std::shared_ptr<StuckDriver::Control>& stuck = nullptr)
      : data_dir_(std::filesystem::temp_directory_path() /
                  std::format("scope_lab_preview_wait_{}", ::getpid())),
        hardware(bus, {.clock_now = {},
                       .driver_factory = stuck_factory(stuck),
                       .max_queue_depth = 64,
                       .tier1_overrides_json = hardware_overrides}),
        acquisition(std::make_unique<acq::AcquisitionSystem>(
            bus,
            acq::AcquisitionSystemOptions{
                .clock_now = {},
                .max_queue_depth = 64,
                .preview_timeout_ms = preview_timeout_ms,
                .hardware_reply_timeout =
                    stuck ? std::optional(milliseconds{100}) : std::nullopt,
                .tier1_overrides_json = std::format(
                    R"({{"data_dir":"{}","max_samples_per_capture":65536,)"
                    R"("capture_ring_slabs":2}})",
                    data_dir_.string())})) {
    auto endpoint = bus.create_endpoint(
        {.name = "test",
         .queue_capacity = 256,
         .overflow_policy = ws::OverflowPolicy::DropOldest});
    REQUIRE(endpoint.has_value());
    endpoint_ = *std::move(endpoint);
    auto subscribed = bus.subscribe<acq::PreviewEnvelopeReady>(
        endpoint_, [this](const acq::PreviewEnvelopeReady& picture) {
          {
            std::scoped_lock lock(mutex_);
            ++pictures_;
            last_fired_ = picture.trigger_fired;
          }
          cv_.notify_all();
        });
    REQUIRE(subscribed.has_value());
    subscription_ = *std::move(subscribed);
    REQUIRE(endpoint_->start_worker().has_value());
    REQUIRE(hardware.initialize("config/systems/hardware.json", "{}"));
    REQUIRE(hardware.start());
    REQUIRE(acquisition->initialize("config/systems/acquisition.json", "{}"));
    REQUIRE(acquisition->start());
  }

  ~Rig() {
    if (acquisition) {
      (void)acquisition->stop().has_value();
    }
    (void)hardware.stop().has_value();
    subscription_.unsubscribe();
    (void)endpoint_->stop_and_drain().has_value();
    std::error_code ec;
    std::filesystem::remove_all(data_dir_, ec);
  }
  Rig(const Rig&) = delete;
  Rig& operator=(const Rig&) = delete;

  template <typename Reply, typename Request>
  Reply ask(Request request) {
    auto reply = bus.send_request<Reply>(std::move(request), {},
                                         milliseconds{2 * kLongMs});
    REQUIRE(reply.has_value());
    return *std::move(reply);
  }
  void apply(const hw::AcquisitionConfig& config) {
    REQUIRE(ask<hw::HardwareResult<hw::HardwareConfigOperationResult>>(
                hw::ApplyHardwareConfig{.config = config})
                .has_value());
  }
  void start_view(std::uint32_t fps = 60U) {
    REQUIRE(ask<acq::StartPreviewStream::Response>(
                acq::StartPreviewStream{.target_fps = fps, .bins = 64U})
                .has_value());
  }
  void stop_view() {
    REQUIRE(ask<acq::StopPreviewStream::Response>(acq::StopPreviewStream{})
                .has_value());
  }
  [[nodiscard]] std::future<acq::CapturePreviewFrame::Response> single() {
    return std::async(std::launch::async, [this] {
      auto reply = bus.send_request<acq::CapturePreviewFrame::Response>(
          acq::CapturePreviewFrame{.bins = 64U}, {}, milliseconds{2 * kLongMs});
      return reply.has_value()
                 ? *std::move(reply)
                 : std::unexpected(ws::make_error(
                       acq::AcquisitionErrorCode::CaptureNotFound, "bus"));
    });
  }

  [[nodiscard]] bool next_picture(milliseconds limit) {
    std::unique_lock lock(mutex_);
    const int seen = pictures_;
    return cv_.wait_for(lock, limit, [&] { return pictures_ > seen; });
  }
  [[nodiscard]] bool last_fired() {
    std::scoped_lock lock(mutex_);
    return last_fired_;
  }
  [[nodiscard]] bool reaches(hw::HardwareState state,
                             milliseconds limit) const {
    const auto end = steady_clock::now() + limit;
    while (hardware.status_snapshot().state != state) {
      if (steady_clock::now() >= end) {
        return false;
      }
      std::this_thread::sleep_for(milliseconds{1});
    }
    return true;
  }

 private:
  static hw::DriverFactoryFn stuck_factory(
      const std::shared_ptr<StuckDriver::Control>& stuck) {
    if (!stuck) {
      return {};
    }
    return [stuck] { return std::make_unique<StuckDriver>(stuck); };
  }

  std::filesystem::path data_dir_;
  std::mutex mutex_;
  std::condition_variable cv_;
  int pictures_ = 0;
  bool last_fired_ = false;
  std::shared_ptr<ws::Endpoint> endpoint_;
  ws::SubscriptionHandle subscription_;

 public:
  ws::Bus bus;
  hw::HardwareSystem hardware;
  std::unique_ptr<acq::AcquisitionSystem> acquisition;
};

}  // namespace

TEST_CASE("Live view shows an untriggered picture after auto_trigger_ms",
          "[integration][preview]") {
  Rig rig(100);
  rig.apply(no_trigger(hw::TriggerMode::Auto, 300));
  rig.start_view();
  REQUIRE(rig.next_picture(kSoon));
  CHECK(!rig.last_fired());

  // A single preview follows the same rule, also behind a waiting live view.
  auto single = rig.single();
  REQUIRE(single.wait_for(kSoon) == std::future_status::ready);
  CHECK(single.get().has_value());
}

TEST_CASE("A low capture_timeout_max_ms does not switch live view off",
          "[integration][preview]") {
  Rig rig(
      5000,
      R"({"capture_timeout_default_ms":1000,"capture_timeout_max_ms":1000})");
  rig.start_view();
  CHECK(rig.next_picture(kSoon));
}

TEST_CASE("Stopping the live view ends a waiting picture at once",
          "[integration][preview]") {
  Rig rig(kLongMs);
  rig.apply(no_trigger(hw::TriggerMode::Normal));
  rig.start_view();
  REQUIRE(rig.reaches(hw::HardwareState::Previewing, kSoon));
  rig.stop_view();
  CHECK(rig.reaches(hw::HardwareState::Idle, milliseconds{1000}));

  // Started again in the same moment, it goes on without a long gap.
  rig.apply(no_trigger(hw::TriggerMode::Auto, 20));
  rig.start_view();
  for (int i = 0; i < 20; ++i) {
    rig.stop_view();
    rig.start_view();
    CAPTURE(i);
    REQUIRE(rig.next_picture(kSoon));
  }
}

TEST_CASE("A live view that starts again does not wait for the old tick",
          "[integration][preview]") {
  Rig rig(kLongMs);
  rig.start_view(1U);
  REQUIRE(rig.next_picture(kSoon));
  const auto start = steady_clock::now();
  constexpr int kRestarts = 12;
  for (int i = 0; i < kRestarts; ++i) {
    rig.stop_view();
    rig.start_view(1U);
    REQUIRE(rig.next_picture(kSoon));
  }
  // One picture per second, if each had waited for its turn.
  CHECK(steady_clock::now() - start < milliseconds{1000 * kRestarts / 4});
}

TEST_CASE("Stopping the live view does not abort a block capture",
          "[integration][preview]") {
  Rig rig(kLongMs);
  rig.apply(no_trigger(hw::TriggerMode::Normal));
  rig.start_view();
  REQUIRE(rig.reaches(hw::HardwareState::Previewing, kSoon));
  auto submission = rig.ask<acq::RequestCapture::Response>(
      acq::RequestCapture{.timeout_ms = 1000U});
  REQUIRE(submission.has_value());
  REQUIRE(rig.reaches(hw::HardwareState::Capturing, milliseconds{900}));
  rig.stop_view();
  const auto capture = submission->wait_for(kSoon);
  REQUIRE(!capture.has_value());
  CHECK(capture.error().wire_code() == "CaptureTimeout");
}

TEST_CASE("The systems stop at once while previews wait",
          "[integration][preview][lifecycle]") {
  Rig rig(kLongMs);
  rig.apply(no_trigger(hw::TriggerMode::Auto, 60'000));
  const bool with_view = GENERATE(true, false);
  CAPTURE(with_view);
  if (with_view) {
    rig.start_view();
    REQUIRE(rig.reaches(hw::HardwareState::Previewing, kSoon));
  }
  auto first = rig.single();
  auto second = rig.single();
  REQUIRE(rig.reaches(hw::HardwareState::Previewing, kSoon));
  const auto start = steady_clock::now();
  REQUIRE(rig.acquisition->stop().has_value());
  REQUIRE(rig.hardware.stop().has_value());
  CHECK(steady_clock::now() - start < kSoon);
  CHECK(!first.get().has_value());
  CHECK(!second.get().has_value());
}

TEST_CASE("Stopping does not miss a single preview that is just starting",
          "[integration][preview][lifecycle][stress]") {
  Rig rig(kLongMs);
  rig.apply(no_trigger(hw::TriggerMode::Normal));
  for (int i = 0; i < 60; ++i) {
    CAPTURE(i);
    auto single = rig.single();
    std::this_thread::sleep_for(std::chrono::microseconds{i * 10});
    const auto start = steady_clock::now();
    REQUIRE(rig.acquisition->stop().has_value());
    REQUIRE(steady_clock::now() - start < kSoon);
    CHECK(!single.get().has_value());
    REQUIRE(rig.acquisition->start().has_value());
  }
}

TEST_CASE("Memory stays taken until a hanging driver is done with it",
          "[integration][capture_memory]") {
  const bool preview = GENERATE(false, true);
  CAPTURE(preview);
  const auto driver = std::make_shared<StuckDriver::Control>();
  Rig rig(kLongMs, "", driver);
  const auto attempt = [&]() -> std::optional<acq::AcquisitionErrorCode> {
    if (preview) {
      const auto picture = rig.single().get();
      return picture.has_value() ? std::nullopt
                                 : std::optional(picture.error().code);
    }
    const auto capture = acq::request_capture_sync(rig.bus, {});
    return capture.has_value() ? std::nullopt
                               : std::optional(capture.error().error.code);
  };

  // The driver holds the memory of the first, the queue that of the second.
  CHECK(attempt() == acq::AcquisitionErrorCode::CaptureNotFound);
  CHECK(attempt() == acq::AcquisitionErrorCode::CaptureNotFound);
  CHECK(attempt() == acq::AcquisitionErrorCode::NoFreeSlab);

  driver->let_go();
  const auto end = steady_clock::now() + kSoon;
  auto failure = attempt();
  while (failure.has_value() && steady_clock::now() < end) {
    failure = attempt();
  }
  CHECK(!failure.has_value());
}

TEST_CASE("A hanging driver may write after AcquisitionSystem is gone",
          "[integration][capture_memory]") {
  const auto driver = std::make_shared<StuckDriver::Control>();
  Rig rig(kLongMs, "", driver);
  CHECK(!acq::request_capture_sync(rig.bus, {}).has_value());
  CHECK(!rig.single().get().has_value());
  rig.acquisition.reset();
  driver->let_go();
  CHECK(driver->finishes_one());
}
