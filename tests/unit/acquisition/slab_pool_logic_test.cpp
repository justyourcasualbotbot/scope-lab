#include <user_types.h>
// Include acquisition_system.h AFTER user_types.h to verify include-guard
// coexistence and public header isolation from src/details/.
#include <systems/acquisition/acquisition_system.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <memory>
#include <new>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#include "details/systems/acquisition/logic_source.h"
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

}  // namespace

TEST_CASE(
    "acquisition_types.h exposes error codes, capture_id validation, DTOs, and "
    "bus Response aliases",
    "[acquisition][types]") {
  // Verify all 9 AcquisitionErrorCode values match schemas/common.schema.json.
  constexpr std::array<std::pair<AcquisitionErrorCode, std::string_view>, 9>
      kAllErrors = {{
          {AcquisitionErrorCode::SampleLimitExceeded, "SampleLimitExceeded"},
          {AcquisitionErrorCode::TimeoutOutOfRange, "TimeoutOutOfRange"},
          {AcquisitionErrorCode::NoFreeSlab, "NoFreeSlab"},
          {AcquisitionErrorCode::CaptureNotFound, "CaptureNotFound"},
          {AcquisitionErrorCode::InvalidCaptureId, "InvalidCaptureId"},
          {AcquisitionErrorCode::InvalidViewport, "InvalidViewport"},
          {AcquisitionErrorCode::InvalidChannel, "InvalidChannel"},
          {AcquisitionErrorCode::PersistenceFailed, "PersistenceFailed"},
          {AcquisitionErrorCode::QueueFull, "QueueFull"},
      }};

  for (const auto& [code, expected_name] : kAllErrors) {
    REQUIRE(to_string(code) == expected_name);
    const auto err = ws::make_error(code, "test detail");
    REQUIRE(format_acquisition_error(err) ==
            std::string(expected_name) + ": test detail");
  }

  // Strict capture_id validation.
  REQUIRE(is_valid_capture_id("cap-20261217_0001.raw"));
  REQUIRE(is_valid_capture_id("A"));
  REQUIRE(is_valid_capture_id(std::string(128U, 'z')));

  REQUIRE_FALSE(is_valid_capture_id(""));
  REQUIRE_FALSE(is_valid_capture_id(std::string(129U, 'z')));
  REQUIRE_FALSE(is_valid_capture_id("."));
  REQUIRE_FALSE(is_valid_capture_id(".."));
  REQUIRE_FALSE(is_valid_capture_id("cap..0001"));
  REQUIRE_FALSE(is_valid_capture_id("..cap"));
  REQUIRE_FALSE(is_valid_capture_id("cap.."));
  REQUIRE_FALSE(is_valid_capture_id("../etc/passwd"));
  REQUIRE_FALSE(is_valid_capture_id("sub/cap"));
  REQUIRE_FALSE(is_valid_capture_id("sub\\cap"));
  REQUIRE_FALSE(is_valid_capture_id(std::string_view("cap\0id", 6)));
  REQUIRE_FALSE(is_valid_capture_id("cap id"));
  REQUIRE_FALSE(is_valid_capture_id("cap:1"));

  // ChannelScale math & clipping helper.
  const ChannelScale scale{
      .channel = kChannelB,
      .volts_per_count = 20.0 / 32512.0,  // 2V range with 10x probe = 20V FS
      .offset_volts = -1.5,
      .range_mv = 2000,
      .probe_attenuation = 10,
      .coupling = SignalCoupling::Dc,
      .clip_low = -32512,
      .clip_high = 32512,
  };
  REQUIRE(scale.raw_to_volts(0) == Catch::Approx(-1.5));
  REQUIRE(scale.raw_to_volts(32512) == Catch::Approx(18.5).margin(1e-9));
  REQUIRE(scale.is_clipped(32512));
  REQUIRE(scale.is_clipped(-32512));
  REQUIRE_FALSE(scale.is_clipped(32511));
  REQUIRE_FALSE(scale.is_clipped(-32511));

  // Verify bus request Response typedefs exist and match expected types.
  STATIC_REQUIRE(std::is_same_v<RequestCapture::Response,
                                AcquisitionResult<CaptureSubmission>>);
  STATIC_REQUIRE(std::is_same_v<GetCaptureEnvelope::Response,
                                AcquisitionResult<EnvelopePayload>>);
  STATIC_REQUIRE(std::is_same_v<GetCaptureSlice::Response,
                                AcquisitionResult<SliceResult>>);
  STATIC_REQUIRE(std::is_same_v<ListCaptures::Response,
                                AcquisitionResult<CaptureListResult>>);
  STATIC_REQUIRE(std::is_same_v<GetCaptureMetadata::Response,
                                AcquisitionResult<CaptureSummary>>);
  STATIC_REQUIRE(std::is_same_v<OpenCaptureRawStream::Response,
                                AcquisitionResult<RawCaptureStreamInfo>>);
  STATIC_REQUIRE(std::is_same_v<GetCaptureView::Response,
                                AcquisitionResult<CaptureViewRef>>);
  STATIC_REQUIRE(std::is_same_v<CapturePreviewFrame::Response,
                                AcquisitionResult<PreviewEnvelopeReady>>);
  STATIC_REQUIRE(
      std::is_same_v<StartPreviewStream::Response, AcquisitionResult<void>>);
  STATIC_REQUIRE(
      std::is_same_v<StopPreviewStream::Response, AcquisitionResult<void>>);

  // Verify AcquisitionSystemSettings mirrors config/systems/acquisition.json.
  const AcquisitionSystemSettings defaults;
  REQUIRE(defaults.max_samples_per_capture == 4'000'000U);
  REQUIRE(defaults.preview_slab_count == 2U);
  REQUIRE(defaults.capture_ring_slabs == 8U);
  REQUIRE(defaults.data_dir == "var/captures");
  REQUIRE(defaults.persist_captures);
  REQUIRE(defaults.default_envelope_bins == 1200U);
  REQUIRE(defaults.request_id_cache_size == 64U);
  REQUIRE(defaults.request_id_ttl_s == 300U);
}

