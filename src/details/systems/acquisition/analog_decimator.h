#ifndef SCOPE_LAB_DETAILS_SYSTEMS_ACQUISITION_ANALOG_DECIMATOR_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_ACQUISITION_ANALOG_DECIMATOR_H_

#include <systems/acquisition/acquisition_types.h>

#include <cstddef>
#include <cstdint>
#include <span>

namespace ws::systems::acquisition::detail {

struct AnalogDecimationResult {
  std::size_t bins_written = 0;
  AnalogStats stats;

  [[nodiscard]] bool operator==(const AnalogDecimationResult&) const = default;
};

// Single-pass, zero-allocation SIMD-friendly int16_t min/max analog decimator
// with fused global AnalogStats (min_v, max_v, mean_v, clipped).
//
// Partitioning invariant:
//   effective_bins = std::min(requested_bins, samples.size()).
//   Bin b in [0, effective_bins) covers [floor(b * N / B), floor((b + 1) * N /
//   B)) via division-free overflow-safe quotient/remainder stepping, visiting
//   every sample in exactly one bin so 1-sample narrow glitches are never
//   dropped.
//
// Errors:
//   - AcquisitionErrorCode::InvalidViewport if samples is empty, requested_bins
//     == 0, or out_bins.size() < effective_bins.
//   - AcquisitionErrorCode::InvalidChannel if scale.channel >= 4 or scale
//     coefficients are non-finite.
[[nodiscard]] AcquisitionResult<AnalogDecimationResult>
decimate_analog_minmax_with_stats(std::span<const std::int16_t> samples,
                                  const ChannelScale& scale,
                                  std::size_t requested_bins,
                                  std::span<AnalogEnvelopeBin> out_bins);

// Zero-float-per-bin overload writing raw ADC min/max counts into separate
// caller-supplied int16_t spans (for binary WS preview frames) while still
// computing fused global AnalogStats in the same single pass.
[[nodiscard]] AcquisitionResult<AnalogDecimationResult>
decimate_analog_raw_minmax_with_stats(std::span<const std::int16_t> samples,
                                      const ChannelScale& scale,
                                      std::size_t requested_bins,
                                      std::span<std::int16_t> out_min_raw,
                                      std::span<std::int16_t> out_max_raw);

// Single-pass, zero-allocation global AnalogStats (min_v, max_v, mean_v,
// clipped) without producing envelope bins.
[[nodiscard]] AcquisitionResult<AnalogStats> compute_analog_stats(
    std::span<const std::int16_t> samples, const ChannelScale& scale);

}  // namespace ws::systems::acquisition::detail

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_ACQUISITION_ANALOG_DECIMATOR_H_
