#ifndef SCOPE_LAB_DETAILS_SYSTEMS_ACQUISITION_DIGITAL_COMPRESSOR_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_ACQUISITION_DIGITAL_COMPRESSOR_H_

#include <systems/acquisition/acquisition_types.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace ws::systems::acquisition::detail {

struct DigitalRleResult {
  std::size_t transitions_written = 0;
  std::size_t total_transitions = 0;
  bool truncated = false;
  std::array<DigitalPortSummary, kDigitalPortCount> port_summaries = {
      DigitalPortSummary{.port = kDigitalPort0},
      DigitalPortSummary{.port = kDigitalPort1},
  };

  [[nodiscard]] bool operator==(const DigitalRleResult&) const = default;
};

struct DigitalEnvelopeResult {
  std::size_t bins_written = 0;
  std::array<DigitalPortSummary, kDigitalPortCount> port_summaries = {
      DigitalPortSummary{.port = kDigitalPort0},
      DigitalPortSummary{.port = kDigitalPort1},
  };

  [[nodiscard]] bool operator==(const DigitalEnvelopeResult&) const = default;
};

// Zero-allocation digital RLE compressor combining PORT0 (D0..D7 in low 8 bits)
// and PORT1 (D8..D15 in low 8 bits shifted << 8 into bits 8..15).
//
// Semantics:
//   - Either port0 or port1 may be empty, but not both; if both are non-empty
//     they must have equal length (else InvalidViewport).
//   - Emits sample 0 as the initial state [t_start_ns, bitmask_0], then emits
//     a DigitalTransition at every sample i > 0 where bitmask_i != prev_bitmask
//     with timestamp_ns = t_start_ns + llround(i * sample_interval_ns).
//   - If out_transitions reaches capacity, stops writing entries, sets
//     truncated = true, and continues computing exact total_transitions and
//     per-port summaries with zero heap allocations.
//   - port_summaries[p].transition_count counts sample steps (i >= 1) where
//     port p's 8-bit value changed; active_pin_mask is the bitwise OR of all
//     pins in port p that toggled at least once.
[[nodiscard]] AcquisitionResult<DigitalRleResult> compress_digital_rle(
    std::span<const std::int16_t> port0, std::span<const std::int16_t> port1,
    std::int64_t t_start_ns, double sample_interval_ns,
    std::span<DigitalTransition> out_transitions);

// Zero-allocation, SIMD-friendly digital (low_mask, high_mask, toggle_mask)
// envelope decimator with fused per-port DigitalPortSummary computation.
//
// Semantics per bin b in [0, effective_bins) covering [start, end):
//   - Partitioning uses the exact same division-free overflow-safe
//     floor(b * N / B) stepping as analog_decimator.
//   - high_mask: bit k is 1 iff pin k was 1 for at least one sample in the bin
//     (bitwise OR across bin, masked to enabled ports).
//   - low_mask:  bit k is 1 iff pin k was 0 for at least one sample in the bin
//     (bitwise ~AND across bin, masked to enabled ports).
//   - toggle_mask = high_mask & low_mask: bit k is 1 iff pin k observed BOTH 0
//     and 1 inside the bin (intra-bin transition / glitch indicator; clean step
//     edges on a bin boundary render without false hatching).
//   - Disabled ports always report 0 across low_mask, high_mask, toggle_mask,
//     and port_summaries.
[[nodiscard]] AcquisitionResult<DigitalEnvelopeResult>
decimate_digital_envelope(std::span<const std::int16_t> port0,
                          std::span<const std::int16_t> port1,
                          std::size_t requested_bins,
                          std::span<DigitalEnvelopeBin> out_bins);

}  // namespace ws::systems::acquisition::detail

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_ACQUISITION_DIGITAL_COMPRESSOR_H_
