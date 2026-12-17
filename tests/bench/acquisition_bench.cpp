#include <systems/acquisition/acquisition_types.h>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <new>
#include <span>
#include <string_view>
#include <vector>

#include "details/systems/acquisition/analog_decimator.h"
#include "details/systems/acquisition/digital_compressor.h"
#include "details/systems/acquisition/slab_pool.h"

#ifdef __has_feature
#define SCOPED_BENCH_HAS_ASAN __has_feature(address_sanitizer)
#define SCOPED_BENCH_HAS_TSAN __has_feature(thread_sanitizer)
#else
#define SCOPED_BENCH_HAS_ASAN 0
#define SCOPED_BENCH_HAS_TSAN 0
#endif

#if defined(__SANITIZE_ADDRESS__) || SCOPED_BENCH_HAS_ASAN || \
    defined(__SANITIZE_THREAD__) || SCOPED_BENCH_HAS_TSAN
#define SCOPED_BENCH_ALLOC_COUNTER 0
#else
#define SCOPED_BENCH_ALLOC_COUNTER 1
#endif

#if SCOPED_BENCH_ALLOC_COUNTER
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

constexpr std::size_t kBenchmarkSamples = 4'000'000;
constexpr std::size_t kBenchmarkBins = 1200;
constexpr std::size_t kRleCapacity = 262'144;
constexpr int kWarmupIterations = 3;
constexpr int kMeasuredIterations = 12;
constexpr double kCiFloorMsPerSec = 200.0;
constexpr double kTargetMsPerSec = 400.0;

class ScopedAllocGuard {
 public:
  ScopedAllocGuard() noexcept {
#if SCOPED_BENCH_ALLOC_COUNTER
    g_alloc_count = 0;
    g_track_allocs = true;
#endif
  }

  ~ScopedAllocGuard() {
#if SCOPED_BENCH_ALLOC_COUNTER
    g_track_allocs = false;
#endif
  }

  ScopedAllocGuard(const ScopedAllocGuard&) = delete;
  ScopedAllocGuard& operator=(const ScopedAllocGuard&) = delete;

  [[nodiscard]] std::size_t count() const noexcept {
#if SCOPED_BENCH_ALLOC_COUNTER
    return g_alloc_count;
#else
    return 0U;
#endif
  }
};

struct BenchRow {
  std::string_view name;
  double ms_per_sec = 0.0;
  std::size_t allocs = 0;
  bool passed = false;
};

bool check_64b_aligned(std::span<const std::int16_t> s) noexcept {
  return (reinterpret_cast<std::uintptr_t>(s.data()) % kSlabAlignmentBytes) ==
         0U;
}

inline void clobber_ptr(const void* ptr) noexcept {
  __asm__ volatile("" : : "r"(ptr) : "memory");
}

[[nodiscard]] std::uint64_t fold_double(double value) noexcept {
  return std::bit_cast<std::uint64_t>(value);
}

[[nodiscard]] std::uint64_t fold_analog_stats(
    const AnalogStats& stats) noexcept {
  auto acc = static_cast<std::uint64_t>(stats.channel);
  acc ^= fold_double(stats.min_v);
  acc = (acc * 1315423911ULL) ^ fold_double(stats.max_v);
  acc = (acc * 1315423911ULL) ^ fold_double(stats.mean_v);
  acc ^= static_cast<std::uint64_t>(stats.clipped ? 1U : 0U);
  return acc;
}

[[nodiscard]] std::uint64_t fold_analog_bins(
    std::span<const AnalogEnvelopeBin> bins) noexcept {
  std::uint64_t acc = 0;
  for (const auto& bin : bins) {
    acc ^= static_cast<std::uint64_t>(static_cast<std::uint16_t>(bin.min_raw)) |
           (static_cast<std::uint64_t>(static_cast<std::uint16_t>(bin.max_raw))
            << 16U);
    acc ^= fold_double(bin.min_v) ^ fold_double(bin.max_v);
  }
  return acc;
}

