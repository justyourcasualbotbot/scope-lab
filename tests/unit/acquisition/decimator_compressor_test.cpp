#include <user_types.h>

#include <algorithm>
#include <array>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <new>
#include <span>
#include <utility>
#include <vector>

#include "details/systems/acquisition/analog_decimator.h"
#include "details/systems/acquisition/digital_compressor.h"
#include "details/systems/acquisition/slab_pool.h"

#ifdef __has_feature
#define SCOPED_TEST_HAS_ASAN __has_feature(address_sanitizer)
#define SCOPED_TEST_HAS_TSAN __has_feature(thread_sanitizer)
#else
#define SCOPED_TEST_HAS_ASAN 0
#define SCOPED_TEST_HAS_TSAN 0
#endif

#if defined(__SANITIZE_ADDRESS__) || SCOPED_TEST_HAS_ASAN || \
    defined(__SANITIZE_THREAD__) || SCOPED_TEST_HAS_TSAN
#define SCOPED_TEST_ALLOC_COUNTER 0
#else
#define SCOPED_TEST_ALLOC_COUNTER 1
#endif

#if SCOPED_TEST_ALLOC_COUNTER
namespace {

// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
thread_local bool g_track_allocs = false;
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
thread_local std::size_t g_alloc_count = 0;

void record_alloc() noexcept {
  if (g_track_allocs) {
    ++g_alloc_count;
  }
}

void* checked_malloc(std::size_t size) {
  record_alloc();
  const std::size_t alloc_size = (size == 0U) ? 1U : size;
  // NOLINTNEXTLINE(cppcoreguidelines-no-malloc)
  void* ptr = std::malloc(alloc_size);
  if (ptr == nullptr) {
    throw std::bad_alloc();
  }
  return ptr;
}

void* checked_aligned_alloc(std::size_t size, std::size_t alignment) {
  record_alloc();
  const std::size_t align = std::max(alignment, alignof(void*));
  const std::size_t alloc_size = (size == 0U) ? align : size;
  const std::size_t rounded = ((alloc_size + align - 1U) / align) * align;
  void* ptr = nullptr;
  if (::posix_memalign(&ptr, align, rounded) != 0 || ptr == nullptr) {
    throw std::bad_alloc();
  }
  return ptr;
}

}  // namespace

void* operator new(std::size_t size) { return checked_malloc(size); }

void* operator new[](std::size_t size) { return checked_malloc(size); }

void* operator new(std::size_t size, std::align_val_t alignment) {
  return checked_aligned_alloc(size, static_cast<std::size_t>(alignment));
}

void* operator new[](std::size_t size, std::align_val_t alignment) {
  return checked_aligned_alloc(size, static_cast<std::size_t>(alignment));
}

void* operator new(std::size_t size, std::align_val_t alignment,
                   const std::nothrow_t& /*tag*/) noexcept {
  try {
    return checked_aligned_alloc(size, static_cast<std::size_t>(alignment));
  } catch (...) {
    return nullptr;
  }
}

void operator delete(void* ptr) noexcept {
  // NOLINTNEXTLINE(cppcoreguidelines-no-malloc)
  std::free(ptr);
}

void operator delete[](void* ptr) noexcept {
  // NOLINTNEXTLINE(cppcoreguidelines-no-malloc)
  std::free(ptr);
}

void operator delete(void* ptr, std::size_t /*size*/) noexcept {
  // NOLINTNEXTLINE(cppcoreguidelines-no-malloc)
  std::free(ptr);
}

void operator delete[](void* ptr, std::size_t /*size*/) noexcept {
  // NOLINTNEXTLINE(cppcoreguidelines-no-malloc)
  std::free(ptr);
}

void operator delete(void* ptr, std::align_val_t /*alignment*/) noexcept {
  // NOLINTNEXTLINE(cppcoreguidelines-no-malloc)
  std::free(ptr);
}

void operator delete[](void* ptr, std::align_val_t /*alignment*/) noexcept {
  // NOLINTNEXTLINE(cppcoreguidelines-no-malloc)
  std::free(ptr);
}

void operator delete(void* ptr, std::size_t /*size*/,
                     std::align_val_t /*alignment*/) noexcept {
  // NOLINTNEXTLINE(cppcoreguidelines-no-malloc)
  std::free(ptr);
}

void operator delete[](void* ptr, std::size_t /*size*/,
                       std::align_val_t /*alignment*/) noexcept {
  // NOLINTNEXTLINE(cppcoreguidelines-no-malloc)
  std::free(ptr);
}
#endif

namespace {

using namespace ws::systems::acquisition;
using namespace ws::systems::acquisition::detail;

class ScopedAllocGuard {
 public:
  ScopedAllocGuard() noexcept {
#if SCOPED_TEST_ALLOC_COUNTER
    g_alloc_count = 0;
    g_track_allocs = true;
#endif
  }

  ~ScopedAllocGuard() {
#if SCOPED_TEST_ALLOC_COUNTER
    g_track_allocs = false;
#endif
  }

  ScopedAllocGuard(const ScopedAllocGuard&) = delete;
  ScopedAllocGuard& operator=(const ScopedAllocGuard&) = delete;

