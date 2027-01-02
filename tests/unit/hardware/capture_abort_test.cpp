// Aborts with a driver that loses every abort_capture() that comes too early.

#include <systems/hardware/hardware_types.h>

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
using Capture = HardwareResult<CapturedBlockMetadata>;

constexpr milliseconds kSoon{5000};
constexpr std::uint32_t kLongMs = 60'000;

// Like ps5000a: only abort_capture() ends a capture, and only once the device
// is armed. A capture that is never ended fails with DriverError.
class LateArmingDriver final : public detail::IOscilloscope {
 public:
  explicit LateArmingDriver(MockDriverConfig config)
      : inner_(std::move(config)) {}

  HardwareResult<void> open() override { return inner_.open(); }
  HardwareResult<void> close() override {
    check_no_abort_running();
    return inner_.close();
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
    check_no_abort_running();
    return inner_.apply_config(config);
  }

  Capture arm_and_capture_into(const CaptureBufferTarget& /*target*/,
                               std::uint32_t /*timeout_ms*/,
                               std::stop_token /*stop_token*/) override {
    check_no_abort_running();
    std::unique_lock lock(mutex_);
    const int seen = aborts_;
    if (!waits_) {
      // Long enough for a late abort of the capture before.
      if (cv_.wait_for(lock, milliseconds{20},
                       [&] { return aborts_ > seen; })) {
        misplaced_abort_ = true;
      }
      return CapturedBlockMetadata{.num_samples = 1};
    }
    in_capture_ = true;
    cv_.notify_all();
    // Arming takes until the first abort is lost.
    bool aborted = cv_.wait_for(lock, kSoon, [&] { return aborts_ > seen; });
    armed_ = true;
    aborted = aborted && cv_.wait_for(lock, kSoon, [this] { return !armed_; });
    armed_ = false;
    in_capture_ = false;
    return std::unexpected(
        ws::make_error(aborted ? HardwareErrorCode::CaptureAborted
                               : HardwareErrorCode::DriverError,
                       "ended"));
  }

  void abort_capture() noexcept override {
    std::unique_lock lock(mutex_);
    if (!inner_.is_open()) {
      misplaced_abort_ = true;
    }
    abort_running_ = true;
    ++aborts_;
    armed_ = false;
    cv_.notify_all();
    cv_.wait_for(lock, kSoon, [this] { return !aborts_hang_; });
    lock.unlock();
    // Gives a caller that does not wait for the end time to go on.
    std::this_thread::sleep_for(milliseconds{1});
    lock.lock();
    abort_running_ = false;
  }

  void set_waits(bool waits) {
    std::scoped_lock lock(mutex_);
    waits_ = waits;
  }
  void set_aborts_hang(bool hang) {
    {
      std::scoped_lock lock(mutex_);
      aborts_hang_ = hang;
    }
    cv_.notify_all();
  }
  [[nodiscard]] bool reaches_capture() {
    std::unique_lock lock(mutex_);
    return cv_.wait_for(lock, kSoon, [this] { return in_capture_; });
  }
  [[nodiscard]] bool reaches_abort() {
    std::unique_lock lock(mutex_);
    return cv_.wait_for(lock, kSoon, [this] { return abort_running_; });
  }
  [[nodiscard]] bool abort_running() {
    std::scoped_lock lock(mutex_);
    return abort_running_;
  }
  // An abort while closed, during another function, or in the wrong capture.
  [[nodiscard]] bool misplaced_abort() {
    std::scoped_lock lock(mutex_);
    return misplaced_abort_;
  }

 private:
  void check_no_abort_running() {
    std::scoped_lock lock(mutex_);
    misplaced_abort_ = misplaced_abort_ || abort_running_;
  }

  MockDriver inner_;
  std::mutex mutex_;
  std::condition_variable cv_;
  int aborts_ = 0;
  bool waits_ = true;
  bool armed_ = false;
  bool in_capture_ = false;
  bool abort_running_ = false;
  bool aborts_hang_ = false;
  bool misplaced_abort_ = false;
};

