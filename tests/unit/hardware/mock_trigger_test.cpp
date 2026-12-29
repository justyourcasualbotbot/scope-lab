// The simulator's trigger, seen through MockDriver captures.

#include "details/systems/hardware/mock_trigger.h"

#include <systems/hardware/hardware_types.h>

#include <array>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <future>
#include <numbers>
#include <span>
#include <stop_token>
#include <thread>
#include <vector>

#include "details/systems/hardware/mock_driver.h"

namespace {

using namespace ws::systems::hardware;
using namespace ws::systems::hardware::detail;
using Catch::Approx;
using std::chrono::milliseconds;

constexpr std::size_t kSamples = 4096;
constexpr std::size_t kTrigger = 1024;

struct Shot {
  std::array<std::vector<std::int16_t>, kAnalogChannelCount> analog;
  std::array<std::vector<std::int16_t>, kDigitalPortCount> digital;
  CapturedBlockMetadata meta;

  // Volts of channel `ch` as the capture metadata says to read them.
  [[nodiscard]] double volts(std::size_t ch, std::size_t i) const {
    for (const auto& scale : meta.active_analog_scales()) {
      if (analog_channel_index(scale.channel) == ch) {
        return (analog[ch][i] * scale.volts_per_count) + scale.offset_volts;
      }
    }
    FAIL("channel is not enabled");
    return 0.0;
  }
  [[nodiscard]] bool bit(std::size_t pin, std::size_t i) const {
    return ((digital[pin / 8U][i] >> (pin % 8U)) & 1) != 0;
  }
};

// Everything enabled: 10 MS/s, 4096 samples, trigger at sample 1024.
[[nodiscard]] AcquisitionConfig all_on() {
  AcquisitionConfig config = default_acquisition_config();
  for (auto& channel : config.channels) {
    channel.enabled = true;
  }
  for (auto& port : config.digital_ports) {
    port.enabled = true;
  }
  return config;
}

[[nodiscard]] MockDriverConfig mock_config() {
  MockDriverConfig config;
  config.profiles_dir = "config/profiles";
  return config;
}

struct Scope {
  explicit Scope(const MockDriverConfig& config = mock_config())
      : driver(config) {
    REQUIRE(driver.open().has_value());
  }

  [[nodiscard]] HardwareResult<Shot> capture(std::uint32_t timeout_ms = 2000,
                                             const std::stop_token& stop = {}) {
    Shot shot;
    CaptureBufferTarget target;
    for (std::size_t i = 0; i < kAnalogChannelCount; ++i) {
      shot.analog[i].assign(kSamples, 0);
      target.analog[i] = shot.analog[i];
    }
    for (std::size_t i = 0; i < kDigitalPortCount; ++i) {
      shot.digital[i].assign(kSamples, 0);
      target.digital[i] = shot.digital[i];
    }
    auto meta = driver.arm_and_capture_into(target, timeout_ms, stop);
    if (!meta.has_value()) {
      return std::unexpected(meta.error());
    }
    shot.meta = *meta;
    return shot;
  }

  [[nodiscard]] Shot shot(const AcquisitionConfig& config) {
    REQUIRE(driver.apply_config(config).has_value());
    auto result = capture();
    REQUIRE(result.has_value());
    return *result;
  }

  MockDriver driver;
};

[[nodiscard]] AcquisitionConfig triggered(
    TriggerSource source, TriggerDirection direction, double threshold_v,
    TriggerMode mode = TriggerMode::Normal) {
  AcquisitionConfig config = all_on();
  config.trigger.source = source;
  config.trigger.direction = direction;
  config.trigger.threshold_v = threshold_v;
  config.trigger.mode = mode;
  return config;
}

// Nothing reaches 1.9 V: channel A is a 1.2 V sine in the default config.
[[nodiscard]] AcquisitionConfig unreachable(TriggerMode mode,
                                            std::uint32_t auto_trigger_ms) {
  AcquisitionConfig config =
      triggered(TriggerSource::A, TriggerDirection::Rising, 1.9, mode);
  config.trigger.auto_trigger_ms = auto_trigger_ms;
  return config;
}

struct Timed {
  HardwareResult<Shot> result;
  milliseconds elapsed;
};

[[nodiscard]] Timed timed_capture(Scope& scope, std::uint32_t timeout_ms) {
  const auto start = std::chrono::steady_clock::now();
  auto result = scope.capture(timeout_ms);
  return {.result = std::move(result),
          .elapsed = std::chrono::duration_cast<milliseconds>(
              std::chrono::steady_clock::now() - start)};
}

}  // namespace