TEST_CASE(
    "SlabPool enforces 64B alignment across all planes, preview/capture "
    "isolation, and ref-counted lifetimes",
    "[acquisition][slab_pool]") {
  // Invalid configurations fail loudly.
  REQUIRE_FALSE(SlabPool::create({.max_samples_per_capture = 0}).has_value());
  REQUIRE_FALSE(
      SlabPool::create({.max_samples_per_capture = 64, .preview_slab_count = 1})
          .has_value());
  REQUIRE_FALSE(
      SlabPool::create({.max_samples_per_capture = 64, .capture_ring_slabs = 1})
          .has_value());

  // Deliberately pick a sample count not divisible by 32 (64B / 2B) to verify
  // per-plane stride padding preserves 64-byte alignment on every plane.
  constexpr std::size_t kSamples = 1003;
  constexpr std::size_t kPreviewCount = 2;
  constexpr std::size_t kCaptureCount = 4;

  auto pool_res = SlabPool::create(SlabPoolConfig{
      .max_samples_per_capture = kSamples,
      .preview_slab_count = kPreviewCount,
      .capture_ring_slabs = kCaptureCount,
  });
  REQUIRE(pool_res.has_value());
  auto& pool = *pool_res.value();

  REQUIRE(pool.capacity_samples() == kSamples);
  REQUIRE(pool.plane_stride_samples() == 1024U);
  REQUIRE(pool.free_preview_slabs() == kPreviewCount);
  REQUIRE(pool.free_capture_slabs() == kCaptureCount);
  REQUIRE(pool.pinned_preview_slabs() == 0U);
  REQUIRE(pool.pinned_capture_slabs() == 0U);

  // Exhaust all capture slabs and verify alignment + non-aliasing.
  std::vector<SlabHandle> capture_handles;
  capture_handles.reserve(kCaptureCount);
  for (std::size_t i = 0; i < kCaptureCount; ++i) {
    auto handle_res = pool.acquire_capture();
    REQUIRE(handle_res.has_value());
    SlabHandle handle = std::move(*handle_res);
    REQUIRE(handle.valid());
    REQUIRE(handle.kind() == SlabKind::Capture);
    REQUIRE(handle.capacity_samples() == kSamples);
    REQUIRE(handle.use_count() == 1U);

    for (std::size_t ch = 0; ch < kAnalogChannelCount; ++ch) {
      const auto span = handle.analog_span(ch);
      REQUIRE(span.size() == kSamples);
      REQUIRE((reinterpret_cast<std::uintptr_t>(span.data()) % 64U) == 0U);
      const auto sentinel = static_cast<std::int16_t>((100 * (i + 1)) + ch);
      span.front() = sentinel;
      span.back() = static_cast<std::int16_t>(-sentinel);
    }
    for (std::size_t port = 0; port < kDigitalPortCount; ++port) {
      const auto span = handle.digital_span(port);
      REQUIRE(span.size() == kSamples);
      REQUIRE((reinterpret_cast<std::uintptr_t>(span.data()) % 64U) == 0U);
      const auto sentinel = static_cast<std::int16_t>((500 * (i + 1)) + port);
      span.front() = sentinel;
      span.back() = static_cast<std::int16_t>(-sentinel);
    }
    capture_handles.push_back(std::move(handle));
  }

  // Capture pool is exhausted -> NoFreeSlab.
  const auto exhausted_capture = pool.acquire_capture();
  REQUIRE_FALSE(exhausted_capture.has_value());
  REQUIRE(exhausted_capture.error().code == AcquisitionErrorCode::NoFreeSlab);
  REQUIRE(pool.free_capture_slabs() == 0U);
  REQUIRE(pool.pinned_capture_slabs() == kCaptureCount);

  // Preview pool remains completely isolated and available.
  std::vector<SlabHandle> preview_handles;
  preview_handles.reserve(kPreviewCount);
  for (std::size_t i = 0; i < kPreviewCount; ++i) {
    auto handle_res = pool.acquire_preview();
    REQUIRE(handle_res.has_value());
    SlabHandle handle = std::move(*handle_res);
    REQUIRE(handle.kind() == SlabKind::Preview);
    for (std::size_t ch = 0; ch < kAnalogChannelCount; ++ch) {
      const auto span = handle.analog_span(ch);
      REQUIRE((reinterpret_cast<std::uintptr_t>(span.data()) % 64U) == 0U);
      span.front() = static_cast<std::int16_t>(2000 + (i * 10) + ch);
    }
    for (std::size_t port = 0; port < kDigitalPortCount; ++port) {
      const auto span = handle.digital_span(port);
      REQUIRE((reinterpret_cast<std::uintptr_t>(span.data()) % 64U) == 0U);
      span.front() = static_cast<std::int16_t>(3000 + (i * 10) + port);
    }
    preview_handles.push_back(std::move(handle));
  }

  // Preview pool exhausted -> NoFreeSlab.
  const auto exhausted_preview = pool.acquire_preview();
  REQUIRE_FALSE(exhausted_preview.has_value());
  REQUIRE(exhausted_preview.error().code == AcquisitionErrorCode::NoFreeSlab);

  // Verify capture sentinel data was untouched by preview writes.
  for (std::size_t i = 0; i < kCaptureCount; ++i) {
    for (std::size_t ch = 0; ch < kAnalogChannelCount; ++ch) {
      const auto expected = static_cast<std::int16_t>((100 * (i + 1)) + ch);
      REQUIRE(capture_handles[i].const_analog_span(ch).front() == expected);
      REQUIRE(capture_handles[i].const_analog_span(ch).back() ==
              static_cast<std::int16_t>(-expected));
    }
  }

  // Test ref-counted pinning across copies, moves, and CaptureViewRef.
  {
    SlabHandle pinned_copy = capture_handles[0];
    REQUIRE(pinned_copy.use_count() == 2U);

    SampleMetadata meta;
    meta.capture_id = "cap-ref-test";
    meta.num_samples = 512;
    meta.sample_rate_hz = 10'000'000.0;
    meta.sample_interval_ns = 100.0;
    meta.analog_scales = {
        ChannelScale{.channel = kChannelA, .volts_per_count = 1.0 / 1000.0}};
    meta.enabled_digital_ports = {kDigitalPort0};

    CaptureViewRef view = CaptureViewRef::from_slab(pinned_copy, meta);
    REQUIRE(view.valid());
    REQUIRE(view.is_in_ram());
    REQUIRE(pinned_copy.use_count() == 3U);
    REQUIRE(view.analog_span(kChannelA).size() == 512U);
    REQUIRE(view.analog_span(kChannelB).empty());
    REQUIRE(view.digital_span(kDigitalPort0).size() == 512U);
    REQUIRE(view.digital_span(kDigitalPort1).empty());

    // Dropping original capture handles frees slots 1..3, while slot 0 remains
    // pinned until pinned_copy and view drop.
    capture_handles.clear();
    REQUIRE(pool.free_capture_slabs() == kCaptureCount - 1U);
    REQUIRE(pool.pinned_capture_slabs() == 1U);
    REQUIRE(pinned_copy.use_count() == 2U);

    // Zero-copy bridge to hardware::CaptureBufferTarget.
    const auto hw_target = to_hardware_capture_buffer_target(pinned_copy, 256U);
    REQUIRE(hw_target.analog[0].size() == 256U);
    REQUIRE(hw_target.analog[0].data() == pinned_copy.analog_span(0).data());
    REQUIRE(hw_target.digital[1].size() == 256U);
    REQUIRE(hw_target.digital[1].data() == pinned_copy.digital_span(1).data());

    // Releasing preview handles leaves capture slot 0 unaffected.
    preview_handles.clear();
    REQUIRE(pool.free_preview_slabs() == kPreviewCount);
    REQUIRE(pool.pinned_capture_slabs() == 1U);
  }

  // Last references dropped -> all slots returned cleanly.
  REQUIRE(pool.free_preview_slabs() == kPreviewCount);
  REQUIRE(pool.free_capture_slabs() == kCaptureCount);
  REQUIRE(pool.pinned_preview_slabs() == 0U);
  REQUIRE(pool.pinned_capture_slabs() == 0U);
}

