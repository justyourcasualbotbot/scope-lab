#ifndef SCOPE_LAB_DETAILS_SYSTEMS_HARDWARE_MOCK_MOTION_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_HARDWARE_MOCK_MOTION_H_

#include <systems/hardware/hardware_types.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace ws::systems::hardware::detail {

// How one MockDriver acquisition differs from the still picture. It depends
// only on the seed and the acquisition number, and nothing here allocates. The
// default value changes nothing.
struct MockMotion {
  // Amplitude factor per analog channel, within 1 +/- 0.03.
  std::array<double, kAnalogChannelCount> gain{1.0, 1.0, 1.0, 1.0};
  // Added to the PWM duty cycle, within +/- 0.01.
  std::array<double, kAnalogChannelCount> duty_shift{};
  // Digital time base stretch around the trigger in 1/65536, within +/- 2 %.
  std::int64_t stretch_q16 = 0;
};

[[nodiscard]] MockMotion mock_motion_at(std::uint64_t seed,
                                        std::uint64_t sequence) noexcept;

// Adds a few ADC counts of noise. Samples already at a rail stay there, and no
// other sample reaches one.
void add_mock_noise(std::span<std::int16_t> samples, std::uint64_t seed,
                    std::uint64_t sequence, std::size_t channel,
                    std::int16_t adc_min, std::int16_t adc_max) noexcept;

// The pattern position shown at sample `index`: the trigger sample keeps its
// own, and pulses around it get slightly wider or narrower.
[[nodiscard]] constexpr std::uint64_t stretched_index(
    std::uint64_t index, std::uint64_t trigger_index,
    std::int64_t stretch_q16) noexcept {
  const auto offset = static_cast<std::int64_t>(index) -
                      static_cast<std::int64_t>(trigger_index);
  // Wraps below zero, which the power-of-two pattern counters do not notice.
  return index + static_cast<std::uint64_t>((offset * stretch_q16) >> 16);
}

}  // namespace ws::systems::hardware::detail

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_HARDWARE_MOCK_MOTION_H_