TEST_CASE("Crossing time of a sine, a square and a PWM signal",
          "[mock][trigger]") {
  using enum TriggerDirection;
  const auto shift = [](const MockChannelSignal& signal, double level,
                        TriggerDirection direction) {
    return mock_analog_trigger_shift(signal, false, level, -1.0, 1.0,
                                     direction);
  };
  // 1 kHz sine of amplitude 0.5: it reaches 0.25 a twelfth of a period in.
  MockChannelSignal signal{.frequency_hz = 1000.0, .amplitude_ratio = 0.5};
  CHECK(shift(signal, 0.0, Rising) == 0.0);
  CHECK(shift(signal, 0.25, Rising) == Approx(1.0e-3 / 12.0));
  CHECK(shift(signal, 0.25, Falling) == Approx(5.0e-3 / 12.0));
  CHECK(shift(signal, 0.25, Either) == Approx(1.0e-3 / 12.0));
  CHECK(shift(signal, -0.25, Either) == Approx(7.0e-3 / 12.0));
  for (const double out_of_reach : {0.5, -0.5, 2.0}) {
    CHECK_FALSE(shift(signal, out_of_reach, Either).has_value());
  }
  // A quarter period of phase: the crossing comes that much sooner.
  signal.phase_rad = std::numbers::pi / 2.0;
  CHECK(shift(signal, 0.0, Falling) == Approx(0.25e-3));

  signal = {.kind = MockSignalKind::Pwm,
            .frequency_hz = 1000.0,
            .amplitude_ratio = 0.5,
            .duty_cycle = 0.25};
  CHECK(shift(signal, 0.1, Rising) == 0.0);
  CHECK(shift(signal, 0.1, Falling) == Approx(0.25e-3));
  signal.kind = MockSignalKind::Square;  // Always half and half.
  CHECK(shift(signal, 0.1, Falling) == Approx(0.5e-3));
}

TEST_CASE("Injected clipping has its jump at the trigger for any phase",
          "[mock][trigger]") {
  for (const int quarter : {0, 1, 2, 3, 4}) {
    for (const bool rising : {true, false}) {
      CAPTURE(quarter, rising);
      const MockChannelSignal signal{
          .frequency_hz = 1000.0,
          .phase_rad = quarter * std::numbers::pi / 2.0};
      const auto shift = mock_analog_trigger_shift(
          signal, true, 0.0, -1.0, 1.0,
          rising ? TriggerDirection::Rising : TriggerDirection::Falling);
      REQUIRE(shift.has_value());
      const double after = rising ? 1.5 : -1.5;
      const double at = shift.value_or(0.0);
      CHECK(mock_signal_at(signal, at, true) == after);
      CHECK(mock_signal_at(signal, at - 1.0e-7, true) == -after);
    }
  }
}

TEST_CASE("Digital trigger shift finds the next edge of a pin",
          "[mock][trigger]") {
  // PORT0 pin 0 toggles every sample, rising into the odd ones.
  CHECK(mock_digital_trigger_shift(0, 0, 1025, TriggerDirection::Rising, 0) ==
        0U);
  CHECK(mock_digital_trigger_shift(0, 0, 1024, TriggerDirection::Rising, 0) ==
        1U);
  CHECK(mock_digital_trigger_shift(0, 0, 1024, TriggerDirection::Either, 0) ==
        0U);
  // Also with the trigger on the very first sample.
  CHECK(mock_digital_trigger_shift(0, 3, 0, TriggerDirection::Falling, 0) ==
        0U);
}

