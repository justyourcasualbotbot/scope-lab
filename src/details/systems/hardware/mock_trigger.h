#ifndef SCOPE_LAB_DETAILS_SYSTEMS_HARDWARE_MOCK_TRIGGER_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_HARDWARE_MOCK_TRIGGER_H_

#include <systems/hardware/hardware_types.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

// The signals of the simulated oscilloscope, and where its trigger fires on
// them. Everything is worked out from the signal itself; nothing allocates.
namespace ws::systems::hardware::detail {

enum class MockSignalKind : std::uint8_t {
  Sine,
  Square,
  Pwm,
  ClippedRail,
};

struct MockChannelSignal {
  MockSignalKind kind = MockSignalKind::Sine;
  double frequency_hz = 10'000.0;
  double amplitude_ratio = 0.6;  // Fraction of full-scale ADC range.
  double duty_cycle = 0.5;       // Used by Square / Pwm in (0.0, 1.0).
  double dc_offset_ratio = 0.0;  // Fraction of full-scale ADC range.
  double phase_rad = 0.0;

  [[nodiscard]] bool operator==(const MockChannelSignal&) const = default;
};

// How far a capture is moved along its signals so that the trigger sample shows
// the trigger. Zero is the picture at phase zero.
struct MockTriggerShift {
  double time_s = 0.0;                // Added to every analog sample time.
  std::uint64_t digital_samples = 0;  // Added to every digital sample index.
};

// Signal value as a fraction of full scale, before the ADC limits it.
// `clip_injected` replaces the signal with a rail-to-rail square wave.
[[nodiscard]] double mock_signal_at(const MockChannelSignal& signal,
                                    double t_sec, bool clip_injected) noexcept;

// Time shift that puts a crossing of `level` at t = 0, taking the first one
// after phase zero. `level` and the ADC limits `low`/`high` are fractions of
// full scale. Empty when the signal never crosses the level.
[[nodiscard]] std::optional<double> mock_analog_trigger_shift(
    const MockChannelSignal& signal, bool clip_injected, double level,
    double low, double high, TriggerDirection direction) noexcept;

[[nodiscard]] std::int16_t mock_digital_sample(std::size_t port_index,
                                               std::uint64_t sample_index,
                                               std::uint64_t seed) noexcept;

// Sample shift that puts an edge of `bit` between samples trigger_index - 1 and
// trigger_index.
[[nodiscard]] std::optional<std::uint64_t> mock_digital_trigger_shift(
    std::size_t port_index, unsigned bit, std::uint64_t trigger_index,
    TriggerDirection direction, std::uint64_t seed) noexcept;

// What one acquisition offers the trigger. The signals already include the
// motion of that acquisition.
struct MockTriggerInput {
  std::array<MockChannelSignal, kAnalogChannelCount> signals{};
  std::span<const HardwareChannelScale> scales;  // Enabled channels only.
  std::uint8_t clip_injected_mask = 0;
  std::int16_t adc_count_min = 0;
  std::int16_t adc_count_max = 0;
  std::uint64_t trigger_index = 0;
  std::uint64_t seed = 0;
};

// Where `trigger` fires, or empty when nothing there ever matches it.
[[nodiscard]] std::optional<MockTriggerShift> mock_find_trigger(
    const TriggerConfig& trigger, const MockTriggerInput& input) noexcept;

}  // namespace ws::systems::hardware::detail

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_HARDWARE_MOCK_TRIGGER_H_
