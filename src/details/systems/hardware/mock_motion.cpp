#include "details/systems/hardware/mock_motion.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <span>

namespace ws::systems::hardware::detail {
namespace {

constexpr double kTwoPi = 2.0 * std::numbers::pi;
constexpr double kGainDepth = 0.03;
constexpr double kDutyDepth = 0.01;
constexpr double kStretchDepthQ16 = 0.02 * 65536.0;
// Length of one slow cycle in acquisitions. They differ, so that the channels
// do not move in step.
constexpr std::array<std::uint64_t, kAnalogChannelCount> kGainPeriods{97, 131,
                                                                      173, 211};
constexpr std::array<std::uint64_t, kAnalogChannelCount> kDutyPeriods{61, 83,
                                                                      109, 149};
constexpr std::uint64_t kStretchPeriod = 151;

// SplitMix64 finalizer.
[[nodiscard]] constexpr std::uint64_t mix(std::uint64_t value) noexcept {
  value += 0x9E37'79B9'7F4A'7C15ULL;
  value = (value ^ (value >> 30U)) * 0xBF58'476D'1CE4'E5B9ULL;
  value = (value ^ (value >> 27U)) * 0x94D0'49BB'1331'11EBULL;
  return value ^ (value >> 31U);
}

// sin() of a slow cycle whose starting point depends on the seed and `lane`.
[[nodiscard]] double cycle(std::uint64_t seed, std::uint64_t lane,
                           std::uint64_t sequence,
                           std::uint64_t period) noexcept {
  const double start = static_cast<double>(mix(seed + lane) % 1024U) / 1024.0;
  const double turns = start + (static_cast<double>(sequence % period) /
                                static_cast<double>(period));
  return std::sin(kTwoPi * turns);
}

}  // namespace

MockMotion mock_motion_at(std::uint64_t seed, std::uint64_t sequence) noexcept {
  MockMotion out;
  for (std::size_t ch = 0; ch < kAnalogChannelCount; ++ch) {
    out.gain[ch] =
        1.0 + (kGainDepth * cycle(seed, ch, sequence, kGainPeriods[ch]));
    out.duty_shift[ch] = kDutyDepth * cycle(seed, ch + kAnalogChannelCount,
                                            sequence, kDutyPeriods[ch]);
  }
  out.stretch_q16 =
      std::llround(kStretchDepthQ16 * cycle(seed, 2U * kAnalogChannelCount,
                                            sequence, kStretchPeriod));
  return out;
}

void add_mock_noise(std::span<std::int16_t> samples, std::uint64_t seed,
                    std::uint64_t sequence, std::size_t channel,
                    std::int16_t adc_min, std::int16_t adc_max) noexcept {
  // xorshift64; the state must not be zero.
  std::uint64_t state = mix(mix(seed + channel) + sequence) | 1ULL;
  for (std::int16_t& sample : samples) {
    state ^= state << 13U;
    state ^= state >> 7U;
    state ^= state << 17U;
    if (sample <= adc_min || sample >= adc_max) {
      continue;
    }
    // Triangular in [-31, 31] counts, about two 12-bit steps.
    const int noise =
        static_cast<int>(state & 31U) - static_cast<int>((state >> 8U) & 31U);
    sample = static_cast<std::int16_t>(
        std::clamp(sample + noise, adc_min + 1, adc_max - 1));
  }
}

}  // namespace ws::systems::hardware::detail
