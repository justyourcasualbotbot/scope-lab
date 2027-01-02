// Previews that wait for their trigger: how long, and what ends them.

#include <systems/hardware/hardware_types.h>

#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <thread>
#include <utility>
#include <vector>

#include "details/systems/hardware/hardware_worker.h"
#include "details/systems/hardware/ioscilloscope.h"
#include "details/systems/hardware/mock_driver.h"

namespace {

using namespace ws::systems::hardware;  // NOLINT(google-build-using-namespace)
using detail::HardwareWorker;
using detail::HardwareWorkerConfig;
using detail::MockDriver;
using detail::MockDriverConfig;
using std::chrono::milliseconds;
using std::chrono::steady_clock;
using Capture = HardwareResult<CapturedBlockMetadata>;

// Far below the waiting times in the tests, far above what a busy machine adds.
constexpr milliseconds kSoon{5000};
constexpr std::uint32_t kLongMs = 30'000;

[[nodiscard]] AcquisitionConfig no_trigger(TriggerMode mode,
                                           std::uint32_t auto_ms = 0) {
  AcquisitionConfig config = default_acquisition_config();
  config.trigger.mode = mode;
  config.channels[0].range_mv = 2000;
  config.trigger.threshold_v = 1.9;  // The signal stays below.
  config.trigger.auto_trigger_ms = auto_ms;
  return config;
}

// Never finishes a capture by itself, whatever timeout it is given.
class HangingDriver final : public detail::IOscilloscope {
 public:
  explicit HangingDriver(MockDriverConfig config) : inner_(std::move(config)) {}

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
    return inner_.apply_config(config);
  }
  Capture arm_and_capture_into(const CaptureBufferTarget& /*target*/,
                               std::uint32_t timeout_ms,
                               std::stop_token stop_token) override {
    given_timeout_ms.store(timeout_ms);
    std::mutex mutex;
    std::condition_variable_any cv;
    std::unique_lock lock(mutex);
    cv.wait(lock, stop_token, [] { return false; });
    return std::unexpected(
        ws::make_error(HardwareErrorCode::CaptureAborted, "aborted"));
  }
  void abort_capture() noexcept override { inner_.abort_capture(); }

  std::atomic<std::uint32_t> given_timeout_ms{0};

 private:
  MockDriver inner_;
};

[[nodiscard]] MockDriverConfig mock_config() {
  MockDriverConfig config;
  config.profiles_dir = "config/profiles";
  return config;
}

class Scope {
 public:
  explicit Scope(const AcquisitionConfig& config,
                 std::unique_ptr<detail::IOscilloscope> driver =
                     std::make_unique<MockDriver>(mock_config()))
      : worker(std::move(driver), worker_config()) {
    REQUIRE(worker.start(config).has_value());
    target.analog[0] = samples_;
  }

  [[nodiscard]] std::future<Capture> preview(std::uint64_t stream_id,
                                             std::uint32_t timeout_ms) {
    auto queued = worker.enqueue_preview_capture(target, std::nullopt,
                                                 timeout_ms, stream_id);
    REQUIRE(queued.has_value());
    return *std::move(queued);
  }

  [[nodiscard]] bool reaches(HardwareState state, milliseconds limit) const {
    const auto end = steady_clock::now() + limit;
    while (worker.state() != state) {
      if (steady_clock::now() >= end) {
        return false;
      }
      std::this_thread::sleep_for(milliseconds{1});
    }
    return true;
  }

  CaptureBufferTarget target;

 private:
  static HardwareWorkerConfig worker_config() {
    HardwareWorkerConfig config;
    config.profiles_dir = "config/profiles";
    return config;
  }
  std::vector<std::int16_t> samples_ = std::vector<std::int16_t>(4096, 0);

 public:
  HardwareWorker worker;  // Last: stops before the samples go.
};

void check_ends_with(std::future<Capture>& capture, HardwareErrorCode code) {
  REQUIRE(capture.wait_for(kSoon) == std::future_status::ready);
  const auto result = capture.get();
  REQUIRE(!result.has_value());
  CHECK(result.error().code == code);
}

}  // namespace