  [[nodiscard]] std::size_t count() const noexcept {
#if SCOPED_TEST_ALLOC_COUNTER
    return g_alloc_count;
#else
    return 0;
#endif
  }
};

// Reference bin boundary matching floor(b * n / bins).
[[nodiscard]] std::pair<std::size_t, std::size_t> reference_bin_range(
    std::size_t bin_idx, std::size_t n, std::size_t bins) noexcept {
  const std::size_t start = (bin_idx * n) / bins;
  const std::size_t end = ((bin_idx + 1U) * n) / bins;
  return {start, end};
}

[[nodiscard]] AnalogStats reference_analog_stats(
    std::span<const std::int16_t> samples, const ChannelScale& scale) {
  std::int16_t lo = samples[0];
  std::int16_t hi = samples[0];
  long double sum_v = 0.0L;
  bool clipped = false;
  for (const std::int16_t s : samples) {
    lo = std::min(lo, s);
    hi = std::max(hi, s);
    sum_v += static_cast<long double>(scale.raw_to_volts(s));
    clipped = clipped || scale.is_clipped(s);
  }
  const double v0 = scale.raw_to_volts(lo);
  const double v1 = scale.raw_to_volts(hi);
  return AnalogStats{
      .channel = scale.channel,
      .min_v = std::min(v0, v1),
      .max_v = std::max(v0, v1),
      .mean_v =
          static_cast<double>(sum_v / static_cast<long double>(samples.size())),
      .clipped = clipped,
  };
}

[[nodiscard]] std::array<DigitalPortSummary, kDigitalPortCount>
reference_digital_summaries(std::span<const std::int16_t> port0,
                            std::span<const std::int16_t> port1) {
  std::array<DigitalPortSummary, kDigitalPortCount> out = {
      DigitalPortSummary{.port = kDigitalPort0},
      DigitalPortSummary{.port = kDigitalPort1},
  };
  const auto scan = [](std::span<const std::int16_t> p,
                       DigitalPortSummary& dst) {
    if (p.size() <= 1U) {
      return;
    }
    auto prev =
        static_cast<std::uint8_t>(static_cast<std::uint16_t>(p[0]) & 0x00FFU);
    for (std::size_t i = 1U; i < p.size(); ++i) {
      const auto cur =
          static_cast<std::uint8_t>(static_cast<std::uint16_t>(p[i]) & 0x00FFU);
      const auto diff = static_cast<std::uint8_t>(cur ^ prev);
      if (diff != 0U) {
        ++dst.transition_count;
        dst.active_pin_mask =
            static_cast<std::uint8_t>(dst.active_pin_mask | diff);
        prev = cur;
      }
    }
  };
  scan(port0, out[kDigitalPort0]);
  scan(port1, out[kDigitalPort1]);
  return out;
}

}  // namespace

TEST_CASE(
    "Analog decimator preserves 1-sample narrow glitches across non-divisible "
    "bin partitions",
    "[acquisition][analog_decimator]") {
  constexpr std::size_t kSamples = 10007U;
  constexpr std::size_t kBins = 1200U;

  // Baseline gentle ramp within [-500, +500].
  std::vector<std::int16_t> samples(kSamples, 0);
  for (std::size_t i = 0; i < kSamples; ++i) {
    samples[i] =
        static_cast<std::int16_t>(static_cast<std::int32_t>(i % 1001U) - 500);
  }

  // Inject 1-sample positive and negative glitches at exact bin start, middle,
  // and end across several bins (first, interior, last).
  struct Glitch {
    std::size_t bin;
    std::size_t offset_mode;  // 0=start, 1=mid, 2=end
    std::int16_t value;
  };
  const std::array<Glitch, 6> glitches = {{
      {.bin = 0U, .offset_mode = 0U, .value = 28000},
      {.bin = 17U, .offset_mode = 1U, .value = -29000},
      {.bin = 513U, .offset_mode = 2U, .value = 31000},
      {.bin = 777U, .offset_mode = 0U, .value = -31500},
      {.bin = 1198U, .offset_mode = 1U, .value = 30500},
      {.bin = 1199U, .offset_mode = 2U, .value = -30250},
  }};

  for (const auto& g : glitches) {
    const auto [start, end] = reference_bin_range(g.bin, kSamples, kBins);
    REQUIRE(end > start);
    std::size_t idx = start;
    if (g.offset_mode == 1U) {
      idx = start + ((end - start) / 2U);
    } else if (g.offset_mode == 2U) {
      idx = end - 1U;
    }
    samples[idx] = g.value;
  }

  const ChannelScale scale{
      .channel = kChannelA,
      .volts_per_count = 5.0 / 32512.0,
      .offset_volts = 0.25,
      .range_mv = 5000,
      .probe_attenuation = 1,
      .coupling = SignalCoupling::Dc,
      .clip_low = -32512,
      .clip_high = 32512,
  };

  std::vector<AnalogEnvelopeBin> bins(kBins);
  const auto res =
      decimate_analog_minmax_with_stats(samples, scale, kBins, bins);
  REQUIRE(res.has_value());
  REQUIRE(res->bins_written == kBins);

  // Also verify raw-only overload produces identical min_raw, max_raw, stats.
  std::vector<std::int16_t> raw_min(kBins);
  std::vector<std::int16_t> raw_max(kBins);
  const auto raw_res = decimate_analog_raw_minmax_with_stats(
      samples, scale, kBins, raw_min, raw_max);
  REQUIRE(raw_res.has_value());
  REQUIRE(raw_res->bins_written == kBins);
  REQUIRE(raw_res->stats == res->stats);

  // Verify every single bin matches exact floor(b * N / B) reference.
  for (std::size_t b = 0; b < kBins; ++b) {
    const auto [start, end] = reference_bin_range(b, kSamples, kBins);
    auto [min_it, max_it] = std::minmax_element(
        samples.begin() + static_cast<std::ptrdiff_t>(start),
        samples.begin() + static_cast<std::ptrdiff_t>(end));
    REQUIRE(bins[b].min_raw == *min_it);
    REQUIRE(bins[b].max_raw == *max_it);
    REQUIRE(bins[b].min_v ==
            Catch::Approx(scale.raw_to_volts(*min_it)).margin(1e-12));
    REQUIRE(bins[b].max_v ==
            Catch::Approx(scale.raw_to_volts(*max_it)).margin(1e-12));
    REQUIRE(raw_min[b] == *min_it);
    REQUIRE(raw_max[b] == *max_it);
  }

  // Specifically assert each injected 1-sample glitch appears in its exact bin.
  for (const auto& g : glitches) {
    if (g.value > 0) {
      REQUIRE(bins[g.bin].max_raw == g.value);
    } else {
      REQUIRE(bins[g.bin].min_raw == g.value);
    }
  }
}

