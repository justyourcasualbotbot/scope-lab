#ifndef SCOPE_LAB_DETAILS_SYSTEMS_HARDWARE_MOCK_MOTION_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_HARDWARE_MOCK_MOTION_H_

#include <systems/hardware/hardware_types.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "details/systems/hardware/mock_trigger.h"

namespace ws::systems::hardware::detail {

// How one MockDriver acquisition differs from the still picture. It depends
// only on the seed and the acquisition number, and nothing here allocates. The
// default value changes nothing. Digital channels have no motion: a triggered
// clock stands still. Only an untriggered picture moves them (see below).
struct MockMotion {
  // Amplitude factor per analog channel, within 1 +/- 0.03.
  std::array<double, kAnalogChannelCount> gain{1.0, 1.0, 1.0, 1.0};
  // Added to the PWM duty cycle, within +/- 0.01.
  std::array<double, kAnalogChannelCount> duty_shift{};
};

[[nodiscard]] MockMotion mock_motion_at(std::uint64_t seed,
                                        std::uint64_t sequence) noexcept;

// Where acquisition `sequence` starts when nothing triggers it: anywhere, as
// on a free-running oscilloscope.
[[nodiscard]] MockTriggerShift mock_free_run(std::uint64_t seed,
                                             std::uint64_t sequence) noexcept;

// Adds a few ADC counts of noise. Samples already at a rail stay there, and no
// other sample reaches one.
void add_mock_noise(std::span<std::int16_t> samples, std::uint64_t seed,
                    std::uint64_t sequence, std::size_t channel,
                    std::int16_t adc_min, std::int16_t adc_max) noexcept;

}  // namespace ws::systems::hardware::detail

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_HARDWARE_MOCK_MOTION_H_
