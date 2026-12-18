#ifndef SCOPE_LAB_DETAILS_SYSTEMS_ANALYSIS_FLOAT_SCRATCH_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_ANALYSIS_FLOAT_SCRATCH_H_

#include <systems/acquisition/acquisition_types.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <new>
#include <span>

namespace ws::systems::analysis::detail {

// Reusable 64-byte-aligned float scratch arena holding up to 4 analog slots
// (A..D). Materializes raw int16_t ADC samples into float voltages on demand
// using ChannelScale, retaining high-water-mark capacity across calls so
// subsequent invocations perform zero heap allocations.
class FloatScratchArena final {
 public:
  static constexpr std::size_t kSlotCount =
      ws::systems::acquisition::kAnalogChannelCount;
  static constexpr std::size_t kAlignmentBytes =
      ws::systems::acquisition::kSlabAlignmentBytes;
  static constexpr std::size_t kFloatsPerAlignmentUnit =
      kAlignmentBytes / sizeof(float);

  static_assert(kAlignmentBytes % sizeof(float) == 0);
  static_assert(kFloatsPerAlignmentUnit == 16);

  FloatScratchArena() noexcept = default;
  ~FloatScratchArena() = default;

  FloatScratchArena(const FloatScratchArena&) = delete;
  FloatScratchArena& operator=(const FloatScratchArena&) = delete;
  FloatScratchArena(FloatScratchArena&&) noexcept = default;
  FloatScratchArena& operator=(FloatScratchArena&&) noexcept = default;

  // Materializes raw int16_t samples into slot (0..3) using scale and returns
  // a read-only view over the 64-byte-aligned float buffer. Reuses existing
  // capacity without allocating once the slot's high-water mark is reached.
  [[nodiscard]] std::span<const float> materialize(
      std::uint8_t slot, std::span<const std::int16_t> raw,
      const ws::systems::acquisition::ChannelScale& scale) {
    if (slot >= kSlotCount) {
      return {};
    }
    SlotBuffer& buf = slots_[slot];
    buf.materialized = true;
    const std::size_t count = raw.size();
    if (count == 0U) {
      buf.size = 0U;
      return {};
    }

    ensure_capacity(buf, count);

    const double gain = scale.volts_per_count;
    const double offset = scale.offset_volts;
    const std::int16_t* src = raw.data();
    float* dst = buf.storage.get();
    for (std::size_t i = 0; i < count; ++i) {
      dst[i] =
          static_cast<float>((static_cast<double>(src[i]) * gain) + offset);
    }
    buf.size = count;
    return {dst, count};
  }

  // Resets active sizes to 0 while retaining allocated buffer capacities for
  // zero-allocation reuse across analysis calls.
  void clear_all() noexcept {
    for (auto& buf : slots_) {
      buf.size = 0U;
      buf.materialized = false;
    }
  }

  // Releases all backing memory (used during AnalysisSystem::stop()).
  void release_all() noexcept {
    for (auto& buf : slots_) {
      buf.storage.reset();
      buf.size = 0U;
      buf.capacity = 0U;
      buf.materialized = false;
    }
  }

  [[nodiscard]] bool is_materialized(std::uint8_t slot) const noexcept {
    if (slot >= kSlotCount) {
      return false;
    }
    return slots_[slot].materialized;
  }

  [[nodiscard]] std::span<const float> slot_span(
      std::uint8_t slot) const noexcept {
    if (slot >= kSlotCount || slots_[slot].size == 0U) {
      return {};
    }
    return {slots_[slot].storage.get(), slots_[slot].size};
  }

  [[nodiscard]] std::size_t slot_capacity(std::uint8_t slot) const noexcept {
    if (slot >= kSlotCount) {
      return 0U;
    }
    return slots_[slot].capacity;
  }

 private:
  struct AlignedFloatDeleter {
    void operator()(float* ptr) const noexcept {
      if (ptr != nullptr) {
        ::operator delete(static_cast<void*>(ptr),
                          std::align_val_t{kAlignmentBytes});
      }
    }
  };

  struct SlotBuffer {
    std::unique_ptr<float, AlignedFloatDeleter> storage;
    std::size_t size = 0;
    std::size_t capacity = 0;
    bool materialized = false;
  };

  static void ensure_capacity(SlotBuffer& buf, std::size_t required) {
    if (required <= buf.capacity) {
      return;
    }
    constexpr std::size_t kMaxFloats =
        std::numeric_limits<std::size_t>::max() / sizeof(float);
    if (required > kMaxFloats - (kFloatsPerAlignmentUnit - 1U)) {
      throw std::bad_alloc();
    }
    const std::size_t aligned_floats =
        ((required + kFloatsPerAlignmentUnit - 1U) / kFloatsPerAlignmentUnit) *
        kFloatsPerAlignmentUnit;
    void* mem = ::operator new(aligned_floats * sizeof(float),
                               std::align_val_t{kAlignmentBytes});
    buf.storage.reset(static_cast<float*>(mem));
    buf.capacity = aligned_floats;
  }

  std::array<SlotBuffer, kSlotCount> slots_{};
};

}  // namespace ws::systems::analysis::detail

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_ANALYSIS_FLOAT_SCRATCH_H_