TEST_CASE(
    "SlabPool hot-path acquire, copy, move, target bridge, and release perform "
    "zero heap allocations",
    "[acquisition][slab_pool][zero_alloc]") {
  auto pool_res = SlabPool::create(SlabPoolConfig{
      .max_samples_per_capture = 2048,
      .preview_slab_count = 2,
      .capture_ring_slabs = 2,
  });
  REQUIRE(pool_res.has_value());
  auto& pool = *pool_res.value();

  {
    const ScopedAllocGuard guard;

    for (int iter = 0; iter < 64; ++iter) {
      auto p1 = pool.acquire_preview();
      auto p2 = pool.acquire_preview();
      auto p3 = pool.acquire_preview();  // NoFreeSlab (SSO error)
      auto c1 = pool.acquire_capture();
      auto c2 = pool.acquire_capture();
      auto c3 = pool.acquire_capture();  // NoFreeSlab (SSO error)

      if (p1 && p2 && !p3 && c1 && c2 && !c3) {
        SlabHandle copy = *c1;
        SlabHandle moved = std::move(copy);
        const auto target = to_hardware_capture_buffer_target(moved, 1024U);
        target.analog[0][0] = static_cast<std::int16_t>(iter);
        target.digital[0][0] = static_cast<std::int16_t>(iter & 0xFF);
        moved.reset();
      }
    }

    REQUIRE(guard.count() == 0U);
  }

  REQUIRE(pool.free_preview_slabs() == 2U);
  REQUIRE(pool.free_capture_slabs() == 2U);
}