[[nodiscard]] std::uint64_t fold_raw_bins(
    std::span<const std::int16_t> min_bins,
    std::span<const std::int16_t> max_bins) noexcept {
  std::uint64_t acc = 0;
  for (std::size_t b = 0; b < min_bins.size(); ++b) {
    acc ^= static_cast<std::uint64_t>(static_cast<std::uint16_t>(min_bins[b])) |
           (static_cast<std::uint64_t>(static_cast<std::uint16_t>(max_bins[b]))
            << 16U);
  }
  return acc;
}

[[nodiscard]] std::uint64_t fold_digital_bins(
    std::span<const DigitalEnvelopeBin> bins) noexcept {
  std::uint64_t acc = 0;
  for (const auto& bin : bins) {
    acc ^= static_cast<std::uint64_t>(bin.low_mask) ^
           (static_cast<std::uint64_t>(bin.high_mask) << 16U) ^
           (static_cast<std::uint64_t>(bin.toggle_mask) << 32U);
  }
  return acc;
}

[[nodiscard]] std::uint64_t fold_rle_transitions(
    std::span<const DigitalTransition> transitions) noexcept {
  std::uint64_t acc = 0;
  for (const auto& tr : transitions) {
    acc ^= static_cast<std::uint64_t>(tr.timestamp_ns) ^
           (static_cast<std::uint64_t>(tr.bitmask) << 48U);
  }
  return acc;
}

void fill_deterministic_inputs(std::span<std::int16_t> analog_a,
                               std::span<std::int16_t> port0,
                               std::span<std::int16_t> port1) noexcept {
  for (std::size_t i = 0; i < analog_a.size(); ++i) {
    const auto base =
        static_cast<std::int16_t>(-24000 + static_cast<int>((i % 4096U) * 11U));
    analog_a[i] = ((i % 9973U) == 0U) ? static_cast<std::int16_t>(30000) : base;
    port0[i] = static_cast<std::int16_t>((i >> 6U) & 0x00FFU);
    port1[i] = static_cast<std::int16_t>(((i >> 7U) ^ 0x5AU) & 0x00FFU);
  }
}

bool verify_slab_pool_zero_alloc(SlabPool& pool, std::size_t& out_allocs) {
  ScopedAllocGuard guard;
  for (int i = 0; i < 64; ++i) {
    auto p = pool.acquire_preview();
    auto c = pool.acquire_capture();
    if (!p.has_value() || !c.has_value()) {
      return false;
    }
    SlabHandle copy(*c);
    const auto target =
        to_hardware_capture_buffer_target(copy, kBenchmarkSamples);
    copy.reset();
    if (target.analog[0].size() != kBenchmarkSamples) {
      return false;
    }
  }
  out_allocs = guard.count();
  return true;
}

template <typename KernelFn>
BenchRow run_kernel_bench(std::string_view name, KernelFn&& kernel) {
  for (int w = 0; w < kWarmupIterations; ++w) {
    if (!kernel()) {
      return BenchRow{
          .name = name, .ms_per_sec = 0.0, .allocs = 0, .passed = false};
    }
  }

  ScopedAllocGuard guard;
  const auto t0 = std::chrono::steady_clock::now();
  for (int iter = 0; iter < kMeasuredIterations; ++iter) {
    if (!kernel()) {
      return BenchRow{.name = name,
                      .ms_per_sec = 0.0,
                      .allocs = guard.count(),
                      .passed = false};
    }
  }
  const auto t1 = std::chrono::steady_clock::now();
  const std::size_t allocs = guard.count();

  const double elapsed_s = std::chrono::duration<double>(t1 - t0).count();
  const double total_msamples = (static_cast<double>(kBenchmarkSamples) *
                                 static_cast<double>(kMeasuredIterations)) /
                                1.0e6;
  const double ms_per_sec =
      elapsed_s > 0.0 ? (total_msamples / elapsed_s) : 0.0;
  return BenchRow{
      .name = name,
      .ms_per_sec = ms_per_sec,
      .allocs = allocs,
      .passed = (allocs == 0U) && (ms_per_sec >= kCiFloorMsPerSec),
  };
}

