#ifndef SCOPE_LAB_DETAILS_SYSTEMS_ACQUISITION_SLAB_POOL_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_ACQUISITION_SLAB_POOL_H_

#include <systems/acquisition/acquisition_types.h>
#include <systems/hardware/hardware_types.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

namespace ws::systems::acquisition::detail {

struct SlabPoolConfig {
  std::size_t max_samples_per_capture = 4'000'000;
  std::size_t preview_slab_count = 2;
  std::size_t capture_ring_slabs = 8;

  [[nodiscard]] bool operator==(const SlabPoolConfig&) const = default;
};

// Pre-allocated, 64-byte-aligned SoA mixed-signal buffer pool with strictly
// isolated preview and capture slab pools. Performs zero heap allocations
// post-construction across acquire, copy, move, pin, unpin, and release.
//
// Lifetime invariant: all SlabHandle instances acquired from a SlabPool MUST
// be destroyed (or reset) before the owning SlabPool is destroyed.
class SlabPool final {
 public:
  static constexpr std::size_t kMinPreviewSlabs = 2;
  static constexpr std::size_t kMinCaptureSlabs = 2;
  static constexpr std::size_t kPlanesPerSlab =
      kAnalogChannelCount + kDigitalPortCount;

  [[nodiscard]] static AcquisitionResult<std::unique_ptr<SlabPool>> create(
      SlabPoolConfig config);

  ~SlabPool();

  SlabPool(const SlabPool&) = delete;
  SlabPool& operator=(const SlabPool&) = delete;
  SlabPool(SlabPool&&) = delete;
  SlabPool& operator=(SlabPool&&) = delete;

  // Acquires a free preview slab or returns AcquisitionErrorCode::NoFreeSlab.
  [[nodiscard]] AcquisitionResult<SlabHandle> acquire_preview();

  // Acquires a free capture slab or returns AcquisitionErrorCode::NoFreeSlab.
  [[nodiscard]] AcquisitionResult<SlabHandle> acquire_capture();

  [[nodiscard]] std::size_t capacity_samples() const noexcept {
    return capacity_samples_;
  }

  [[nodiscard]] std::size_t plane_stride_samples() const noexcept {
    return plane_stride_samples_;
  }

  [[nodiscard]] std::size_t preview_slab_count() const noexcept {
    return preview_slab_count_;
  }

  [[nodiscard]] std::size_t capture_ring_slabs() const noexcept {
    return capture_ring_slabs_;
  }

  [[nodiscard]] std::size_t total_backing_bytes() const noexcept {
    return total_backing_bytes_;
  }

  [[nodiscard]] std::size_t free_preview_slabs() const noexcept;
  [[nodiscard]] std::size_t free_capture_slabs() const noexcept;
  [[nodiscard]] std::size_t pinned_preview_slabs() const noexcept;
  [[nodiscard]] std::size_t pinned_capture_slabs() const noexcept;

 private:
  SlabPool(std::size_t preview_count, std::size_t capture_count)
      : preview_blocks_(preview_count), capture_blocks_(capture_count) {}

  static void on_slab_released(SlabControlBlock* block) noexcept;
  void release_slot(SlabKind kind, std::uint32_t slot_index) noexcept;

  std::size_t capacity_samples_ = 0;
  std::size_t plane_stride_samples_ = 0;
  std::size_t preview_slab_count_ = 0;
  std::size_t capture_ring_slabs_ = 0;
  std::size_t total_backing_bytes_ = 0;

  std::int16_t* backing_storage_ = nullptr;
  std::vector<SlabControlBlock> preview_blocks_;
  std::vector<SlabControlBlock> capture_blocks_;

  mutable std::mutex preview_mutex_;
  std::vector<std::uint32_t> preview_free_indices_;

  mutable std::mutex capture_mutex_;
  std::vector<std::uint32_t> capture_free_indices_;
};

// Zero-copy bridge from a pinned SlabHandle into HardwareSystem's
// ExecuteBlockCapture buffer target.
[[nodiscard]] inline ws::systems::hardware::CaptureBufferTarget
to_hardware_capture_buffer_target(const SlabHandle& handle,
                                  std::size_t num_samples) noexcept {
  return handle
      .as_capture_buffer_target<ws::systems::hardware::CaptureBufferTarget>(
          num_samples);
}

}  // namespace ws::systems::acquisition::detail

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_ACQUISITION_SLAB_POOL_H_