TEST_CASE("SlabPool concurrent multi-thread acquire/copy/release stress test",
          "[acquisition][slab_pool][concurrency]") {
  auto pool_res = SlabPool::create(SlabPoolConfig{
      .max_samples_per_capture = 512,
      .preview_slab_count = 2,
      .capture_ring_slabs = 4,
  });
  REQUIRE(pool_res.has_value());
  auto& pool = *pool_res.value();

  constexpr int kThreads = 8;
  constexpr int kIterations = 400;
  std::atomic<std::size_t> successful_acquires{0};
  std::atomic<std::size_t> no_free_slab_hits{0};

  std::vector<std::thread> workers;
  workers.reserve(kThreads);
  for (int t = 0; t < kThreads; ++t) {
    workers.emplace_back([&, t]() {
      for (int i = 0; i < kIterations; ++i) {
        const bool want_preview = ((t + i) % 3 == 0);
        auto res =
            want_preview ? pool.acquire_preview() : pool.acquire_capture();
        if (!res.has_value()) {
          if (res.error().code == AcquisitionErrorCode::NoFreeSlab) {
            no_free_slab_hits.fetch_add(1U, std::memory_order_relaxed);
          }
          std::this_thread::yield();
          continue;
        }
        successful_acquires.fetch_add(1U, std::memory_order_relaxed);

        SlabHandle h1 = std::move(*res);
        SlabHandle h2 = h1;
        const auto span = h1.analog_span(static_cast<std::size_t>(t % 4));
        const auto val = static_cast<std::int16_t>((t * 17) ^ i);
        span[0] = val;
        span[span.size() - 1U] = val;
        h1.reset();
        // h2 still owns the slab -> read remains race-free.
        if (h2.const_analog_span(static_cast<std::size_t>(t % 4))[0] != val) {
          std::abort();
        }
      }
    });
  }

  for (auto& w : workers) {
    w.join();
  }

  REQUIRE(successful_acquires.load() > 0U);
  REQUIRE(pool.free_preview_slabs() == 2U);
  REQUIRE(pool.free_capture_slabs() == 4U);
  REQUIRE(pool.pinned_preview_slabs() == 0U);
  REQUIRE(pool.pinned_capture_slabs() == 0U);
}

