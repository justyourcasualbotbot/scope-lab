#include "details/systems/hardware/mock_trigger.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <optional>

namespace ws::systems::hardware::detail {
namespace {

constexpr double kTwoPi = 2.0 * std::numbers::pi;
// In cycles. Puts a sample that would fall on a jump safely behind it.
constexpr double kPastEdge = 1.0e-9;
// The slowest digital pin repeats after this many samples.
constexpr std::uint64_t kDigitalPatternPeriod = 512;

[[nodiscard]] double fraction(double value) noexcept {
  return value - std::floor(value);
}

[[nodiscard]] double pwm_duty(const MockChannelSignal& signal) noexcept {
  return std::clamp(signal.duty_cycle, 0.01, 0.99);
}

}  // namespace

double mock_signal_at(const MockChannelSignal& signal, double t_sec,
                      bool clip_injected) noexcept {
  const double phase_angle =
      ((kTwoPi * signal.frequency_hz) * t_sec) + signal.phase_rad;
  const double cycles =
      (signal.frequency_hz * t_sec) + (signal.phase_rad / kTwoPi);
  if (clip_injected) {
    return fraction(cycles) < 0.5 ? 1.5 : -1.5;
  }

  switch (signal.kind) {
    case MockSignalKind::Sine:
      return signal.dc_offset_ratio +
             (signal.amplitude_ratio * std::sin(phase_angle));
    case MockSignalKind::Square:
    case MockSignalKind::Pwm: {
      const double duty =
          signal.kind == MockSignalKind::Pwm ? pwm_duty(signal) : 0.5;
      const double polarity = (fraction(cycles) < duty) ? 1.0 : -1.0;
      return signal.dc_offset_ratio + (signal.amplitude_ratio * polarity);
    }
    case MockSignalKind::ClippedRail:
      return signal.dc_offset_ratio + (1.5 * std::sin(phase_angle));
  }
  return 0.0;
}

std::optional<double> mock_analog_trigger_shift(
    const MockChannelSignal& signal, bool clip_injected, double level,
    double low, double high, TriggerDirection direction) noexcept {
  const bool square = clip_injected || signal.kind == MockSignalKind::Square ||
                      signal.kind == MockSignalKind::Pwm;
  double offset = signal.dc_offset_ratio;
  double amplitude = signal.amplitude_ratio;
  if (clip_injected) {
    offset = 0.0;
    amplitude = 1.5;
  } else if (signal.kind == MockSignalKind::ClippedRail) {
    amplitude = 1.5;
  }
  if (signal.frequency_hz <= 0.0 ||
      level <= std::max(low, offset - amplitude) ||
      level >= std::min(high, offset + amplitude)) {
    return std::nullopt;
  }

  // Where in its cycle the signal crosses the level, going up and going down.
  double up = 0.0;
  double down = 0.5;
  if (!square) {
    up = std::asin((level - offset) / amplitude) / kTwoPi;
    down = 0.5 - up;
  } else if (!clip_injected && signal.kind == MockSignalKind::Pwm) {
    down = pwm_duty(signal);
  }

  const double start = signal.phase_rad / kTwoPi;
  const double to_up = fraction(up - start);
  const double to_down = fraction(down - start);
  double cycles = direction == TriggerDirection::Falling ? to_down : to_up;
  if (direction == TriggerDirection::Either) {
    cycles = std::min(to_up, to_down);
  }
  if (square && cycles > 0.0) {
    cycles += kPastEdge;
  }
  return cycles / signal.frequency_hz;
}

std::int16_t mock_digital_sample(std::size_t port_index,
                                 std::uint64_t sample_index,
                                 std::uint64_t seed) noexcept {
  if (port_index == 0) {
    // PORT0 (D0..D7): D0..D3 binary clock dividers + D4..D7 seeded nibble.
    const auto low_nibble = static_cast<std::uint16_t>(sample_index & 0x0FULL);
    const auto high_nibble = static_cast<std::uint16_t>(
        (((sample_index >> 4U) ^ (seed & 0x0FULL)) & 0x0FULL) << 4U);
    return static_cast<std::int16_t>(low_nibble | high_nibble);
  }

  // PORT1 (D8..D15): D8..D11 shifted counter + D12..D15 seeded nibble.
  const auto low_nibble =
      static_cast<std::uint16_t>((((sample_index >> 2U) + 1ULL) & 0x0FULL));
  const auto high_nibble = static_cast<std::uint16_t>(
      (((sample_index >> 5U) ^ ((seed >> 4U) & 0x0FULL)) & 0x0FULL) << 4U);
  return static_cast<std::int16_t>(low_nibble | high_nibble);
}

std::optional<std::uint64_t> mock_digital_trigger_shift(
    std::size_t port_index, unsigned bit, std::uint64_t trigger_index,
    TriggerDirection direction, std::uint64_t seed) noexcept {
  const auto level = [&](std::uint64_t index) {
    return ((mock_digital_sample(port_index, index, seed) >> bit) & 1) != 0;
  };
  // Wrapping below zero is fine: the pattern period divides 2^64.
  for (std::uint64_t shift = 0; shift < kDigitalPatternPeriod; ++shift) {
    const bool before = level(trigger_index + shift - 1U);
    const bool after = level(trigger_index + shift);
    if (before != after && (direction == TriggerDirection::Either ||
                            after == (direction == TriggerDirection::Rising))) {
      return shift;
    }
  }
  return std::nullopt;
}

std::optional<MockTriggerShift> mock_find_trigger(
    const TriggerConfig& trigger, const MockTriggerInput& input) noexcept {
  if (trigger.source == TriggerSource::Ext) {
    return std::nullopt;  // Nothing is connected to it.
  }
  if (trigger.source == TriggerSource::Port0 ||
      trigger.source == TriggerSource::Port1) {
    const std::size_t port = trigger.source == TriggerSource::Port0 ? 0U : 1U;
    const auto shift = mock_digital_trigger_shift(
        port, trigger.digital_pin.value_or(0U) % kDigitalPinsPerPort,
        input.trigger_index, trigger.direction, input.seed);
    if (!shift.has_value()) {
      return std::nullopt;
    }
    return MockTriggerShift{.digital_samples = *shift};
  }

  // TriggerSource A..D are the analog channels, in order.
  const auto channel = static_cast<std::size_t>(trigger.source);
  for (const HardwareChannelScale& scale : input.scales) {
    if (analog_channel_index(scale.channel) != channel) {
      continue;
    }
    // The threshold is in volts at the probe tip, read back like a sample.
    const auto full_scale = static_cast<double>(input.adc_count_max);
    const double counts =
        (trigger.threshold_v - scale.offset_volts) / scale.volts_per_count;
    const auto time_s = mock_analog_trigger_shift(
        input.signals[channel],
        (input.clip_injected_mask & (1U << channel)) != 0U, counts / full_scale,
        static_cast<double>(input.adc_count_min) / full_scale, 1.0,
        trigger.direction);
    if (!time_s.has_value()) {
      return std::nullopt;
    }
    return MockTriggerShift{.time_s = *time_s};
  }
  return std::nullopt;
}

}  // namespace ws::systems::hardware::detail
