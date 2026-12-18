#include "details/systems/acquisition/digital_compressor.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <string>

namespace ws::systems::acquisition::detail {

namespace {

constexpr std::uint16_t kLowByteMask = 0x00FFU;
// Block size for SIMD fast-skip in RLE and overflow-safe uint16_t transition
// chunk accumulation in envelope decimation (32768 <= UINT16_MAX).
constexpr std::size_t kRleBlockSamples = 32U;
constexpr std::size_t kEnvelopeChunkSamples = 32768U;

[[nodiscard]] AcquisitionError make_compressor_error(AcquisitionErrorCode code,
                                                     const char* message) {
  return ws::make_error(code, std::string(message), std::string("acquisition"));
}

[[nodiscard]] AcquisitionResult<std::size_t> validate_ports(
    std::span<const std::int16_t> port0, std::span<const std::int16_t> port1) {
  if (port0.empty() && port1.empty()) {
    return std::unexpected(make_compressor_error(
        AcquisitionErrorCode::InvalidViewport,
        "at least one digital port span must be non-empty"));
  }
  if (!port0.empty() && !port1.empty() && port0.size() != port1.size()) {
    return std::unexpected(
        make_compressor_error(AcquisitionErrorCode::InvalidViewport,
                              "port0 and port1 spans must have equal length"));
  }
  return !port0.empty() ? port0.size() : port1.size();
}

[[nodiscard]] std::uint8_t low_byte(std::int16_t sample) noexcept {
  return static_cast<std::uint8_t>(static_cast<std::uint16_t>(sample) &
                                   kLowByteMask);
}

[[nodiscard]] std::int64_t sample_timestamp_ns(std::int64_t t_start_ns,
                                               double sample_interval_ns,
                                               std::size_t index) noexcept {
  const double delta = static_cast<double>(index) * sample_interval_ns;
  return t_start_ns + static_cast<std::int64_t>(std::llround(delta));
}

// Fast SIMD-vectorizable tail counter for a single port when RLE output is
// already full (truncated) and we only need exact transition counts + active
// pin mask.
void count_single_port_tail(const std::int16_t* data, std::size_t start,
                            std::size_t n, std::size_t& total_transitions,
                            std::uint64_t& port_transitions,
                            std::uint8_t& port_active) noexcept {
  std::uint16_t or_diff = 0U;
  std::size_t idx = start;
  while (idx < n) {
    const std::size_t chunk_end = std::min(n, idx + kEnvelopeChunkSamples);
    std::uint16_t chunk_count = 0U;
    std::uint16_t chunk_or_diff = 0U;
    for (std::size_t i = idx; i < chunk_end; ++i) {
      const auto diff = static_cast<std::uint16_t>(
          (static_cast<std::uint16_t>(data[i]) ^
           static_cast<std::uint16_t>(data[i - 1U])) &
          kLowByteMask);
      chunk_or_diff = static_cast<std::uint16_t>(chunk_or_diff | diff);
      chunk_count = static_cast<std::uint16_t>(
          chunk_count + static_cast<std::uint16_t>(diff != 0U));
    }
    or_diff = static_cast<std::uint16_t>(or_diff | chunk_or_diff);
    port_transitions += chunk_count;
    total_transitions += chunk_count;
    idx = chunk_end;
  }
  port_active =
      static_cast<std::uint8_t>(port_active | (or_diff & kLowByteMask));
}

// Fast SIMD-vectorizable tail counter for dual ports when RLE output is full.
void count_dual_port_tail(const std::int16_t* p0, const std::int16_t* p1,
                          std::size_t start, std::size_t n,
                          std::size_t& total_transitions,
                          std::uint64_t& p0_transitions,
                          std::uint8_t& p0_active,
                          std::uint64_t& p1_transitions,
                          std::uint8_t& p1_active) noexcept {
  std::uint16_t or_d0 = 0U;
  std::uint16_t or_d1 = 0U;
  std::size_t idx = start;
  while (idx < n) {
    const std::size_t chunk_end = std::min(n, idx + kEnvelopeChunkSamples);
    std::uint16_t c_tot = 0U;
    std::uint16_t c_p0 = 0U;
    std::uint16_t c_p1 = 0U;
    std::uint16_t c_or0 = 0U;
    std::uint16_t c_or1 = 0U;
    for (std::size_t i = idx; i < chunk_end; ++i) {
      const auto d0 =
          static_cast<std::uint16_t>((static_cast<std::uint16_t>(p0[i]) ^
                                      static_cast<std::uint16_t>(p0[i - 1U])) &
                                     kLowByteMask);
      const auto d1 =
          static_cast<std::uint16_t>((static_cast<std::uint16_t>(p1[i]) ^
                                      static_cast<std::uint16_t>(p1[i - 1U])) &
                                     kLowByteMask);
      c_or0 = static_cast<std::uint16_t>(c_or0 | d0);
      c_or1 = static_cast<std::uint16_t>(c_or1 | d1);
      c_p0 = static_cast<std::uint16_t>(c_p0 +
                                        static_cast<std::uint16_t>(d0 != 0U));
      c_p1 = static_cast<std::uint16_t>(c_p1 +
                                        static_cast<std::uint16_t>(d1 != 0U));
      c_tot = static_cast<std::uint16_t>(
          c_tot + static_cast<std::uint16_t>((d0 | d1) != 0U));
    }
    or_d0 = static_cast<std::uint16_t>(or_d0 | c_or0);
    or_d1 = static_cast<std::uint16_t>(or_d1 | c_or1);
    p0_transitions += c_p0;
    p1_transitions += c_p1;
    total_transitions += c_tot;
    idx = chunk_end;
  }
  p0_active = static_cast<std::uint8_t>(p0_active | (or_d0 & kLowByteMask));
  p1_active = static_cast<std::uint8_t>(p1_active | (or_d1 & kLowByteMask));
}

[[nodiscard]] DigitalRleResult compress_single_port_rle(
    std::span<const std::int16_t> port, std::uint8_t port_index,
    std::uint8_t bit_shift, std::int64_t t_start_ns, double sample_interval_ns,
    std::span<DigitalTransition> out_transitions) noexcept {
  DigitalRleResult result;
  const std::size_t n = port.size();
  const std::int16_t* data = port.data();
  const std::size_t out_cap = out_transitions.size();

  std::uint8_t prev = low_byte(data[0]);
  result.total_transitions = 1U;
  if (out_cap > 0U) {
    out_transitions[0] = DigitalTransition{
        .timestamp_ns = t_start_ns,
        .bitmask = static_cast<std::uint16_t>(static_cast<std::uint16_t>(prev)
                                              << bit_shift),
    };
    result.transitions_written = 1U;
  } else {
    result.truncated = true;
  }

  std::uint64_t port_transitions = 0U;
  std::uint8_t port_active = 0U;

  std::size_t i = 1U;
  while (i < n) {
    if (result.truncated) {
      count_single_port_tail(data, i, n, result.total_transitions,
                             port_transitions, port_active);
      break;
    }

    // SIMD-friendly 32-sample block fast-skip over constant runs.
    if (i + kRleBlockSamples <= n) {
      const auto prev_u16 = static_cast<std::uint16_t>(prev);
      std::uint16_t any_diff = 0U;
      for (std::size_t k = 0; k < kRleBlockSamples; ++k) {
        const auto cur = static_cast<std::uint16_t>(
            static_cast<std::uint16_t>(data[i + k]) & kLowByteMask);
        any_diff = static_cast<std::uint16_t>(any_diff | (cur ^ prev_u16));
      }
      if (any_diff == 0U) {
        i += kRleBlockSamples;
        continue;
      }
    }

    const std::size_t step_end = std::min(n, i + kRleBlockSamples);
    for (; i < step_end; ++i) {
      const std::uint8_t cur = low_byte(data[i]);
      const auto diff = static_cast<std::uint8_t>(cur ^ prev);
      if (diff != 0U) {
        prev = cur;
        ++port_transitions;
        port_active = static_cast<std::uint8_t>(port_active | diff);
        ++result.total_transitions;
        if (result.transitions_written < out_cap) {
          out_transitions[result.transitions_written] = DigitalTransition{
              .timestamp_ns =
                  sample_timestamp_ns(t_start_ns, sample_interval_ns, i),
              .bitmask = static_cast<std::uint16_t>(
                  static_cast<std::uint16_t>(cur) << bit_shift),
          };
          ++result.transitions_written;
        } else {
          result.truncated = true;
          ++i;
          break;
        }
      }
    }
  }

  result.port_summaries[port_index] = DigitalPortSummary{
      .port = port_index,
      .transition_count = port_transitions,
      .active_pin_mask = port_active,
  };
  return result;
}

[[nodiscard]] DigitalRleResult compress_dual_port_rle(
    std::span<const std::int16_t> port0, std::span<const std::int16_t> port1,
    std::int64_t t_start_ns, double sample_interval_ns,
    std::span<DigitalTransition> out_transitions) noexcept {
  DigitalRleResult result;
  const std::size_t n = port0.size();
  const std::int16_t* p0 = port0.data();
  const std::int16_t* p1 = port1.data();
  const std::size_t out_cap = out_transitions.size();

  std::uint8_t prev0 = low_byte(p0[0]);
  std::uint8_t prev1 = low_byte(p1[0]);
  result.total_transitions = 1U;
  if (out_cap > 0U) {
    out_transitions[0] = DigitalTransition{
        .timestamp_ns = t_start_ns,
        .bitmask = static_cast<std::uint16_t>(
            static_cast<std::uint16_t>(prev0) |
            static_cast<std::uint16_t>(static_cast<std::uint16_t>(prev1)
                                       << 8U)),
    };
    result.transitions_written = 1U;
  } else {
    result.truncated = true;
  }

  std::uint64_t p0_transitions = 0U;
  std::uint8_t p0_active = 0U;
  std::uint64_t p1_transitions = 0U;
  std::uint8_t p1_active = 0U;

  std::size_t i = 1U;
  while (i < n) {
    if (result.truncated) {
      count_dual_port_tail(p0, p1, i, n, result.total_transitions,
                           p0_transitions, p0_active, p1_transitions,
                           p1_active);
      break;
    }

    if (i + kRleBlockSamples <= n) {
      const auto prev0_u16 = static_cast<std::uint16_t>(prev0);
      const auto prev1_u16 = static_cast<std::uint16_t>(prev1);
      std::uint16_t any_diff = 0U;
      for (std::size_t k = 0; k < kRleBlockSamples; ++k) {
        const auto c0 = static_cast<std::uint16_t>(
            static_cast<std::uint16_t>(p0[i + k]) & kLowByteMask);
        const auto c1 = static_cast<std::uint16_t>(
            static_cast<std::uint16_t>(p1[i + k]) & kLowByteMask);
        any_diff = static_cast<std::uint16_t>(any_diff | (c0 ^ prev0_u16) |
                                              (c1 ^ prev1_u16));
      }
      if (any_diff == 0U) {
        i += kRleBlockSamples;
        continue;
      }
    }

    const std::size_t step_end = std::min(n, i + kRleBlockSamples);
    for (; i < step_end; ++i) {
      const std::uint8_t c0 = low_byte(p0[i]);
      const std::uint8_t c1 = low_byte(p1[i]);
      const auto d0 = static_cast<std::uint8_t>(c0 ^ prev0);
      const auto d1 = static_cast<std::uint8_t>(c1 ^ prev1);
      if ((d0 | d1) != 0U) {
        prev0 = c0;
        prev1 = c1;
        p0_transitions += static_cast<std::uint64_t>(d0 != 0U);
        p0_active = static_cast<std::uint8_t>(p0_active | d0);
        p1_transitions += static_cast<std::uint64_t>(d1 != 0U);
        p1_active = static_cast<std::uint8_t>(p1_active | d1);
        ++result.total_transitions;
        if (result.transitions_written < out_cap) {
          out_transitions[result.transitions_written] = DigitalTransition{
              .timestamp_ns =
                  sample_timestamp_ns(t_start_ns, sample_interval_ns, i),
              .bitmask = static_cast<std::uint16_t>(
                  static_cast<std::uint16_t>(c0) |
                  static_cast<std::uint16_t>(static_cast<std::uint16_t>(c1)
                                             << 8U)),
          };
          ++result.transitions_written;
        } else {
          result.truncated = true;
          ++i;
          break;
        }
      }
    }
  }

  result.port_summaries[kDigitalPort0] = DigitalPortSummary{
      .port = kDigitalPort0,
      .transition_count = p0_transitions,
      .active_pin_mask = p0_active,
  };
  result.port_summaries[kDigitalPort1] = DigitalPortSummary{
      .port = kDigitalPort1,
      .transition_count = p1_transitions,
      .active_pin_mask = p1_active,
  };
  return result;
}

struct PortBinStats {
  std::uint8_t low_mask = 0;
  std::uint8_t high_mask = 0;
  std::uint8_t toggle_mask = 0;
  std::uint8_t boundary_diff = 0;
  std::uint64_t transitions = 0;
};

// Single-pass branch-free SIMD kernel for one digital port bin [begin, end).
// Computes OR (high_mask), ~AND (low_mask), intra-bin toggle_mask, and exact
// sample-to-sample transition count in one contiguous read pass.
[[nodiscard]] PortBinStats scan_port_bin(const std::int16_t* data,
                                         std::size_t begin,
                                         std::size_t end) noexcept {
  const auto first_u16 = static_cast<std::uint16_t>(data[begin]);
  std::uint16_t or_acc = first_u16;
  std::uint16_t and_acc = first_u16;
  std::uint64_t transitions = 0U;
  std::uint8_t boundary_diff = 0U;

  if (begin > 0U) {
    boundary_diff = static_cast<std::uint8_t>(
        (first_u16 ^ static_cast<std::uint16_t>(data[begin - 1U])) &
        kLowByteMask);
    transitions += static_cast<std::uint64_t>(boundary_diff != 0U);
  }

  std::size_t idx = begin + 1U;
  while (idx < end) {
    const std::size_t chunk_end = std::min(end, idx + kEnvelopeChunkSamples);
    std::uint16_t c_or = or_acc;
    std::uint16_t c_and = and_acc;
    std::uint16_t c_trans = 0U;

    for (std::size_t i = idx; i < chunk_end; ++i) {
      const auto cur = static_cast<std::uint16_t>(data[i]);
      const auto prev = static_cast<std::uint16_t>(data[i - 1U]);
      c_or = static_cast<std::uint16_t>(c_or | cur);
      c_and = static_cast<std::uint16_t>(c_and & cur);
      const auto diff = static_cast<std::uint16_t>((cur ^ prev) & kLowByteMask);
      c_trans = static_cast<std::uint16_t>(
          c_trans + static_cast<std::uint16_t>(diff != 0U));
    }

    or_acc = c_or;
    and_acc = c_and;
    transitions += c_trans;
    idx = chunk_end;
  }

  const auto high_b = static_cast<std::uint8_t>(or_acc & kLowByteMask);
  const auto low_b = static_cast<std::uint8_t>(
      static_cast<std::uint16_t>(~and_acc) & kLowByteMask);
  const auto toggle_b = static_cast<std::uint8_t>(high_b & low_b);

  return PortBinStats{
      .low_mask = low_b,
      .high_mask = high_b,
      .toggle_mask = toggle_b,
      .boundary_diff = boundary_diff,
      .transitions = transitions,
  };
}

}  // namespace

AcquisitionResult<DigitalRleResult> compress_digital_rle(
    std::span<const std::int16_t> port0, std::span<const std::int16_t> port1,
    std::int64_t t_start_ns, double sample_interval_ns,
    std::span<DigitalTransition> out_transitions) {
  if (const auto n_res = validate_ports(port0, port1); !n_res) {
    return std::unexpected(n_res.error());
  }
  if (!std::isfinite(sample_interval_ns) || sample_interval_ns <= 0.0) {
    return std::unexpected(
        make_compressor_error(AcquisitionErrorCode::InvalidViewport,
                              "sample_interval_ns must be finite and > 0"));
  }

  if (!port0.empty() && !port1.empty()) {
    return compress_dual_port_rle(port0, port1, t_start_ns, sample_interval_ns,
                                  out_transitions);
  }
  if (!port0.empty()) {
    return compress_single_port_rle(port0, kDigitalPort0, 0U, t_start_ns,
                                    sample_interval_ns, out_transitions);
  }
  return compress_single_port_rle(port1, kDigitalPort1, 8U, t_start_ns,
                                  sample_interval_ns, out_transitions);
}

AcquisitionResult<DigitalEnvelopeResult> decimate_digital_envelope(
    std::span<const std::int16_t> port0, std::span<const std::int16_t> port1,
    std::size_t requested_bins, std::span<DigitalEnvelopeBin> out_bins) {
  const auto n_res = validate_ports(port0, port1);
  if (!n_res) {
    return std::unexpected(n_res.error());
  }
  if (requested_bins == 0U) {
    return std::unexpected(make_compressor_error(
        AcquisitionErrorCode::InvalidViewport, "requested_bins must be > 0"));
  }

  const std::size_t n = *n_res;
  const std::size_t effective_bins = std::min(requested_bins, n);
  if (out_bins.size() < effective_bins) {
    return std::unexpected(
        make_compressor_error(AcquisitionErrorCode::InvalidViewport,
                              "out_bins smaller than effective bin count"));
  }

  const bool has_p0 = !port0.empty();
  const bool has_p1 = !port1.empty();
  const std::int16_t* p0 = port0.data();
  const std::int16_t* p1 = port1.data();

  const std::size_t base_len = n / effective_bins;
  const std::size_t rem_step = n % effective_bins;

  std::size_t pos = 0U;
  std::size_t rem = 0U;

  std::uint64_t p0_transitions = 0U;
  std::uint8_t p0_active = 0U;
  std::uint64_t p1_transitions = 0U;
  std::uint8_t p1_active = 0U;

  for (std::size_t b = 0; b < effective_bins; ++b) {
    std::size_t bin_len = base_len;
    const std::size_t gap = effective_bins - rem;
    if (rem_step >= gap) {
      rem = rem_step - gap;
      ++bin_len;
    } else {
      rem += rem_step;
    }

    const std::size_t end = pos + bin_len;

    std::uint16_t low_mask = 0U;
    std::uint16_t high_mask = 0U;
    std::uint16_t toggle_mask = 0U;

    if (has_p0) {
      const PortBinStats s0 = scan_port_bin(p0, pos, end);
      low_mask = static_cast<std::uint16_t>(low_mask | s0.low_mask);
      high_mask = static_cast<std::uint16_t>(high_mask | s0.high_mask);
      toggle_mask = static_cast<std::uint16_t>(toggle_mask | s0.toggle_mask);
      p0_transitions += s0.transitions;
      p0_active = static_cast<std::uint8_t>(p0_active | s0.toggle_mask |
                                            s0.boundary_diff);
    }

    if (has_p1) {
      const PortBinStats s1 = scan_port_bin(p1, pos, end);
      low_mask = static_cast<std::uint16_t>(
          low_mask | static_cast<std::uint16_t>(
                         static_cast<std::uint16_t>(s1.low_mask) << 8U));
      high_mask = static_cast<std::uint16_t>(
          high_mask | static_cast<std::uint16_t>(
                          static_cast<std::uint16_t>(s1.high_mask) << 8U));
      toggle_mask = static_cast<std::uint16_t>(
          toggle_mask | static_cast<std::uint16_t>(
                            static_cast<std::uint16_t>(s1.toggle_mask) << 8U));
      p1_transitions += s1.transitions;
      p1_active = static_cast<std::uint8_t>(p1_active | s1.toggle_mask |
                                            s1.boundary_diff);
    }

    out_bins[b] = DigitalEnvelopeBin{
        .low_mask = low_mask,
        .high_mask = high_mask,
        .toggle_mask = toggle_mask,
    };
    pos = end;
  }

  DigitalEnvelopeResult result;
  result.bins_written = effective_bins;
  result.port_summaries[kDigitalPort0] = DigitalPortSummary{
      .port = kDigitalPort0,
      .transition_count = p0_transitions,
      .active_pin_mask = p0_active,
  };
  result.port_summaries[kDigitalPort1] = DigitalPortSummary{
      .port = kDigitalPort1,
      .transition_count = p1_transitions,
      .active_pin_mask = p1_active,
  };
  return result;
}

}  // namespace ws::systems::acquisition::detail