TEST_CASE(
    "LogicSource decodes MSO digital pins D0..D7 (PORT0) and D8..D15 (PORT1)",
    "[acquisition][logic_source]") {
  // PORT0 bits: D0 toggles every sample, D7 toggles at indices 2 and 5.
  const std::array<std::int16_t, 7> port0 = {
      0x0000,  // D0=0, D7=0
      0x0001,  // D0=1, D7=0
      0x0080,  // D0=0, D7=1
      0x0081,  // D0=1, D7=1
      0x0080,  // D0=0, D7=1
      0x0001,  // D0=1, D7=0
      0x0001,  // D0=1, D7=0
  };
  // PORT1 bits: D8 (bit 0) and D15 (bit 7).
  const std::array<std::int16_t, 7> port1 = {
      0x0080,  // D8=0, D15=1
      0x0081,  // D8=1, D15=1
      0x0001,  // D8=1, D15=0
      0x0000,  // D8=0, D15=0
      0x0080,  // D8=0, D15=1
      0x0081,  // D8=1, D15=1
      0x0000,  // D8=0, D15=0
  };

  constexpr std::int64_t kStartNs = -200;
  constexpr double kIntervalNs = 100.0;

  auto d7_res =
      LogicSource::from_digital_ports(port0, port1, 7, kStartNs, kIntervalNs);
  REQUIRE(d7_res.has_value());
  auto d7 = *d7_res;
  REQUIRE(d7.kind() == LogicSourceKind::DigitalPin);
  REQUIRE(d7.sample_count() == 7U);
  REQUIRE_FALSE(d7.initial_level());
  REQUIRE_FALSE(d7.level_at(0));
  REQUIRE(d7.level_at(2));
  REQUIRE(d7.level_at(4));
  REQUIRE_FALSE(d7.level_at(5));
  REQUIRE_FALSE(d7.level_at(99));  // out-of-bounds safely returns false

  std::vector<LogicEdge> d7_edges;
  LogicEdge edge;
  while (d7.next_edge(edge)) {
    d7_edges.push_back(edge);
  }
  REQUIRE(d7_edges ==
          std::vector<LogicEdge>{
              {.sample_index = 2, .timestamp_ns = 0, .rising = true},
              {.sample_index = 5, .timestamp_ns = 300, .rising = false},
          });

  // Reset cursor replays identical edges.
  d7.reset_cursor();
  REQUIRE(d7.next_edge(edge));
  REQUIRE(edge ==
          LogicEdge{.sample_index = 2, .timestamp_ns = 0, .rising = true});

  // D15 reads PORT1 bit 7.
  auto d15_res =
      LogicSource::from_digital_ports(port0, port1, 15, kStartNs, kIntervalNs);
  REQUIRE(d15_res.has_value());
  auto d15 = *d15_res;
  REQUIRE(d15.initial_level());

  std::vector<LogicEdge> d15_edges;
  d15.for_each_edge([&](LogicEdge e) { d15_edges.push_back(e); });
  REQUIRE(d15_edges ==
          std::vector<LogicEdge>{
              {.sample_index = 2, .timestamp_ns = 0, .rising = false},
              {.sample_index = 4, .timestamp_ns = 200, .rising = true},
              {.sample_index = 6, .timestamp_ns = 400, .rising = false},
          });

  // Early-stopping bool callback in for_each_edge.
  std::size_t seen = 0;
  d15.for_each_edge([&](LogicEdge /*e*/) -> bool {
    ++seen;
    return seen < 2U;
  });
  REQUIRE(seen == 2U);
}