bool report_results(std::size_t slab_allocs,
                    const std::vector<BenchRow>& results) {
  std::cout << "=== scope-lab Acquisition Benchmark ("
            << (kBenchmarkSamples / 1'000'000U) << " MS -> " << kBenchmarkBins
            << " bins, " << kMeasuredIterations << " iterations) ===\n";
  std::cout << "CI floor: >= " << std::fixed << std::setprecision(1)
            << kCiFloorMsPerSec << " MS/s | Target: >= " << kTargetMsPerSec
            << " MS/s | Hot-path allocs required: 0\n";
  std::cout << "SlabPool acquire/release/copy/target (64x): allocs="
            << slab_allocs << (slab_allocs == 0U ? " [PASS]\n" : " [FAIL]\n");

  bool all_passed = (slab_allocs == 0U);
  for (const auto& row : results) {
    std::cout << "  " << std::left << std::setw(40) << row.name << std::right
              << std::setw(10) << std::fixed << std::setprecision(1)
              << row.ms_per_sec << " MS/s"
              << "  allocs=" << row.allocs << "  ["
              << (row.passed ? "PASS" : "FAIL") << "]\n";
    if (!row.passed) {
      all_passed = false;
    }
  }
  return all_passed;
}

}  // namespace

int main() {
  auto pool_res = SlabPool::create(SlabPoolConfig{
      .max_samples_per_capture = kBenchmarkSamples,
      .preview_slab_count = 2,
      .capture_ring_slabs = 2,
  });
  if (!pool_res.has_value()) {
    std::cerr << "FAIL: SlabPool::create failed: "
              << format_acquisition_error(pool_res.error()) << '\n';
    return 1;
  }
  auto pool = std::move(*pool_res);

  auto cap_slab_res = pool->acquire_capture();
  if (!cap_slab_res.has_value()) {
    std::cerr << "FAIL: acquire_capture failed\n";
    return 1;
  }
  SlabHandle slab = std::move(*cap_slab_res);

  const auto analog_a = slab.analog_span(kChannelA).first(kBenchmarkSamples);
  const auto port0 = slab.digital_span(kDigitalPort0).first(kBenchmarkSamples);
  const auto port1 = slab.digital_span(kDigitalPort1).first(kBenchmarkSamples);

  if (!check_64b_aligned(analog_a) || !check_64b_aligned(port0) ||
      !check_64b_aligned(port1)) {
    std::cerr << "FAIL: SlabPool planes are not 64-byte aligned\n";
    return 1;
  }

  fill_deterministic_inputs(analog_a, port0, port1);

  std::size_t slab_allocs = 0;
  if (!verify_slab_pool_zero_alloc(*pool, slab_allocs)) {
    std::cerr << "FAIL: SlabPool 0-alloc verification failed\n";
    return 1;
  }

  const ChannelScale scale{
      .channel = kChannelA,
      .volts_per_count = 2.0 / 32512.0,
      .offset_volts = 0.0,
      .range_mv = 2000,
      .probe_attenuation = 1,
      .coupling = SignalCoupling::Dc,
      .clip_low = -32512,
      .clip_high = 32512,
  };

  std::vector<AnalogEnvelopeBin> analog_bins(kBenchmarkBins);
  std::vector<std::int16_t> raw_min_bins(kBenchmarkBins);
  std::vector<std::int16_t> raw_max_bins(kBenchmarkBins);
  std::vector<DigitalEnvelopeBin> digital_bins(kBenchmarkBins);
  std::vector<DigitalTransition> rle_transitions(kRleCapacity);

  volatile std::uint64_t sink = 0;
  const std::span<const std::int16_t> analog_const(analog_a);
  const std::span<const std::int16_t> port0_const(port0);
  const std::span<const std::int16_t> port1_const(port1);

  std::vector<BenchRow> results;
  results.reserve(4);
  results.push_back(
      run_kernel_bench("decimate_analog_minmax_with_stats", [&]() {
        clobber_ptr(analog_const.data());
        auto res = decimate_analog_minmax_with_stats(
            analog_const, scale, kBenchmarkBins, analog_bins);
        if (!res.has_value()) {
          return false;
        }
        clobber_ptr(analog_bins.data());
        const auto acc =
            static_cast<std::uint64_t>(res->bins_written) ^
            fold_analog_stats(res->stats) ^
            fold_analog_bins(std::span<const AnalogEnvelopeBin>(analog_bins)
                                 .first(res->bins_written));
        sink = sink ^ acc;
        return true;
      }));

  results.push_back(
      run_kernel_bench("decimate_analog_raw_minmax_with_stats", [&]() {
        clobber_ptr(analog_const.data());
        auto res = decimate_analog_raw_minmax_with_stats(
            analog_const, scale, kBenchmarkBins, raw_min_bins, raw_max_bins);
        if (!res.has_value()) {
          return false;
        }
        clobber_ptr(raw_min_bins.data());
        clobber_ptr(raw_max_bins.data());
        const auto acc =
            static_cast<std::uint64_t>(res->bins_written) ^
            fold_analog_stats(res->stats) ^
            fold_raw_bins(std::span<const std::int16_t>(raw_min_bins)
                              .first(res->bins_written),
                          std::span<const std::int16_t>(raw_max_bins)
                              .first(res->bins_written));
        sink = sink ^ acc;
        return true;
      }));

  results.push_back(
      run_kernel_bench("decimate_digital_envelope (dual-port)", [&]() {
        clobber_ptr(port0_const.data());
        clobber_ptr(port1_const.data());
        auto res = decimate_digital_envelope(port0_const, port1_const,
                                             kBenchmarkBins, digital_bins);
        if (!res.has_value()) {
          return false;
        }
        clobber_ptr(digital_bins.data());
        auto acc =
            static_cast<std::uint64_t>(res->bins_written) ^
            fold_digital_bins(std::span<const DigitalEnvelopeBin>(digital_bins)
                                  .first(res->bins_written));
        for (const auto& summary : res->port_summaries) {
          acc ^= summary.transition_count ^
                 (static_cast<std::uint64_t>(summary.active_pin_mask) << 32U);
        }
        sink = sink ^ acc;
        return true;
      }));

  results.push_back(run_kernel_bench("compress_digital_rle (dual-port)", [&]() {
    clobber_ptr(port0_const.data());
    clobber_ptr(port1_const.data());
    auto res = compress_digital_rle(port0_const, port1_const, 0, 10.0,
                                    rle_transitions);
    if (!res.has_value()) {
      return false;
    }
    clobber_ptr(rle_transitions.data());
    const auto acc =
        res->total_transitions ^
        static_cast<std::uint64_t>(res->transitions_written) ^
        static_cast<std::uint64_t>(res->truncated ? 1U : 0U) ^
        fold_rle_transitions(std::span<const DigitalTransition>(rle_transitions)
                                 .first(res->transitions_written));
    sink = sink ^ acc;
    return true;
  }));

  const bool all_passed = report_results(slab_allocs, results);
  slab.reset();
  (void)sink;

  if (!all_passed) {
    std::cerr << "FAIL: acquisition_bench failed CI floor (>= "
              << kCiFloorMsPerSec << " MS/s) or 0-alloc invariant.\n";
    return 1;
  }

  std::cout << "PASS: all acquisition kernels met CI floor and 0-alloc "
               "invariant.\n";
  return 0;
}