TEST_CASE(
    "Analog fused stats match reference across probe scales, inverted gain, "
    "multi-chunk sums, and clip boundaries",
    "[acquisition][analog_decimator][stats]") {
  // Use > 32768 samples to exercise multi-chunk int32_t -> int64_t accumulation
  // with extreme full-scale values (-32768, 32767).
  constexpr std::size_t kSamples = 70003U;
  std::vector<std::int16_t> samples(kSamples);
  for (std::size_t i = 0; i < kSamples; ++i) {
    const int phase = static_cast<int>(i % 7U);
    if (phase == 0) {
      samples[i] = -32000;
    } else if (phase == 1) {
      samples[i] = 31999;
    } else {
      samples[i] = static_cast<std::int16_t>(
          (static_cast<std::int32_t>(i % 4096U) * 15) - 30720);
    }
  }

  const std::array<ChannelScale, 4> scales = {{
      ChannelScale{
          .channel = kChannelA,
          .volts_per_count = 2.0 / 32512.0,
          .offset_volts = 0.0,
          .range_mv = 2000,
          .probe_attenuation = 1,
      },
      ChannelScale{
          .channel = kChannelB,
          .volts_per_count = 20.0 / 32512.0,
          .offset_volts = -3.25,
          .range_mv = 2000,
          .probe_attenuation = 10,
      },
      ChannelScale{
          .channel = kChannelC,
          .volts_per_count = 500.0 / 32512.0,
          .offset_volts = 12.5,
          .range_mv = 5000,
          .probe_attenuation = 100,
      },
      ChannelScale{
          .channel = kChannelD,
          .volts_per_count = -(10.0 / 32512.0),  // inverted gain
          .offset_volts = 4.75,
          .range_mv = 10000,
          .probe_attenuation = 1,
      },
  }};

  std::vector<AnalogEnvelopeBin> bins(500U);
  for (const auto& scale : scales) {
    const AnalogStats ref = reference_analog_stats(samples, scale);

    const auto dec_res =
        decimate_analog_minmax_with_stats(samples, scale, 500U, bins);
    REQUIRE(dec_res.has_value());
    REQUIRE(dec_res->stats.channel == scale.channel);
    REQUIRE(dec_res->stats.min_v <= dec_res->stats.max_v);
    REQUIRE(dec_res->stats.min_v == Catch::Approx(ref.min_v).margin(1e-12));
    REQUIRE(dec_res->stats.max_v == Catch::Approx(ref.max_v).margin(1e-12));
    REQUIRE(dec_res->stats.mean_v == Catch::Approx(ref.mean_v).margin(1e-12));
    REQUIRE(dec_res->stats.clipped == ref.clipped);
    REQUIRE(!dec_res->stats.clipped);

    // Every bin must also keep min_v <= max_v (even under inverted gain).
    for (const auto& bin : bins) {
      REQUIRE(bin.min_raw <= bin.max_raw);
      REQUIRE(bin.min_v <= bin.max_v);
    }

    // Standalone compute_analog_stats matches fused stats exactly.
    const auto stats_res = compute_analog_stats(samples, scale);
    REQUIRE(stats_res.has_value());
    REQUIRE(*stats_res == dec_res->stats);
  }

  // Test single-bin multi-chunk accumulation with all INT16_MIN (-32768) and
  // all INT16_MAX (32767) to prove zero signed overflow UB.
  {
    const std::vector<std::int16_t> all_min(kSamples, -32768);
    const std::vector<std::int16_t> all_max(kSamples, 32767);
    const ChannelScale s{
        .channel = kChannelA,
        .volts_per_count = 1.0 / 1000.0,
        .offset_volts = 1.5,
    };
    std::array<AnalogEnvelopeBin, 1> one_bin{};
    const auto r_min =
        decimate_analog_minmax_with_stats(all_min, s, 1U, one_bin);
    REQUIRE(r_min.has_value());
    REQUIRE(r_min->stats.clipped);
    REQUIRE(r_min->stats.mean_v ==
            Catch::Approx((-32768.0 / 1000.0) + 1.5).margin(1e-12));

    const auto r_max =
        decimate_analog_minmax_with_stats(all_max, s, 1U, one_bin);
    REQUIRE(r_max.has_value());
    REQUIRE(r_max->stats.clipped);
    REQUIRE(r_max->stats.mean_v ==
            Catch::Approx((32767.0 / 1000.0) + 1.5).margin(1e-12));
  }

  // Exact clip_low / clip_high boundary checks.
  const ChannelScale clip_scale{
      .channel = kChannelA,
      .volts_per_count = 1.0 / 32512.0,
      .clip_low = -32512,
      .clip_high = 32512,
  };
  const std::array<std::int16_t, 4> unclipped = {-32511, 0, 100, 32511};
  const std::array<std::int16_t, 4> clip_lo_exact = {-32512, 0, 100, 32511};
  const std::array<std::int16_t, 4> clip_hi_exact = {-32511, 0, 100, 32512};
  const std::array<std::int16_t, 4> clip_lo_ext = {-32768, 0, 100, 0};
  const std::array<std::int16_t, 4> clip_hi_ext = {0, 0, 100, 32767};

  REQUIRE(!compute_analog_stats(unclipped, clip_scale)->clipped);
  REQUIRE(compute_analog_stats(clip_lo_exact, clip_scale)->clipped);
  REQUIRE(compute_analog_stats(clip_hi_exact, clip_scale)->clipped);
  REQUIRE(compute_analog_stats(clip_lo_ext, clip_scale)->clipped);
  REQUIRE(compute_analog_stats(clip_hi_ext, clip_scale)->clipped);
}

