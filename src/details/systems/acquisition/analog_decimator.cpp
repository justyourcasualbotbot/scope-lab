#include "details/systems/acquisition/analog_decimator.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <string>
#include <utility>

namespace ws::systems::acquisition::detail {

namespace {

// Max samples summed into a single int32_t accumulator without signed overflow:
// 32768 * 32768 = 1,073,741,824 <= INT32_MAX (2,147,483,647).
constexpr std::size_t kSumChunkSamples = 32768U;

struct RawRangeStats {
  std::int16_t min_raw = 0;
  std::int16_t max_raw = 0;
  std::int64_t sum_raw = 0;
};

[[nodiscard]] AcquisitionError make_decimator_error(AcquisitionErrorCode code,
                                                    const char* message) {
  return ws::make_error(code, std::string(message), std::string("acquisition"));
}

[[nodiscard]] AcquisitionResult<void> validate_scale(
    const ChannelScale& scale) {
  if (scale.channel >= kAnalogChannelCount) {
    return std::unexpected(
        make_decimator_error(AcquisitionErrorCode::InvalidChannel,
                             "analog channel must be in 0..3"));
  }
  if (!std::isfinite(scale.volts_per_count) ||
      !std::isfinite(scale.offset_volts)) {
    return std::unexpected(
        make_decimator_error(AcquisitionErrorCode::InvalidChannel,
                             "ChannelScale coefficients must be finite"));
  }
  return {};
}

[[nodiscard]] std::pair<double, double> ordered_volts(
    std::int16_t min_raw, std::int16_t max_raw,
    const ChannelScale& scale) noexcept {
  const double v0 = scale.raw_to_volts(min_raw);
  const double v1 = scale.raw_to_volts(max_raw);
  return (v0 <= v1) ? std::pair<double, double>{v0, v1}
                    : std::pair<double, double>{v1, v0};
}

// Tight branch-free integer kernel over non-empty [begin, end).
// Accumulates int16_t min/max (pminsw/pmaxsw) and chunked int32_t sums
// (pmaddwd/paddd) for clean SIMD auto-vectorization under -O3.
[[nodiscard]] RawRangeStats scan_analog_range(const std::int16_t* data,
                                              std::size_t begin,
                                              std::size_t end) noexcept {
  std::int16_t range_min = data[begin];
  std::int16_t range_max = range_min;
  std::int64_t range_sum = 0;

  std::size_t idx = begin;
  while (idx < end) {
    const std::size_t remaining = end - idx;
    const std::size_t chunk_len = std::min(remaining, kSumChunkSamples);
    const std::int16_t* chunk_ptr = data + idx;

    std::int16_t c_min = range_min;
    std::int16_t c_max = range_max;
    std::int32_t c_sum = 0;

    for (std::size_t i = 0; i < chunk_len; ++i) {
      const std::int16_t sample = chunk_ptr[i];
      c_min = (sample < c_min) ? sample : c_min;
      c_max = (sample > c_max) ? sample : c_max;
      c_sum += static_cast<std::int32_t>(sample);
    }

    range_min = c_min;
    range_max = c_max;
    range_sum += static_cast<std::int64_t>(c_sum);
    idx += chunk_len;
  }

  return RawRangeStats{
      .min_raw = range_min,
      .max_raw = range_max,
      .sum_raw = range_sum,
  };
}

[[nodiscard]] AnalogStats finalize_stats(const RawRangeStats& raw_stats,
                                         std::size_t sample_count,
                                         const ChannelScale& scale) noexcept {
  const auto [min_v, max_v] =
      ordered_volts(raw_stats.min_raw, raw_stats.max_raw, scale);
  const double mean_counts = static_cast<double>(raw_stats.sum_raw) /
                             static_cast<double>(sample_count);
  const double mean_v =
      (mean_counts * scale.volts_per_count) + scale.offset_volts;
  const bool clipped = scale.is_clipped(raw_stats.min_raw) ||
                       scale.is_clipped(raw_stats.max_raw);

  return AnalogStats{
      .channel = scale.channel,
      .min_v = min_v,
      .max_v = max_v,
      .mean_v = mean_v,
      .clipped = clipped,
  };
}

template <typename BinWriter>
[[nodiscard]] AnalogDecimationResult decimate_analog_impl(
    std::span<const std::int16_t> samples, const ChannelScale& scale,
    std::size_t effective_bins, BinWriter&& write_bin) noexcept {
  const std::size_t n = samples.size();
  const std::int16_t* data = samples.data();

  // Exact floor(b * n / effective_bins) partitioning with zero divisions in the
  // bin loop and guaranteed overflow safety.
  const std::size_t base_len = n / effective_bins;
  const std::size_t rem_step = n % effective_bins;

  std::size_t pos = 0;
  std::size_t rem = 0;

  std::int16_t global_min = data[0];
  std::int16_t global_max = global_min;
  std::int64_t global_sum = 0;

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
    const RawRangeStats bin = scan_analog_range(data, pos, end);
    pos = end;

    global_min = (bin.min_raw < global_min) ? bin.min_raw : global_min;
    global_max = (bin.max_raw > global_max) ? bin.max_raw : global_max;
    global_sum += bin.sum_raw;

    write_bin(b, bin.min_raw, bin.max_raw);
  }