TEST_CASE("Default trigger leaves the picture as it was", "[mock][trigger]") {
  Scope scope;
  const Shot shot = scope.shot(all_on());
  CHECK(shot.meta.trigger_fired);
  // Channel A: 10 kHz sine, 60 % of full scale, zero phase at the trigger.
  for (std::size_t i = 0; i < kSamples; ++i) {
    const double t = (static_cast<double>(i) - kTrigger) * (1.0 / 10'000'000.0);
    const double norm =
        0.6 * std::sin((2.0 * std::numbers::pi * 10'000.0 * t) + 0.0);
    REQUIRE(shot.analog[0][i] == std::llround(norm * 32512.0));
  }
}

TEST_CASE("Analog trigger sample reads the level, in the wanted direction",
          "[mock][trigger]") {
  Scope scope;
  const double level = GENERATE(-0.7, 0.0, 0.5, 1.1);
  CAPTURE(level);
  const Shot rising =
      scope.shot(triggered(TriggerSource::A, TriggerDirection::Rising, level));
  CHECK(rising.meta.trigger_fired);
  CHECK(rising.volts(0, kTrigger) == Approx(level).margin(0.002));
  CHECK(rising.volts(0, kTrigger - 5) < level);
  CHECK(rising.volts(0, kTrigger + 5) > level);

  const Shot falling =
      scope.shot(triggered(TriggerSource::A, TriggerDirection::Falling, level));
  CHECK(falling.volts(0, kTrigger) == Approx(level).margin(0.002));
  CHECK(falling.volts(0, kTrigger - 5) > level);
  CHECK(falling.volts(0, kTrigger + 5) < level);

  // "either" takes the edge that comes first: the rising one from phase zero
  // for levels the sine meets on the way up first.
  const Shot either =
      scope.shot(triggered(TriggerSource::A, TriggerDirection::Either, level));
  CHECK(either.analog[0] == (level < 0.0 ? falling : rising).analog[0]);
}

TEST_CASE("Trigger level is in volts at the probe tip", "[mock][trigger]") {
  Scope scope;
  AcquisitionConfig config =
      triggered(TriggerSource::A, TriggerDirection::Rising, 9.0);
  config.channels[0].offset_v = 0.3;
  config.channels[0].probe_attenuation = ProbeAttenuation::X10;
  const Shot shot = scope.shot(config);
  CHECK(shot.volts(0, kTrigger) == Approx(9.0).margin(0.02));
  CHECK(shot.volts(0, kTrigger - 5) < 9.0);
  CHECK(shot.volts(0, kTrigger + 5) > 9.0);
}

TEST_CASE("All analog channels shift with the trigger channel",
          "[mock][trigger]") {
  Scope scope;
  const Shot still = scope.shot(all_on());
  // Half a period of channel A: exactly 500 samples.
  const Shot moved =
      scope.shot(triggered(TriggerSource::A, TriggerDirection::Falling, 0.0));
  for (std::size_t ch = 0; ch < kAnalogChannelCount; ++ch) {
    CAPTURE(ch);
    std::size_t different = 0;
    for (std::size_t i = 0; i + 500 < kSamples; ++i) {
      if (std::abs(moved.analog[ch][i] - still.analog[ch][i + 500]) > 1) {
        ++different;  // Only a square edge that falls on a sample may differ.
      }
    }
    CHECK(different <= 4);
  }
  CHECK(moved.digital == still.digital);
}

TEST_CASE("Square and PWM channels trigger on their edges", "[mock][trigger]") {
  Scope scope;
  // B is a square wave, C a PWM signal; both swing around zero.
  const auto [source, ch] = GENERATE(table<TriggerSource, std::size_t>(
      {{TriggerSource::B, 1U}, {TriggerSource::C, 2U}}));
  CAPTURE(ch);
  const Shot rising =
      scope.shot(triggered(source, TriggerDirection::Rising, 0.3));
  CHECK(rising.volts(ch, kTrigger - 1) < 0.0);
  CHECK(rising.volts(ch, kTrigger) > 0.0);
  const Shot falling =
      scope.shot(triggered(source, TriggerDirection::Falling, -0.3));
  CHECK(falling.volts(ch, kTrigger - 1) > 0.0);
  CHECK(falling.volts(ch, kTrigger) < 0.0);
}

TEST_CASE("A clipped rail never passes the ADC limit", "[mock][trigger]") {
  MockDriverConfig mock = mock_config();
  mock.channel_signals[0] = {.kind = MockSignalKind::ClippedRail,
                             .frequency_hz = 10'000.0};
  Scope scope(mock);
  const Shot shot =
      scope.shot(triggered(TriggerSource::A, TriggerDirection::Rising, 1.5));
  CHECK(shot.volts(0, kTrigger) == Approx(1.5).margin(0.005));
  CHECK(shot.volts(0, kTrigger - 5) < 1.5);

  // The signal would swing to 3 V, but the 2 V range stops at 2 V.
  REQUIRE(scope.driver
              .apply_config(
                  triggered(TriggerSource::A, TriggerDirection::Rising, 2.5))
              .has_value());
  const auto missed = scope.capture(30);
  REQUIRE_FALSE(missed.has_value());
  CHECK(missed.error().code == HardwareErrorCode::CaptureTimeout);
}

TEST_CASE("Injected clipping triggers on its rail jumps", "[mock][trigger]") {
  Scope scope;
  scope.driver.set_inject_clip_mask(0x01);
  const auto direction =
      GENERATE(TriggerDirection::Rising, TriggerDirection::Falling);
  const Shot shot = scope.shot(triggered(TriggerSource::A, direction, 1.5));
  const double up = direction == TriggerDirection::Rising ? 1.0 : -1.0;
  CHECK(up * shot.volts(0, kTrigger - 1) < -1.9);
  CHECK(up * shot.volts(0, kTrigger) > 1.9);
}

TEST_CASE("Digital trigger moves both ports to an edge of the pin",
          "[mock][trigger]") {
  Scope scope;
  const Shot still = scope.shot(all_on());
  for (std::size_t pin = 0; pin < kDigitalChannelCount; ++pin) {
    for (const auto direction :
         {TriggerDirection::Rising, TriggerDirection::Falling}) {
      CAPTURE(pin, to_string(direction));
      AcquisitionConfig config =
          triggered(pin < 8 ? TriggerSource::Port0 : TriggerSource::Port1,
                    direction, 0.0);
      config.trigger.digital_pin = static_cast<std::uint8_t>(pin);
      const Shot shot = scope.shot(config);
      CHECK(shot.meta.trigger_fired);
      CHECK(shot.bit(pin, kTrigger - 1) ==
            (direction == TriggerDirection::Falling));
      CHECK(shot.bit(pin, kTrigger) == (direction == TriggerDirection::Rising));
      CHECK(shot.analog == still.analog);
      // One shift for both ports.
      bool found = false;
      for (std::size_t k = 0; k < 512 && !found; ++k) {
        found = true;
        for (std::size_t i = 0; i < 1024 && found; ++i) {
          found = shot.digital[0][i] == still.digital[0][i + k] &&
                  shot.digital[1][i] == still.digital[1][i + k];
        }
      }
      CHECK(found);
    }
  }
}

TEST_CASE("Nothing is connected to EXT", "[mock][trigger]") {
  Scope scope;
  AcquisitionConfig config =
      triggered(TriggerSource::Ext, TriggerDirection::Either, 0.0);
  REQUIRE(scope.driver.apply_config(config).has_value());
  const auto missed = scope.capture(30);
  REQUIRE_FALSE(missed.has_value());
  CHECK(missed.error().code == HardwareErrorCode::CaptureTimeout);

  config.trigger.mode = TriggerMode::Auto;
  config.trigger.auto_trigger_ms = 5;
  CHECK_FALSE(scope.shot(config).meta.trigger_fired);
}

TEST_CASE("A missing trigger ends as the trigger mode says",
          "[mock][trigger]") {
  Scope scope;
  const auto apply = [&scope](TriggerMode mode, std::uint32_t auto_ms) {
    REQUIRE(scope.driver.apply_config(unreachable(mode, auto_ms)).has_value());
  };

  for (const auto mode : {TriggerMode::Normal, TriggerMode::Single}) {
    apply(mode, 1);
    const Timed waited = timed_capture(scope, 60);
    REQUIRE(!waited.result.has_value());
    CHECK(waited.result.error().code == HardwareErrorCode::CaptureTimeout);
    CHECK(waited.elapsed >= milliseconds(60));
  }

  apply(TriggerMode::Auto, 60);
  const Timed fired = timed_capture(scope, 5000);
  REQUIRE(fired.result.has_value());
  CHECK_FALSE(fired.result->meta.trigger_fired);
  CHECK(fired.elapsed >= milliseconds(60));
  CHECK(fired.elapsed < milliseconds(2000));

  // Auto trigger not before the timeout, and "0 waits for ever".
  for (const std::uint32_t auto_ms : {60U, 500U, 0U}) {
    CAPTURE(auto_ms);
    apply(TriggerMode::Auto, auto_ms);
    const auto missed = scope.capture(60);
    REQUIRE_FALSE(missed.has_value());
    CHECK(missed.error().code == HardwareErrorCode::CaptureTimeout);
  }

  apply(TriggerMode::None, 1000);
  const Timed none = timed_capture(scope, 5000);
  REQUIRE(none.result.has_value());
  CHECK_FALSE(none.result->meta.trigger_fired);
  CHECK(none.elapsed < milliseconds(500));
}

TEST_CASE("Simulated delay and auto trigger stay within the timeout",
          "[mock][trigger]") {
  Scope scope;
  REQUIRE(scope.driver.apply_config(unreachable(TriggerMode::Auto, 80))
              .has_value());
  scope.driver.set_simulated_delay_ms(60);
  const Timed both = timed_capture(scope, 5000);
  REQUIRE(both.result.has_value());
  CHECK(both.elapsed >= milliseconds(140));
  const auto missed = scope.capture(100);
  REQUIRE_FALSE(missed.has_value());
  CHECK(missed.error().code == HardwareErrorCode::CaptureTimeout);
}

TEST_CASE("An untriggered picture runs free only with motion",
          "[mock][trigger]") {
  const auto mode = GENERATE(TriggerMode::None, TriggerMode::Auto);
  const AcquisitionConfig config = unreachable(mode, 1);

  Scope still;
  const Shot first = still.shot(config);
  CHECK(still.shot(config).analog == first.analog);
  CHECK(still.shot(config).digital == first.digital);

  MockDriverConfig moving_config = mock_config();
  moving_config.motion = true;
  Scope moving(moving_config);
  // Noise is a few tens of counts; a new phase moves samples by thousands.
  const Shot a = moving.shot(config);
  int moved = 0;
  for (int n = 0; n < 3; ++n) {
    const Shot b = moving.shot(config);
    if (std::abs(a.analog[0][kTrigger] - b.analog[0][kTrigger]) > 500) {
      ++moved;
    }
  }
  CHECK(moved >= 2);
}

TEST_CASE("With motion a level near the peak fires later", "[mock][trigger]") {
  // Above the still peak of 1.2 V, within the 3 % that motion adds.
  const AcquisitionConfig config =
      triggered(TriggerSource::A, TriggerDirection::Rising, 1.22);
  Scope still;
  REQUIRE(still.driver.apply_config(config).has_value());
  CHECK_FALSE(still.capture(50).has_value());

  MockDriverConfig moving_config = mock_config();
  moving_config.motion = true;
  Scope moving(moving_config);
  REQUIRE(moving.driver.apply_config(config).has_value());
  for (int n = 0; n < 4; ++n) {
    const auto shot = moving.capture(20'000);
    REQUIRE(shot.has_value());
    CHECK(shot->meta.trigger_fired);
    CHECK(shot->volts(0, kTrigger) == Approx(1.22).margin(0.01));
  }
}

TEST_CASE("Waiting for a trigger ends at once on abort, stop and disconnect",
          "[mock][trigger][abort]") {
  MockDriverConfig config = mock_config();
  config.motion = GENERATE(false, true);
  Scope scope(config);
  REQUIRE(scope.driver.apply_config(unreachable(TriggerMode::Normal, 0))
              .has_value());

  const int how = GENERATE(0, 1, 2);
  CAPTURE(how);
  std::stop_source stop;
  const auto start = std::chrono::steady_clock::now();
  auto waiting = std::async(std::launch::async, [&] {
    return scope.capture(30'000, stop.get_token());
  });
  REQUIRE(waiting.wait_for(milliseconds(50)) == std::future_status::timeout);
  if (how == 0) {
    scope.driver.abort_capture();
  } else if (how == 1) {
    stop.request_stop();
  } else {
    scope.driver.set_inject_disconnect(true);
  }
  const auto result = waiting.get();
  REQUIRE_FALSE(result.has_value());
  CHECK(result.error().code == (how == 2 ? HardwareErrorCode::DeviceNotFound
                                         : HardwareErrorCode::CaptureAborted));
  CHECK(std::chrono::steady_clock::now() - start < milliseconds(5000));
}