TEST_CASE("Analog decimator handles small inputs and invalid arguments",
          "[acquisition][analog_decimator][edges]") {
  const ChannelScale scale{
      .channel = kChannelA, .volts_per_count = 0.001, .offset_volts = 0.0};

  // samples.size() < requested_bins -> 1 sample per bin.
  const std::array<std::int16_t, 5> short_samples = {10, -20, 30, -40, 50};
  std::array<AnalogEnvelopeBin, 5> short_bins{};
  const auto short_res =
      decimate_analog_minmax_with_stats(short_samples, scale, 100U, short_bins);
  REQUIRE(short_res.has_value());
  REQUIRE(short_res->bins_written == 5U);
  for (std::size_t i = 0; i < short_samples.size(); ++i) {
    REQUIRE(short_bins[i].min_raw == short_samples[i]);
    REQUIRE(short_bins[i].max_raw == short_samples[i]);
  }

  // Single-sample input.
  const std::array<std::int16_t, 1> single = {1234};
  std::array<AnalogEnvelopeBin, 1> one_bin{};
  const auto single_res =
      decimate_analog_minmax_with_stats(single, scale, 1200U, one_bin);
  REQUIRE(single_res.has_value());
  REQUIRE(single_res->bins_written == 1U);
  REQUIRE(one_bin[0].min_raw == 1234);
  REQUIRE(one_bin[0].max_raw == 1234);
  REQUIRE(single_res->stats.mean_v == Catch::Approx(1.234).margin(1e-12));

  // Validation errors.
  std::array<std::int16_t, 2> small_raw{};
  const auto empty_res =
      decimate_analog_minmax_with_stats({}, scale, 10U, short_bins);
  REQUIRE(!empty_res.has_value());
  REQUIRE(empty_res.error().code == AcquisitionErrorCode::InvalidViewport);

  const auto zero_bins_res =
      decimate_analog_minmax_with_stats(short_samples, scale, 0U, short_bins);
  REQUIRE(!zero_bins_res.has_value());
  REQUIRE(zero_bins_res.error().code == AcquisitionErrorCode::InvalidViewport);

  std::array<AnalogEnvelopeBin, 4> too_small_bins{};
  const auto small_out_res = decimate_analog_minmax_with_stats(
      short_samples, scale, 10U, too_small_bins);
  REQUIRE(!small_out_res.has_value());
  REQUIRE(small_out_res.error().code == AcquisitionErrorCode::InvalidViewport);

  const auto small_raw_res = decimate_analog_raw_minmax_with_stats(
      short_samples, scale, 5U, small_raw, small_raw);
  REQUIRE(!small_raw_res.has_value());
  REQUIRE(small_raw_res.error().code == AcquisitionErrorCode::InvalidViewport);

  const auto empty_stats = compute_analog_stats({}, scale);
  REQUIRE(!empty_stats.has_value());
  REQUIRE(empty_stats.error().code == AcquisitionErrorCode::InvalidViewport);

  const ChannelScale bad_ch{.channel = 4, .volts_per_count = 0.001};
  const auto bad_ch_res = compute_analog_stats(single, bad_ch);
  REQUIRE(!bad_ch_res.has_value());
  REQUIRE(bad_ch_res.error().code == AcquisitionErrorCode::InvalidChannel);

  const ChannelScale nan_scale{
      .channel = kChannelA,
      .volts_per_count = std::numeric_limits<double>::quiet_NaN()};
  const auto nan_res = compute_analog_stats(single, nan_scale);
  REQUIRE(!nan_res.has_value());
  REQUIRE(nan_res.error().code == AcquisitionErrorCode::InvalidChannel);
}