  return AnalogDecimationResult{
      .bins_written = effective_bins,
      .stats = finalize_stats(
          RawRangeStats{
              .min_raw = global_min,
              .max_raw = global_max,
              .sum_raw = global_sum,
          },
          n, scale),
  };
}

}  // namespace

AcquisitionResult<AnalogDecimationResult> decimate_analog_minmax_with_stats(
    std::span<const std::int16_t> samples, const ChannelScale& scale,
    std::size_t requested_bins, std::span<AnalogEnvelopeBin> out_bins) {
  if (const auto scale_ok = validate_scale(scale); !scale_ok) {
    return std::unexpected(scale_ok.error());
  }
  if (samples.empty() || requested_bins == 0U) {
    return std::unexpected(
        make_decimator_error(AcquisitionErrorCode::InvalidViewport,
                             "samples and requested_bins must be non-zero"));
  }
  const std::size_t effective_bins = std::min(requested_bins, samples.size());
  if (out_bins.size() < effective_bins) {
    return std::unexpected(
        make_decimator_error(AcquisitionErrorCode::InvalidViewport,
                             "out_bins smaller than effective bin count"));
  }

  return decimate_analog_impl(
      samples, scale, effective_bins,
      [&out_bins, &scale](std::size_t bin_idx, std::int16_t min_raw,
                          std::int16_t max_raw) noexcept {
        const auto [min_v, max_v] = ordered_volts(min_raw, max_raw, scale);
        out_bins[bin_idx] = AnalogEnvelopeBin{
            .min_raw = min_raw,
            .max_raw = max_raw,
            .min_v = min_v,
            .max_v = max_v,
        };
      });
}

AcquisitionResult<AnalogDecimationResult> decimate_analog_raw_minmax_with_stats(
    std::span<const std::int16_t> samples, const ChannelScale& scale,
    std::size_t requested_bins, std::span<std::int16_t> out_min_raw,
    std::span<std::int16_t> out_max_raw) {
  if (const auto scale_ok = validate_scale(scale); !scale_ok) {
    return std::unexpected(scale_ok.error());
  }
  if (samples.empty() || requested_bins == 0U) {
    return std::unexpected(
        make_decimator_error(AcquisitionErrorCode::InvalidViewport,
                             "samples and requested_bins must be non-zero"));
  }
  const std::size_t effective_bins = std::min(requested_bins, samples.size());
  if (out_min_raw.size() < effective_bins ||
      out_max_raw.size() < effective_bins) {
    return std::unexpected(
        make_decimator_error(AcquisitionErrorCode::InvalidViewport,
                             "output spans smaller than effective bin count"));
  }

  return decimate_analog_impl(
      samples, scale, effective_bins,
      [&out_min_raw, &out_max_raw](std::size_t bin_idx, std::int16_t min_raw,
                                   std::int16_t max_raw) noexcept {
        out_min_raw[bin_idx] = min_raw;
        out_max_raw[bin_idx] = max_raw;
      });
}

AcquisitionResult<AnalogStats> compute_analog_stats(
    std::span<const std::int16_t> samples, const ChannelScale& scale) {
  if (const auto scale_ok = validate_scale(scale); !scale_ok) {
    return std::unexpected(scale_ok.error());
  }
  if (samples.empty()) {
    return std::unexpected(make_decimator_error(
        AcquisitionErrorCode::InvalidViewport, "samples must be non-empty"));
  }

  const RawRangeStats raw =
      scan_analog_range(samples.data(), 0U, samples.size());
  return finalize_stats(raw, samples.size(), scale);
}

}  // namespace ws::systems::acquisition::detail