TEST_CASE(
    "LogicSource software Schmitt trigger handles hysteresis, scaling, "
    "inverted gain, and exact integer thresholds",
    "[acquisition][logic_source][schmitt]") {
  // 10x probe with offset: 1 mV per count * 10x = 0.01 V/count, offset = 0.5 V.
  // v_low = 1.0 V -> raw = 50; v_high = 2.0 V -> raw = 150.
  const ChannelScale scale_10x{
      .channel = kChannelA,
      .volts_per_count = 0.01,
      .offset_volts = 0.5,
      .range_mv = 2000,
      .probe_attenuation = 10,
      .coupling = SignalCoupling::Dc,
  };

  // Waveform with deadband noise (between 1.0V and 2.0V) that MUST NOT toggle:
  // idx 0: raw=0   (0.50V) -> initial LOW
  // idx 1: raw=60  (1.10V) -> deadband, stays LOW
  // idx 2: raw=149 (1.99V) -> just below v_high, stays LOW
  // idx 3: raw=150 (2.00V) -> EXACT v_high -> RISING edge
  // idx 4: raw=140 (1.90V) -> deadband, stays HIGH
  // idx 5: raw=51  (1.01V) -> just above v_low, stays HIGH
  // idx 6: raw=149 (1.99V) -> deadband oscillation, stays HIGH
  // idx 7: raw=50  (1.00V) -> EXACT v_low -> FALLING edge
  // idx 8: raw=120 (1.70V) -> deadband, stays LOW
  // idx 9: raw=200 (2.50V) -> above v_high -> RISING edge
  const std::array<std::int16_t, 10> samples = {0,  60,  149, 150, 140,
                                                51, 149, 50,  120, 200};

  auto src_res =
      LogicSource::from_analog_raw(samples, scale_10x, 1.0, 2.0, 1000, 10.0);
  REQUIRE(src_res.has_value());
  auto src = *src_res;

  REQUIRE(src.kind() == LogicSourceKind::AnalogSchmitt);
  REQUIRE_FALSE(src.is_scale_inverted());
  REQUIRE(src.raw_low_threshold() == 50);
  REQUIRE(src.raw_high_threshold() == 150);
  REQUIRE_FALSE(src.initial_level());

  std::vector<LogicEdge> edges;
  src.for_each_edge([&](LogicEdge e) { edges.push_back(e); });
  REQUIRE(edges ==
          std::vector<LogicEdge>{
              {.sample_index = 3, .timestamp_ns = 1030, .rising = true},
              {.sample_index = 7, .timestamp_ns = 1070, .rising = false},
              {.sample_index = 9, .timestamp_ns = 1090, .rising = true},
          });

  // Verify level_at matches both forward and backward random access.
  const std::array<bool, 10> expected_levels = {
      false, false, false, true, true, true, true, false, false, true};
  for (std::size_t i = 0; i < expected_levels.size(); ++i) {
    REQUIRE(src.level_at(i) == expected_levels[i]);
  }
  for (std::size_t i = expected_levels.size(); i > 0; --i) {
    REQUIRE(src.level_at(i - 1U) == expected_levels[i - 1U]);
  }

  // Exhaustive bit-exact proof over all 65,536 int16_t values for BOTH
  // positive (100x probe + tricky rational slope) and negative/inverted scale!
  const std::array<ChannelScale, 2> test_scales = {
      ChannelScale{
          .channel = kChannelB,
          .volts_per_count = (200.0 / 32512.0),  // 2V range, 100x probe
          .offset_volts = -3.7,
          .probe_attenuation = 100,
      },
      ChannelScale{
          .channel = kChannelC,
          .volts_per_count = -(5.0 / 32512.0),  // inverted gain
          .offset_volts = 1.25,
          .probe_attenuation = 1,
      },
  };

  for (const auto& s : test_scales) {
    const double v_lo = -0.33;
    const double v_hi = 2.17;
    auto exact_res = LogicSource::from_analog_raw({}, s, v_lo, v_hi);
    REQUIRE(exact_res.has_value());
    const auto& exact = *exact_res;
    const std::int32_t low_c = exact.raw_low_threshold();
    const std::int32_t high_c = exact.raw_high_threshold();
    for (std::int32_t raw = -32768; raw <= 32767; ++raw) {
      const double v = s.raw_to_volts(static_cast<std::int16_t>(raw));
      if (!exact.is_scale_inverted()) {
        REQUIRE((raw >= high_c) == (v >= v_hi));
        REQUIRE((raw <= low_c) == (v <= v_lo));
      } else {
        REQUIRE((raw <= high_c) == (v >= v_hi));
        REQUIRE((raw >= low_c) == (v <= v_lo));
      }
    }
  }

  // Inverted scale waveform test.
  const ChannelScale inverted_scale{
      .channel = kChannelC,
      .volts_per_count = -0.01,
      .offset_volts = 3.0,
  };
  // raw=250 -> 0.5V (LOW), raw=150 -> 1.5V (deadband), raw=100 -> 2.0V (HIGH),
  // raw=199 -> 1.01V (deadband), raw=200 -> 1.0V (LOW).
  const std::array<std::int16_t, 5> inv_samples = {250, 150, 100, 199, 200};
  auto inv_res =
      LogicSource::from_analog_raw(inv_samples, inverted_scale, 1.0, 2.0);
  REQUIRE(inv_res.has_value());
  REQUIRE(inv_res->is_scale_inverted());
  std::vector<LogicEdge> inv_edges;
  inv_res->for_each_edge([&](LogicEdge e) { inv_edges.push_back(e); });
  REQUIRE(inv_edges ==
          std::vector<LogicEdge>{
              {.sample_index = 2, .timestamp_ns = 2, .rising = true},
              {.sample_index = 4, .timestamp_ns = 4, .rising = false},
          });

  // Float Schmitt trigger with hysteresis + NaN immunity.
  const float kNaN = std::numeric_limits<float>::quiet_NaN();
  const std::array<float, 9> float_samples = {0.2F,  1.2F, 1.95F, 2.0F, kNaN,
                                              1.05F, 1.9F, 0.8F,  2.5F};
  auto flt_res =
      LogicSource::from_analog_float(float_samples, 0.8, 2.0, -50, 25.0);
  REQUIRE(flt_res.has_value());
  std::vector<LogicEdge> flt_edges;
  LogicEdge e;
  while (flt_res->next_edge(e)) {
    flt_edges.push_back(e);
  }
  REQUIRE(flt_edges ==
          std::vector<LogicEdge>{
              {.sample_index = 3, .timestamp_ns = 25, .rising = true},
              {.sample_index = 7, .timestamp_ns = 125, .rising = false},
              {.sample_index = 8, .timestamp_ns = 150, .rising = true},
          });
}