TEST_CASE(
    "Digital RLE round-trips PORT0/PORT1 sample-for-sample, handles "
    "truncation, single-port, and upper-byte noise",
    "[acquisition][digital_compressor][rle]") {
  constexpr std::size_t kSamples = 4096U;
  constexpr std::int64_t kStartNs = -1000;
  constexpr double kIntervalNs = 10.0;

  std::vector<std::int16_t> port0(kSamples, 0);
  std::vector<std::int16_t> port1(kSamples, 0);

  // Craft a mix of long constant runs (> 32 samples to exercise SIMD skip),
  // rapid toggles, single-port changes, and non-zero upper-byte garbage that
  // MUST be masked out.
  for (std::size_t i = 0; i < kSamples; ++i) {
    std::uint8_t p0_byte = 0x05U;
    std::uint8_t p1_byte = 0xA0U;
    if (i >= 100U && i < 150U) {
      p0_byte = static_cast<std::uint8_t>((i & 1U) != 0U ? 0x07U : 0x05U);
    } else if (i == 500U) {
      p0_byte = 0x85U;  // 1-sample glitch on D7
    } else if (i >= 1000U && i < 1040U) {
      p1_byte = static_cast<std::uint8_t>(0xA0U | ((i - 1000U) & 0x0FU));
    } else if (i >= 2500U) {
      p0_byte = 0x15U;
      p1_byte = 0xB1U;
    }
    // Deliberately inject varying upper-byte patterns (including negative
    // sign-bit values) that must NOT trigger false transitions.
    const auto upper0 = static_cast<std::uint16_t>(((i * 37U) & 0xFFU) << 8U);
    const auto upper1 = static_cast<std::uint16_t>(((i * 53U) & 0xFFU) << 8U);
    port0[i] = static_cast<std::int16_t>(upper0 | p0_byte);
    port1[i] = static_cast<std::int16_t>(upper1 | p1_byte);
  }

  std::vector<DigitalTransition> out(kSamples);
  const auto rle_res =
      compress_digital_rle(port0, port1, kStartNs, kIntervalNs, out);
  REQUIRE(rle_res.has_value());
  REQUIRE(!rle_res->truncated);
  REQUIRE(rle_res->transitions_written == rle_res->total_transitions);
  REQUIRE(rle_res->transitions_written > 1U);

  const auto ref_summaries = reference_digital_summaries(port0, port1);
  REQUIRE(rle_res->port_summaries == ref_summaries);

  // Reconstruct the full 16-bit waveform sample-for-sample from RLE output.
  std::vector<std::uint16_t> reconstructed(kSamples, 0U);
  for (std::size_t t = 0; t < rle_res->transitions_written; ++t) {
    const std::int64_t ts = out[t].timestamp_ns;
    REQUIRE((ts - kStartNs) % 10 == 0);
    const auto start_idx = static_cast<std::size_t>((ts - kStartNs) / 10);
    const std::size_t end_idx =
        (t + 1U < rle_res->transitions_written)
            ? static_cast<std::size_t>((out[t + 1U].timestamp_ns - kStartNs) /
                                       10)
            : kSamples;
    REQUIRE(end_idx > start_idx);
    for (std::size_t i = start_idx; i < end_idx; ++i) {
      reconstructed[i] = out[t].bitmask;
    }
  }
  for (std::size_t i = 0; i < kSamples; ++i) {
    const auto expected = static_cast<std::uint16_t>(
        (static_cast<std::uint16_t>(port0[i]) & 0x00FFU) |
        ((static_cast<std::uint16_t>(port1[i]) & 0x00FFU) << 8U));
    REQUIRE(reconstructed[i] == expected);
  }

  // Exact capacity -> NOT truncated.
  std::vector<DigitalTransition> exact_buf(rle_res->total_transitions);
  const auto exact_res =
      compress_digital_rle(port0, port1, kStartNs, kIntervalNs, exact_buf);
  REQUIRE(exact_res.has_value());
  REQUIRE(!exact_res->truncated);
  REQUIRE(exact_res->transitions_written == rle_res->total_transitions);
  REQUIRE(exact_res->port_summaries == ref_summaries);

  // Truncated buffers (cap = 0, 1, and mid-stream) must keep accurate
  // total_transitions and port_summaries.
  for (const std::size_t cap :
       {std::size_t{0U}, std::size_t{1U}, rle_res->total_transitions / 2U}) {
    std::vector<DigitalTransition> trunc_buf(cap);
    const auto trunc_res =
        compress_digital_rle(port0, port1, kStartNs, kIntervalNs, trunc_buf);
    REQUIRE(trunc_res.has_value());
    REQUIRE(trunc_res->truncated);
    REQUIRE(trunc_res->transitions_written == cap);
    REQUIRE(trunc_res->total_transitions == rle_res->total_transitions);
    REQUIRE(trunc_res->port_summaries == ref_summaries);
    for (std::size_t t = 0; t < cap; ++t) {
      REQUIRE(trunc_buf[t] == out[t]);
    }
  }

  // PORT0-only and PORT1-only paths (including truncation).
  {
    std::vector<DigitalTransition> p0_out(kSamples);
    const auto p0_res =
        compress_digital_rle(port0, {}, kStartNs, kIntervalNs, p0_out);
    REQUIRE(p0_res.has_value());
    REQUIRE(!p0_res->truncated);
    REQUIRE(p0_res->port_summaries[kDigitalPort0] ==
            ref_summaries[kDigitalPort0]);
    REQUIRE(p0_res->port_summaries[kDigitalPort1] ==
            DigitalPortSummary{.port = kDigitalPort1});
    for (std::size_t t = 0; t < p0_res->transitions_written; ++t) {
      REQUIRE((p0_out[t].bitmask & 0xFF00U) == 0U);
    }

    std::array<DigitalTransition, 3> p0_trunc{};
    const auto p0_trunc_res =
        compress_digital_rle(port0, {}, kStartNs, kIntervalNs, p0_trunc);
    REQUIRE(p0_trunc_res.has_value());
    REQUIRE(p0_trunc_res->truncated);
    REQUIRE(p0_trunc_res->total_transitions == p0_res->total_transitions);
    REQUIRE(p0_trunc_res->port_summaries == p0_res->port_summaries);
  }
  {
    std::vector<DigitalTransition> p1_out(kSamples);
    const auto p1_res =
        compress_digital_rle({}, port1, kStartNs, kIntervalNs, p1_out);
    REQUIRE(p1_res.has_value());
    REQUIRE(!p1_res->truncated);
    REQUIRE(p1_res->port_summaries[kDigitalPort0] ==
            DigitalPortSummary{.port = kDigitalPort0});
    REQUIRE(p1_res->port_summaries[kDigitalPort1] ==
            ref_summaries[kDigitalPort1]);
    for (std::size_t t = 0; t < p1_res->transitions_written; ++t) {
      REQUIRE((p1_out[t].bitmask & 0x00FFU) == 0U);
    }

    std::array<DigitalTransition, 3> p1_trunc{};
    const auto p1_trunc_res =
        compress_digital_rle({}, port1, kStartNs, kIntervalNs, p1_trunc);
    REQUIRE(p1_trunc_res.has_value());
    REQUIRE(p1_trunc_res->truncated);
    REQUIRE(p1_trunc_res->total_transitions == p1_res->total_transitions);
    REQUIRE(p1_trunc_res->port_summaries == p1_res->port_summaries);
  }

  // Constant signal -> 1 initial transition, 0 port transitions.
  {
    const std::array<std::int16_t, 64> constant_p0 = {};
    std::array<DigitalTransition, 4> c_out{};
    const auto c_res = compress_digital_rle(constant_p0, {}, 0, 1.0, c_out);
    REQUIRE(c_res.has_value());
    REQUIRE(!c_res->truncated);
    REQUIRE(c_res->transitions_written == 1U);
    REQUIRE(c_res->total_transitions == 1U);
    REQUIRE(c_res->port_summaries[kDigitalPort0].transition_count == 0U);
    REQUIRE(c_res->port_summaries[kDigitalPort0].active_pin_mask == 0U);
  }

  // Validation errors.
  std::array<DigitalTransition, 4> err_out{};
  const auto both_empty = compress_digital_rle({}, {}, 0, 1.0, err_out);
  REQUIRE(!both_empty.has_value());
  REQUIRE(both_empty.error().code == AcquisitionErrorCode::InvalidViewport);

  const auto mismatch = compress_digital_rle(
      std::span<const std::int16_t>(port0).first(10U), port1, 0, 1.0, err_out);
  REQUIRE(!mismatch.has_value());
  REQUIRE(mismatch.error().code == AcquisitionErrorCode::InvalidViewport);

  const auto bad_interval = compress_digital_rle(port0, {}, 0, 0.0, err_out);
  REQUIRE(!bad_interval.has_value());
  REQUIRE(bad_interval.error().code == AcquisitionErrorCode::InvalidViewport);
}