class Scope {
 public:
  Scope() : Scope(make_driver()) {}

  [[nodiscard]] std::future<Capture> block(std::uint32_t timeout_ms) {
    return running(worker.enqueue_block_capture({}, std::nullopt, timeout_ms));
  }
  [[nodiscard]] std::future<Capture> preview(std::uint64_t stream_id) {
    return running(
        worker.enqueue_preview_capture({}, std::nullopt, kLongMs, stream_id));
  }

 private:
  static std::unique_ptr<LateArmingDriver> make_driver() {
    MockDriverConfig config;
    config.profiles_dir = "config/profiles";
    return std::make_unique<LateArmingDriver>(std::move(config));
  }
  explicit Scope(std::unique_ptr<LateArmingDriver> owned)
      : driver(*owned), worker(std::move(owned), HardwareWorkerConfig{}) {
    REQUIRE(worker.start(default_acquisition_config()).has_value());
  }
  [[nodiscard]] std::future<Capture> running(
      HardwareResult<std::future<Capture>> queued) {
    REQUIRE(queued.has_value());
    REQUIRE(driver.reaches_capture());
    return *std::move(queued);
  }

 public:
  LateArmingDriver& driver;
  HardwareWorker worker;
};

void check_ends_with(std::future<Capture>& capture, HardwareErrorCode code) {
  const auto result = capture.get();
  REQUIRE(!result.has_value());
  CHECK(result.error().code == code);
}

}  // namespace

TEST_CASE("An abort that comes before arming is not lost",
          "[hardware][abort]") {
  Scope scope;
  bool goes_on = true;

  SECTION("release") {
    auto capture = scope.block(kLongMs);
    REQUIRE(scope.worker.release_hardware().has_value());
    check_ends_with(capture, HardwareErrorCode::CaptureAborted);
    REQUIRE(scope.worker.acquire_hardware(default_acquisition_config())
                .has_value());
  }
  SECTION("new settings") {
    auto capture = scope.preview(1);
    REQUIRE(
        scope.worker.apply_config(default_acquisition_config()).has_value());
    check_ends_with(capture, HardwareErrorCode::CaptureAborted);
  }
  SECTION("end of the live view") {
    auto capture = scope.preview(1);
    scope.worker.end_preview_stream(1);
    check_ends_with(capture, HardwareErrorCode::CaptureAborted);
  }
  SECTION("watchdog") {
    // Long enough to get into the driver on a busy machine.
    auto capture = scope.block(500);
    check_ends_with(capture, HardwareErrorCode::CaptureTimeout);
  }
  SECTION("stop") {
    auto capture = scope.block(kLongMs);
    scope.worker.stop();
    check_ends_with(capture, HardwareErrorCode::CaptureAborted);
    goes_on = false;
  }

  // The capture after that one is left alone.
  if (goes_on) {
    scope.driver.set_waits(false);
    CHECK(scope.worker.execute_block_capture({}, std::nullopt, kLongMs)
              .has_value());
    scope.worker.stop();
  }
  CHECK(!scope.driver.misplaced_abort());
}

TEST_CASE("A slow abort_capture() holds up the capture but no caller",
          "[hardware][abort]") {
  Scope scope;
  auto capture = scope.preview(1);
  scope.driver.set_aborts_hang(true);
  auto applied =
      scope.worker.enqueue_apply_config(default_acquisition_config());
  REQUIRE(applied.has_value());
  REQUIRE(scope.driver.reaches_abort());
  CHECK(scope.worker.pending_queue_depth() == 1);
  scope.worker.end_preview_stream(1);
  CHECK(scope.driver.abort_running());

  scope.driver.set_aborts_hang(false);
  check_ends_with(capture, HardwareErrorCode::CaptureAborted);
  CHECK(applied->get().has_value());
  scope.worker.stop();
  CHECK(!scope.driver.misplaced_abort());
}