TEST_CASE(
    "LogicSource handles empty/constant inputs, invalid specs, CaptureViewRef, "
    "and zero-alloc iteration",
    "[acquisition][logic_source][zero_alloc]") {
  // Empty and single-sample spans produce zero edges.
  auto empty_dig = LogicSource::from_digital_port({}, 0);
  REQUIRE(empty_dig.has_value());
  REQUIRE(empty_dig->empty());
  REQUIRE_FALSE(empty_dig->initial_level());
  LogicEdge edge;
  REQUIRE_FALSE(empty_dig->next_edge(edge));

  const std::array<float, 1> single_flt = {3.3F};
  auto single_res = LogicSource::from_analog_float(single_flt, 0.8, 2.0);
  REQUIRE(single_res.has_value());
  REQUIRE(single_res->initial_level());
  REQUIRE(single_res->level_at(0));
  REQUIRE_FALSE(single_res->next_edge(edge));

  // Constant signal produces zero edges.
  const std::array<float, 8> constant_flt = {1.5F, 1.5F, 1.5F, 1.5F,
                                             1.5F, 1.5F, 1.5F, 1.5F};
  auto const_res = LogicSource::from_analog_float(constant_flt, 0.8, 2.0);
  REQUIRE(const_res.has_value());
  REQUIRE_FALSE(const_res->next_edge(edge));

  // Invalid specs fail with explicit domain errors.
  const double kNaN = std::numeric_limits<double>::quiet_NaN();
  const double kInf = std::numeric_limits<double>::infinity();
  const ChannelScale valid_scale{
      .channel = kChannelA, .volts_per_count = 0.001, .offset_volts = 0.0};

  auto bad_pin = LogicSource::from_digital_port({}, 16);
  REQUIRE_FALSE(bad_pin.has_value());
  REQUIRE(bad_pin.error().code == AcquisitionErrorCode::InvalidChannel);

  auto bad_ch = LogicSource::from_analog_raw(
      {}, ChannelScale{.channel = 4, .volts_per_count = 0.001}, 0.8, 2.0);
  REQUIRE_FALSE(bad_ch.has_value());
  REQUIRE(bad_ch.error().code == AcquisitionErrorCode::InvalidChannel);

  auto zero_gain = LogicSource::from_analog_raw(
      {}, ChannelScale{.channel = kChannelA, .volts_per_count = 0.0}, 0.8, 2.0);
  REQUIRE_FALSE(zero_gain.has_value());
  REQUIRE(zero_gain.error().code == AcquisitionErrorCode::InvalidChannel);

  auto equal_thresh = LogicSource::from_analog_raw({}, valid_scale, 1.5, 1.5);
  REQUIRE_FALSE(equal_thresh.has_value());
  REQUIRE(equal_thresh.error().code == AcquisitionErrorCode::InvalidViewport);

  auto inverted_thresh = LogicSource::from_analog_float({}, 2.0, 1.0);
  REQUIRE_FALSE(inverted_thresh.has_value());
  REQUIRE(inverted_thresh.error().code ==
          AcquisitionErrorCode::InvalidViewport);

  auto nan_thresh = LogicSource::from_analog_float({}, kNaN, 2.0);
  REQUIRE_FALSE(nan_thresh.has_value());
  REQUIRE(nan_thresh.error().code == AcquisitionErrorCode::InvalidViewport);

  auto inf_thresh = LogicSource::from_analog_raw({}, valid_scale, 0.8, kInf);
  REQUIRE_FALSE(inf_thresh.has_value());
  REQUIRE(inf_thresh.error().code == AcquisitionErrorCode::InvalidViewport);

  auto bad_interval = LogicSource::from_digital_port({}, 0, 0, 0.0);
  REQUIRE_FALSE(bad_interval.has_value());
  REQUIRE(bad_interval.error().code == AcquisitionErrorCode::InvalidViewport);

  // Unified CaptureViewRef resolution + zero-alloc edge iteration proof.
  auto pool_res = SlabPool::create(SlabPoolConfig{
      .max_samples_per_capture = 256,
      .preview_slab_count = 2,
      .capture_ring_slabs = 2,
  });
  REQUIRE(pool_res.has_value());
  auto slab_res = pool_res.value()->acquire_capture();
  REQUIRE(slab_res.has_value());

  auto analog_a = slab_res->analog_span(kChannelA);
  auto port1 = slab_res->digital_span(kDigitalPort1);
  for (std::size_t i = 0; i < 64U; ++i) {
    analog_a[i] = ((i / 8U) % 2U == 0U) ? 0 : 3000;
    port1[i] = ((i / 4U) % 2U == 0U) ? 0x0000 : 0x0004;  // D10 = PORT1 bit 2
  }

  SampleMetadata meta;
  meta.capture_id = "cap-logic-view";
  meta.num_samples = 64;
  meta.sample_rate_hz = 100'000'000.0;
  meta.sample_interval_ns = 10.0;
  meta.t_start_ns = 0;
  meta.t_end_ns = 630;
  meta.analog_scales = {valid_scale};
  meta.enabled_digital_ports = {kDigitalPort1};

  CaptureViewRef view = CaptureViewRef::from_slab(std::move(*slab_res), meta);

  // Disabled channel/port rejected via CaptureViewRef.
  auto missing_port0 = LogicSource::from_capture_view(
      view,
      LogicSourceSpec{.kind = LogicSourceKind::DigitalPin, .digital_pin = 0});
  REQUIRE_FALSE(missing_port0.has_value());
  REQUIRE(missing_port0.error().code == AcquisitionErrorCode::InvalidChannel);

  auto missing_ch_b = LogicSource::from_capture_view(
      view, LogicSourceSpec{.kind = LogicSourceKind::AnalogSchmitt,
                            .analog_channel = kChannelB,
                            .v_low = 0.8,
                            .v_high = 2.0});
  REQUIRE_FALSE(missing_ch_b.has_value());
  REQUIRE(missing_ch_b.error().code == AcquisitionErrorCode::InvalidChannel);

  // Valid CaptureViewRef sources + strict 0-alloc proof across construction &
  // edge iteration.
  std::size_t analog_edge_count = 0;
  std::size_t digital_edge_count = 0;
  {
    const ScopedAllocGuard guard;

    auto a_src = LogicSource::from_capture_view(
        view, LogicSourceSpec{.kind = LogicSourceKind::AnalogSchmitt,
                              .analog_channel = kChannelA,
                              .v_low = 0.8,
                              .v_high = 2.0});
    auto d_src = LogicSource::from_capture_view(
        view, LogicSourceSpec{.kind = LogicSourceKind::DigitalPin,
                              .digital_pin = 10});

    if (a_src && d_src) {
      a_src->for_each_edge([&](LogicEdge /*e*/) { ++analog_edge_count; });
      LogicEdge next{};
      while (d_src->next_edge(next)) {
        ++digital_edge_count;
      }
      d_src->reset_cursor();
      (void)a_src->level_at(32);
      (void)d_src->level_at(32);
    }

    REQUIRE(guard.count() == 0U);
  }
  REQUIRE(analog_edge_count == 7U);
  REQUIRE(digital_edge_count == 15U);
}

TEST_CASE("SlabPool takes up memory only as slabs are written",
          "[acquisition][slab_pool]") {
  const auto resident_bytes = []() {
    std::ifstream statm("/proc/self/statm");
    std::size_t total = 0;
    std::size_t resident = 0;
    statm >> total >> resident;
    return resident * static_cast<std::size_t>(::sysconf(_SC_PAGESIZE));
  };
  constexpr std::size_t kMiB = 1'048'576;
  const std::size_t before = resident_bytes();
  // 6 slabs x 6 planes x 2 MiB = 72 MiB.
  auto pool = SlabPool::create({.max_samples_per_capture = kMiB,
                                .preview_slab_count = 2,
                                .capture_ring_slabs = 4});
  REQUIRE(pool.has_value());
  CHECK(resident_bytes() < before + (16U * kMiB));
  auto slab = (*pool)->acquire_capture();
  REQUIRE(slab.has_value());
  const auto plane = slab->analog_span(0);
  CHECK(std::ranges::all_of(plane, [](std::int16_t v) { return v == 0; }));
}