TEST_CASE(
    "Digital envelope computes exact (low_mask, high_mask, toggle_mask) and "
    "port summaries",
    "[acquisition][digital_compressor][envelope]") {
  // 4 bins of 4 samples each = 16 samples.
  // D0 (bit 0): constant 0 -> low=1, high=0, toggle=0
  // D1 (bit 1): constant 1 -> low=0, high=1, toggle=0
  // D2 (bit 2): 1-sample high glitch in bin 1 -> bin 1 has low=1, high=1,
  //             toggle=1
  // D3 (bit 3): clean step edge on bin 2 boundary (0 in bins 0..1, 1 in bins
  //             2..3) -> toggle=0 in ALL bins, but active_pin_mask includes D3
  //             and transition_count counts the boundary step!
  // D8 (PORT1 bit 0): 1-sample low glitch in bin 3 (all 1 except sample 14=0)
  std::array<std::int16_t, 16> port0{};
  std::array<std::int16_t, 16> port1{};
  for (std::size_t i = 0; i < 16U; ++i) {
    std::uint8_t b0 = 0x02U;  // D1 = 1
    if (i == 6U) {
      b0 = static_cast<std::uint8_t>(b0 | 0x04U);  // D2 glitch in bin 1
    }
    if (i >= 8U) {
      b0 = static_cast<std::uint8_t>(b0 | 0x08U);  // D3 step at bin 2 start
    }
    std::uint8_t b1 = 0x01U;  // D8 = 1
    if (i == 14U) {
      b1 = 0x00U;  // D8 low glitch in bin 3
    }
    // Include upper-byte noise to confirm clean masking.
    port0[i] = static_cast<std::int16_t>(0xAA00U | b0);
    port1[i] = static_cast<std::int16_t>(0x5500U | b1);
  }

  std::array<DigitalEnvelopeBin, 4> bins{};
  const auto res = decimate_digital_envelope(port0, port1, 4U, bins);
  REQUIRE(res.has_value());
  REQUIRE(res->bins_written == 4U);

  // Bin 0 (samples 0..3): D1=1, D8=1; all others 0.
  REQUIRE(bins[0].high_mask == 0x0102U);
  REQUIRE(bins[0].low_mask == 0xFEFDU);
  REQUIRE(bins[0].toggle_mask == 0x0000U);

  // Bin 1 (samples 4..7): D2 glitched 0->1->0 inside bin.
  REQUIRE(bins[1].high_mask == 0x0106U);
  REQUIRE(bins[1].low_mask == 0xFEFDU);
  REQUIRE(bins[1].toggle_mask == 0x0004U);

  // Bin 2 (samples 8..11): D3 stepped cleanly at sample 8 (boundary) -> no
  // intra-bin toggle!
  REQUIRE(bins[2].high_mask == 0x010AU);
  REQUIRE(bins[2].low_mask == 0xFEF5U);
  REQUIRE(bins[2].toggle_mask == 0x0000U);

  // Bin 3 (samples 12..15): D8 glitched 1->0->1 inside bin.
  REQUIRE(bins[3].high_mask == 0x010AU);
  REQUIRE(bins[3].low_mask == 0xFFF5U);
  REQUIRE(bins[3].toggle_mask == 0x0100U);

  // Port summaries match reference (including D3 boundary transition!).
  const auto ref_summaries = reference_digital_summaries(port0, port1);
  REQUIRE(res->port_summaries == ref_summaries);
  REQUIRE(res->port_summaries[kDigitalPort0].transition_count == 3U);
  REQUIRE(res->port_summaries[kDigitalPort0].active_pin_mask == 0x0CU);
  REQUIRE(res->port_summaries[kDigitalPort1].transition_count == 2U);
  REQUIRE(res->port_summaries[kDigitalPort1].active_pin_mask == 0x01U);

  // Disabled port stays strictly 0 in all masks and summary.
  {
    std::array<DigitalEnvelopeBin, 4> p0_only_bins{};
    const auto p0_res = decimate_digital_envelope(port0, {}, 4U, p0_only_bins);
    REQUIRE(p0_res.has_value());
    for (const auto& bin : p0_only_bins) {
      REQUIRE((bin.low_mask & 0xFF00U) == 0U);
      REQUIRE((bin.high_mask & 0xFF00U) == 0U);
      REQUIRE((bin.toggle_mask & 0xFF00U) == 0U);
    }
    REQUIRE(p0_res->port_summaries[kDigitalPort0] ==
            ref_summaries[kDigitalPort0]);
    REQUIRE(p0_res->port_summaries[kDigitalPort1] ==
            DigitalPortSummary{.port = kDigitalPort1});
  }
  {
    std::array<DigitalEnvelopeBin, 4> p1_only_bins{};
    const auto p1_res = decimate_digital_envelope({}, port1, 4U, p1_only_bins);
    REQUIRE(p1_res.has_value());
    for (const auto& bin : p1_only_bins) {
      REQUIRE((bin.low_mask & 0x00FFU) == 0U);
      REQUIRE((bin.high_mask & 0x00FFU) == 0U);
      REQUIRE((bin.toggle_mask & 0x00FFU) == 0U);
    }
    REQUIRE(p1_res->port_summaries[kDigitalPort0] ==
            DigitalPortSummary{.port = kDigitalPort0});
    REQUIRE(p1_res->port_summaries[kDigitalPort1] ==
            ref_summaries[kDigitalPort1]);
  }

  // Non-divisible length (10007 -> 1200) and multi-chunk (> 32768 in 1 bin)
  // match exact reference summaries and bin masks.
  {
    constexpr std::size_t kBigN = 40003U;
    std::vector<std::int16_t> big_p0(kBigN);
    std::vector<std::int16_t> big_p1(kBigN);
    for (std::size_t i = 0; i < kBigN; ++i) {
      big_p0[i] = static_cast<std::int16_t>((i / 3U) & 0xFFU);
      big_p1[i] = static_cast<std::int16_t>(((i * 7U) / 5U) & 0xFFU);
    }
    const auto big_ref = reference_digital_summaries(big_p0, big_p1);

    std::array<DigitalEnvelopeBin, 1> single_bin{};
    const auto one_res =
        decimate_digital_envelope(big_p0, big_p1, 1U, single_bin);
    REQUIRE(one_res.has_value());
    REQUIRE(one_res->port_summaries == big_ref);
    REQUIRE(single_bin[0].low_mask == 0xFFFFU);
    REQUIRE(single_bin[0].high_mask == 0xFFFFU);
    REQUIRE(single_bin[0].toggle_mask == 0xFFFFU);

    std::vector<DigitalEnvelopeBin> many_bins(1200U);
    const auto many_res =
        decimate_digital_envelope(big_p0, big_p1, 1200U, many_bins);
    REQUIRE(many_res.has_value());
    REQUIRE(many_res->bins_written == 1200U);
    REQUIRE(many_res->port_summaries == big_ref);
  }

  // samples.size() < requested_bins -> 1 sample per bin, toggle_mask == 0.
  {
    std::array<DigitalEnvelopeBin, 16> fine_bins{};
    const auto fine_res =
        decimate_digital_envelope(port0, port1, 64U, fine_bins);
    REQUIRE(fine_res.has_value());
    REQUIRE(fine_res->bins_written == 16U);
    for (const auto& bin : fine_bins) {
      REQUIRE(bin.toggle_mask == 0U);
      REQUIRE((bin.low_mask ^ bin.high_mask) == 0xFFFFU);
    }
    REQUIRE(fine_res->port_summaries == ref_summaries);
  }

  // Validation errors.
  REQUIRE(decimate_digital_envelope({}, {}, 4U, bins).error().code ==
          AcquisitionErrorCode::InvalidViewport);
  REQUIRE(decimate_digital_envelope(port0, port1, 0U, bins).error().code ==
          AcquisitionErrorCode::InvalidViewport);
  REQUIRE(decimate_digital_envelope(port0, port1, 8U, bins).error().code ==
          AcquisitionErrorCode::InvalidViewport);
  REQUIRE(decimate_digital_envelope(
              std::span<const std::int16_t>(port0).first(8U), port1, 4U, bins)
              .error()
              .code == AcquisitionErrorCode::InvalidViewport);
}

