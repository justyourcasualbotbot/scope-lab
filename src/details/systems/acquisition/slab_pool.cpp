#include "details/systems/acquisition/slab_pool.h"

#include <sys/mman.h>

#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <memory>
#include <mutex>
#include <utility>

namespace ws::systems::acquisition::detail {

namespace {

constexpr std::size_t kSamplesPerAlignmentUnit =
    kSlabAlignmentBytes / sizeof(std::int16_t);
static_assert(kSlabAlignmentBytes % sizeof(std::int16_t) == 0);
static_assert(kSamplesPerAlignmentUnit == 32);

[[nodiscard]] bool checked_mul(std::size_t a, std::size_t b,
                               std::size_t& out) noexcept {
  if (a != 0U && b > (std::numeric_limits<std::size_t>::max() / a)) {
    return false;
  }
  out = a * b;
  return true;
}

[[nodiscard]] bool checked_add(std::size_t a, std::size_t b,
                               std::size_t& out) noexcept {
  if (b > (std::numeric_limits<std::size_t>::max() - a)) {
    return false;
  }
  out = a + b;
  return true;
}

[[nodiscard]] AcquisitionError make_pool_error(AcquisitionErrorCode code,
                                               const char* message) {
  return ws::make_error(code, std::string(message), std::string("acquisition"));
}

}  // namespace

AcquisitionResult<std::unique_ptr<SlabPool>> SlabPool::create(
    SlabPoolConfig config) {
  if (config.max_samples_per_capture == 0U) {
    return std::unexpected(
        make_pool_error(AcquisitionErrorCode::SampleLimitExceeded,
                        "max_samples_per_capture must be >= 1"));
  }
  if (config.preview_slab_count < kMinPreviewSlabs) {
    return std::unexpected(
        make_pool_error(AcquisitionErrorCode::SampleLimitExceeded,
                        "preview_slab_count must be >= 2"));
  }
  if (config.capture_ring_slabs < kMinCaptureSlabs) {
    return std::unexpected(
        make_pool_error(AcquisitionErrorCode::SampleLimitExceeded,
                        "capture_ring_slabs must be >= 2"));
  }

  std::size_t padded_numerator = 0;
  if (!checked_add(config.max_samples_per_capture,
                   kSamplesPerAlignmentUnit - 1U, padded_numerator)) {
    return std::unexpected(
        make_pool_error(AcquisitionErrorCode::SampleLimitExceeded,
                        "slab sample stride overflow"));
  }
  const std::size_t plane_stride_samples =
      (padded_numerator / kSamplesPerAlignmentUnit) * kSamplesPerAlignmentUnit;

  std::size_t slab_stride_samples = 0;
  std::size_t total_slabs = 0;
  std::size_t total_samples = 0;
  std::size_t total_bytes = 0;
  if (!checked_mul(plane_stride_samples, kPlanesPerSlab, slab_stride_samples) ||
      !checked_add(config.preview_slab_count, config.capture_ring_slabs,
                   total_slabs) ||
      !checked_mul(slab_stride_samples, total_slabs, total_samples) ||
      !checked_mul(total_samples, sizeof(std::int16_t), total_bytes) ||
      total_bytes == 0U) {
    return std::unexpected(
        make_pool_error(AcquisitionErrorCode::SampleLimitExceeded,
                        "slab pool allocation size overflow"));
  }

  if (config.preview_slab_count > std::numeric_limits<std::uint32_t>::max() ||
      config.capture_ring_slabs > std::numeric_limits<std::uint32_t>::max()) {
    return std::unexpected(
        make_pool_error(AcquisitionErrorCode::SampleLimitExceeded,
                        "slab count exceeds uint32_t index limit"));
  }

  // Anonymous pages read as zero and take up memory only once written, so an
  // idle pool costs address space, not RAM.
  void* raw_mem = ::mmap(nullptr, total_bytes, PROT_READ | PROT_WRITE,
                         MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (raw_mem == MAP_FAILED) {
    return std::unexpected(
        make_pool_error(AcquisitionErrorCode::SampleLimitExceeded,
                        "failed to allocate aligned slab backing storage"));
  }
  struct MappingGuard {
    void* ptr = nullptr;
    std::size_t length = 0;
    ~MappingGuard() {
      if (ptr != nullptr) {
        ::munmap(ptr, length);
      }
    }
  } raw_guard{.ptr = raw_mem, .length = total_bytes};

  std::unique_ptr<SlabPool> pool(
      new SlabPool(config.preview_slab_count, config.capture_ring_slabs));
  pool->capacity_samples_ = config.max_samples_per_capture;
  pool->plane_stride_samples_ = plane_stride_samples;
  pool->preview_slab_count_ = config.preview_slab_count;
  pool->capture_ring_slabs_ = config.capture_ring_slabs;
  pool->total_backing_bytes_ = total_bytes;
  pool->backing_storage_ =
      static_cast<std::int16_t*>(std::exchange(raw_guard.ptr, nullptr));

  auto init_block = [&](SlabControlBlock& block, SlabKind kind,
                        std::uint32_t slot_index, std::size_t global_slab_idx) {
    block.ref_count.store(0U, std::memory_order_relaxed);
    block.kind = kind;
    block.slot_index = slot_index;
    block.capacity_samples = config.max_samples_per_capture;
    block.owner = pool.get();
    block.release_fn = &SlabPool::on_slab_released;

    std::int16_t* slab_base =
        pool->backing_storage_ + (global_slab_idx * slab_stride_samples);
    for (std::size_t ch = 0; ch < kAnalogChannelCount; ++ch) {
      block.analog_ptrs[ch] = slab_base + (ch * plane_stride_samples);
    }
    for (std::size_t port = 0; port < kDigitalPortCount; ++port) {
      block.digital_ptrs[port] =
          slab_base + ((kAnalogChannelCount + port) * plane_stride_samples);
    }
  };

  pool->preview_free_indices_.reserve(config.preview_slab_count);
  for (std::size_t i = 0; i < config.preview_slab_count; ++i) {
    init_block(pool->preview_blocks_[i], SlabKind::Preview,
               static_cast<std::uint32_t>(i), i);
  }
  for (std::size_t i = config.preview_slab_count; i > 0; --i) {
    pool->preview_free_indices_.push_back(static_cast<std::uint32_t>(i - 1U));
  }

  pool->capture_free_indices_.reserve(config.capture_ring_slabs);
  for (std::size_t i = 0; i < config.capture_ring_slabs; ++i) {
    init_block(pool->capture_blocks_[i], SlabKind::Capture,
               static_cast<std::uint32_t>(i), config.preview_slab_count + i);
  }
  for (std::size_t i = config.capture_ring_slabs; i > 0; --i) {
    pool->capture_free_indices_.push_back(static_cast<std::uint32_t>(i - 1U));
  }

  return pool;
}

SlabPool::~SlabPool() {
  assert(pinned_preview_slabs() == 0U &&
         "SlabPool destroyed while preview SlabHandles are still pinned");
  assert(pinned_capture_slabs() == 0U &&
         "SlabPool destroyed while capture SlabHandles are still pinned");
  if (backing_storage_ != nullptr) {
    ::munmap(backing_storage_, total_backing_bytes_);
    backing_storage_ = nullptr;
  }
}

AcquisitionResult<SlabHandle> SlabPool::acquire_preview() {
  std::scoped_lock lock(preview_mutex_);
  if (preview_free_indices_.empty()) {
    return std::unexpected(
        make_pool_error(AcquisitionErrorCode::NoFreeSlab, "No free slab"));
  }
  const std::uint32_t slot = preview_free_indices_.back();
  preview_free_indices_.pop_back();
  SlabControlBlock& block = preview_blocks_[slot];
  block.ref_count.store(1U, std::memory_order_release);
  return SlabHandle::adopt(&block);
}

AcquisitionResult<SlabHandle> SlabPool::acquire_capture() {
  std::scoped_lock lock(capture_mutex_);
  if (capture_free_indices_.empty()) {
    return std::unexpected(
        make_pool_error(AcquisitionErrorCode::NoFreeSlab, "No free slab"));
  }
  const std::uint32_t slot = capture_free_indices_.back();
  capture_free_indices_.pop_back();
  SlabControlBlock& block = capture_blocks_[slot];
  block.ref_count.store(1U, std::memory_order_release);
  return SlabHandle::adopt(&block);
}

std::size_t SlabPool::free_preview_slabs() const noexcept {
  std::scoped_lock lock(preview_mutex_);
  return preview_free_indices_.size();
}

std::size_t SlabPool::free_capture_slabs() const noexcept {
  std::scoped_lock lock(capture_mutex_);
  return capture_free_indices_.size();
}

std::size_t SlabPool::pinned_preview_slabs() const noexcept {
  std::scoped_lock lock(preview_mutex_);
  return preview_slab_count_ - preview_free_indices_.size();
}

std::size_t SlabPool::pinned_capture_slabs() const noexcept {
  std::scoped_lock lock(capture_mutex_);
  return capture_ring_slabs_ - capture_free_indices_.size();
}

void SlabPool::on_slab_released(SlabControlBlock* block) noexcept {
  if (block == nullptr || block->owner == nullptr) {
    return;
  }
  auto* pool = static_cast<SlabPool*>(block->owner);
  pool->release_slot(block->kind, block->slot_index);
}

void SlabPool::release_slot(SlabKind kind, std::uint32_t slot_index) noexcept {
  if (kind == SlabKind::Preview) {
    std::scoped_lock lock(preview_mutex_);
    assert(slot_index < preview_slab_count_);
    assert(preview_free_indices_.size() < preview_slab_count_);
    preview_free_indices_.push_back(slot_index);
    return;
  }
  std::scoped_lock lock(capture_mutex_);
  assert(slot_index < capture_ring_slabs_);
  assert(capture_free_indices_.size() < capture_ring_slabs_);
  capture_free_indices_.push_back(slot_index);
}

}  // namespace ws::systems::acquisition::detail