TEST_CASE("A preview waits for the automatic trigger on top of its timeout",
          "[hardware][preview][trigger]") {
  Scope scope(no_trigger(TriggerMode::Auto, 300));
  const auto start = steady_clock::now();
  const auto picture =
      scope.worker.execute_preview_capture(scope.target, std::nullopt, 100);
  REQUIRE(picture.has_value());
  CHECK(!picture->trigger_fired);
  CHECK(steady_clock::now() - start >= milliseconds{300});

  // Other trigger modes get no extra time.
  REQUIRE(scope.worker.apply_config(no_trigger(TriggerMode::Normal, 60'000))
              .has_value());
  auto normal = scope.preview(0, 20);
  check_ends_with(normal, HardwareErrorCode::CaptureTimeout);
}

TEST_CASE("A hanging driver is noticed after the longer wait",
          "[hardware][preview][watchdog]") {
  auto driver = std::make_unique<HangingDriver>(mock_config());
  const HangingDriver& seen = *driver;
  Scope scope(no_trigger(TriggerMode::Auto, 200), std::move(driver));
  const auto start = steady_clock::now();
  auto preview = scope.preview(1, 50);
  check_ends_with(preview, HardwareErrorCode::CaptureTimeout);
  CHECK(steady_clock::now() - start >= milliseconds{250});
  CHECK(seen.given_timeout_ms.load() == 250);
}

TEST_CASE("Ending a live view ends its waiting preview and the state",
          "[hardware][preview][abort]") {
  Scope scope(no_trigger(TriggerMode::Normal));
  auto waiting = scope.preview(1, kLongMs);
  REQUIRE(scope.reaches(HardwareState::Previewing, kSoon));
  scope.worker.end_preview_stream(1);
  check_ends_with(waiting, HardwareErrorCode::CaptureAborted);
  CHECK(scope.worker.state() == HardwareState::Idle);

  // A preview that arrives after the end of its live view never starts.
  auto late = scope.preview(1, kLongMs);
  check_ends_with(late, HardwareErrorCode::CaptureAborted);

  // Between two pictures nothing runs, but the state has to change as well.
  // Without the end it would stay for 1.5 s.
  REQUIRE(scope.worker.apply_config(default_acquisition_config()).has_value());
  REQUIRE(scope.preview(2, kLongMs).get().has_value());
  REQUIRE(scope.worker.state() == HardwareState::Previewing);
  scope.worker.end_preview_stream(2);
  CHECK(scope.reaches(HardwareState::Idle, milliseconds{1000}));
}

TEST_CASE("The end of a live view leaves everything else alone",
          "[hardware][preview][abort]") {
  constexpr std::uint32_t kShortMs = 150;

  // A newer live view and a single preview run into their own timeout.
  for (const std::uint64_t stream_id : {2ULL, 0ULL}) {
    CAPTURE(stream_id);
    Scope scope(no_trigger(TriggerMode::Normal));
    auto other = scope.preview(stream_id, kShortMs);
    REQUIRE(scope.reaches(HardwareState::Previewing, kSoon));
    scope.worker.end_preview_stream(1);
    check_ends_with(other, HardwareErrorCode::CaptureTimeout);
  }

  // So do a running and a queued block capture.
  Scope scope(no_trigger(TriggerMode::Normal));
  auto running =
      scope.worker.enqueue_block_capture(scope.target, std::nullopt, kShortMs);
  auto queued =
      scope.worker.enqueue_block_capture(scope.target, std::nullopt, kShortMs);
  REQUIRE(running.has_value());
  REQUIRE(queued.has_value());
  REQUIRE(scope.reaches(HardwareState::Capturing, kSoon));
  scope.worker.end_preview_stream(3);
  check_ends_with(*running, HardwareErrorCode::CaptureTimeout);
  check_ends_with(*queued, HardwareErrorCode::CaptureTimeout);
}

TEST_CASE("Old live views and single previews leave a newer live view alone",
          "[hardware][preview]") {
  Scope scope(default_acquisition_config());
  REQUIRE(scope.preview(5, kLongMs).get().has_value());
  REQUIRE(scope.preview(0, kLongMs).get().has_value());
  scope.worker.end_preview_stream(4);
  auto late = scope.preview(4, kLongMs);
  check_ends_with(late, HardwareErrorCode::CaptureAborted);
  CHECK(!scope.reaches(HardwareState::Idle, milliseconds{100}));
  scope.worker.end_preview_stream(5);
  CHECK(scope.reaches(HardwareState::Idle, milliseconds{1000}));

  // After a restart no live view has ended yet.
  scope.worker.stop();
  REQUIRE(scope.worker.start(default_acquisition_config()).has_value());
  CHECK(scope.preview(1, kLongMs).get().has_value());
}

TEST_CASE("Block captures survive live views that end at the same moment",
          "[hardware][preview][abort][stress]") {
  Scope scope(default_acquisition_config());
  std::atomic<std::uint64_t> stream_id{1};
  std::jthread viewer([&](const std::stop_token& stop) {
    while (!stop.stop_requested()) {
      const std::uint64_t id = stream_id.load();
      auto preview = scope.worker.enqueue_preview_capture(
          scope.target, std::nullopt, kLongMs, id);
      scope.worker.end_preview_stream(id);
      stream_id.store(id + 1);
      if (preview.has_value()) {
        preview->wait();
      }
    }
  });
  for (int i = 0; i < 200; ++i) {
    const auto block =
        scope.worker.execute_block_capture(scope.target, std::nullopt, kLongMs);
    CAPTURE(i);
    REQUIRE(block.has_value());
  }
}

TEST_CASE("Acquiring and releasing do not wait for a preview trigger",
          "[hardware][preview][lifecycle]") {
  Scope scope(no_trigger(TriggerMode::Auto, 60'000));
  const auto start = steady_clock::now();
  auto first = scope.preview(1, kLongMs);
  REQUIRE(scope.reaches(HardwareState::Previewing, kSoon));
  REQUIRE(scope.worker.acquire_hardware(no_trigger(TriggerMode::Auto, 60'000))
              .has_value());
  check_ends_with(first, HardwareErrorCode::CaptureAborted);

  auto second = scope.preview(1, kLongMs);
  REQUIRE(second.wait_for(milliseconds{30}) == std::future_status::timeout);
  REQUIRE(scope.worker.release_hardware().has_value());
  check_ends_with(second, HardwareErrorCode::CaptureAborted);
  CHECK(steady_clock::now() - start < kSoon);
}