TEST_CASE(
    "Analog decimator and digital compressors perform zero heap allocations on "
    "64B-aligned SlabPool buffers",
    "[acquisition][analog_decimator][digital_compressor][zero_alloc]") {
  constexpr std::size_t kSamples = 16384U;
  constexpr std::size_t kBins = 1200U;

  auto pool_res = SlabPool::create(SlabPoolConfig{
      .max_samples_per_capture = kSamples,
      .preview_slab_count = 2,
      .capture_ring_slabs = 2,
  });
  REQUIRE(pool_res.has_value());
  auto& pool = *pool_res.value();

  auto slab_res = pool.acquire_capture();
  REQUIRE(slab_res.has_value());
  SlabHandle slab = std::move(*slab_res);

  const auto analog_mut = slab.analog_span(kChannelA);
  const auto p0_mut = slab.digital_span(kDigitalPort0);
  const auto p1_mut = slab.digital_span(kDigitalPort1);
  REQUIRE((reinterpret_cast<std::uintptr_t>(analog_mut.data()) % 64U) == 0U);
  REQUIRE((reinterpret_cast<std::uintptr_t>(p0_mut.data()) % 64U) == 0U);
  REQUIRE((reinterpret_cast<std::uintptr_t>(p1_mut.data()) % 64U) == 0U);

  for (std::size_t i = 0; i < kSamples; ++i) {
    analog_mut[i] = static_cast<std::int16_t>(
        (static_cast<std::int32_t>(i % 2048U) * 30) - 30720);
    p0_mut[i] = static_cast<std::int16_t>((i / 64U) & 0xFFU);
    p1_mut[i] = static_cast<std::int16_t>((i / 96U) & 0xFFU);
  }

  const auto analog_in = slab.const_analog_span(kChannelA);
  const auto p0_in = slab.const_digital_span(kDigitalPort0);
  const auto p1_in = slab.const_digital_span(kDigitalPort1);

  const ChannelScale scale{
      .channel = kChannelA,
      .volts_per_count = 5.0 / 32512.0,
      .offset_volts = 0.1,
  };

  // Pre-allocate caller-supplied output buffers outside the zero-alloc scope.
  std::vector<AnalogEnvelopeBin> analog_bins(kBins);
  std::vector<std::int16_t> raw_min(kBins);
  std::vector<std::int16_t> raw_max(kBins);
  std::vector<DigitalTransition> rle_full(kSamples);
  std::vector<DigitalTransition> rle_small(16U);
  std::vector<DigitalEnvelopeBin> digital_bins(kBins);

  {
    const ScopedAllocGuard guard;

    const auto a1 =
        decimate_analog_minmax_with_stats(analog_in, scale, kBins, analog_bins);
    const auto a2 = decimate_analog_raw_minmax_with_stats(
        analog_in, scale, kBins, raw_min, raw_max);
    const auto a3 = compute_analog_stats(analog_in, scale);

    const auto d1 = compress_digital_rle(p0_in, p1_in, 0, 10.0, rle_full);
    const auto d2 = compress_digital_rle(p0_in, p1_in, 0, 10.0, rle_small);
    const auto d3 = compress_digital_rle(p0_in, {}, 0, 10.0, rle_small);
    const auto d4 = compress_digital_rle({}, p1_in, 0, 10.0, rle_small);
    const auto d5 =
        decimate_digital_envelope(p0_in, p1_in, kBins, digital_bins);
    const auto d6 = decimate_digital_envelope(p0_in, {}, kBins, digital_bins);
    const auto d7 = decimate_digital_envelope({}, p1_in, kBins, digital_bins);

    REQUIRE(guard.count() == 0U);

    REQUIRE(a1.has_value());
    REQUIRE(a2.has_value());
    REQUIRE(a3.has_value());
    REQUIRE(d1.has_value());
    REQUIRE(d2.has_value());
    REQUIRE(d2->truncated);
    REQUIRE(d3.has_value());
    REQUIRE(d4.has_value());
    REQUIRE(d5.has_value());
    REQUIRE(d6.has_value());
    REQUIRE(d7.has_value());
  }
}
