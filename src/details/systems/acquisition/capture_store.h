#ifndef SCOPE_LAB_DETAILS_SYSTEMS_ACQUISITION_CAPTURE_STORE_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_ACQUISITION_CAPTURE_STORE_H_

#include <systems/acquisition/acquisition_types.h>

#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <limits>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <vector>

namespace ws::systems::acquisition::detail {

inline constexpr std::array<char, 8> kSoaBinMagic = {'S', 'C', 'O', 'P',
                                                     'B', 'I', 'N', '1'};
inline constexpr std::uint32_t kSoaBinVersion = 1;
inline constexpr std::uint32_t kSoaBinHeaderSize = 64;
inline constexpr std::string_view kSoaBinFormatName = "soa_int16_le_v1";
inline constexpr std::string_view kSidecarSchemaVersion = "0.1.0";

// Fixed 64-byte little-endian on-disk header for soa_int16_le_v1 capture files.
// Every field is naturally aligned with zero implicit compiler padding so that
// a page-aligned mmap() places every subsequent 64B-strided sample plane on a
// 64-byte boundary for zero-copy SIMD re-decimation.
struct SoaBinHeader {
  std::array<char, 8> magic = kSoaBinMagic;
  std::uint32_t version = kSoaBinVersion;
  std::uint32_t header_size = kSoaBinHeaderSize;
  std::uint64_t num_samples = 0;
  std::uint64_t plane_stride_bytes = 0;
  std::uint32_t analog_channel_mask = 0;
  std::uint32_t digital_port_mask = 0;
  std::uint8_t resolution_bits = 12;
  std::array<std::uint8_t, 7> reserved{};
  std::uint64_t trigger_index = 0;
  std::array<std::uint8_t, 8> reserved_pad{};

  [[nodiscard]] bool operator==(const SoaBinHeader&) const = default;
};

static_assert(sizeof(SoaBinHeader) == kSoaBinHeaderSize);
static_assert(std::is_trivially_copyable_v<SoaBinHeader>);
static_assert(std::has_unique_object_representations_v<SoaBinHeader>);
static_assert(std::endian::native == std::endian::little,
              "soa_int16_le_v1 zero-copy mmap requires little-endian host");

// Computes the 64-byte-aligned byte stride for one int16_t sample plane.
// Returns 0 if num_samples == 0 or arithmetic would overflow uint64_t.
[[nodiscard]] constexpr std::uint64_t compute_plane_stride_bytes(
    std::uint64_t num_samples) noexcept {
  constexpr std::uint64_t kAlign = kSlabAlignmentBytes;
  constexpr std::uint64_t kMaxSamples =
      (std::numeric_limits<std::uint64_t>::max() - (kAlign - 1U)) /
      sizeof(std::int16_t);
  if (num_samples == 0U || num_samples > kMaxSamples) {
    return 0U;
  }
  const std::uint64_t raw_bytes = num_samples * sizeof(std::int16_t);
  return ((raw_bytes + kAlign - 1U) / kAlign) * kAlign;
}

void encode_soa_bin_header(const SoaBinHeader& header,
                           std::span<std::uint8_t, kSoaBinHeaderSize> out);

[[nodiscard]] SoaBinHeader decode_soa_bin_header(
    std::span<const std::uint8_t, kSoaBinHeaderSize> bytes) noexcept;

// Serializes a CaptureSummary into canonical CaptureRawSidecar JSON matching
// schemas/api.schema.json#/definitions/CaptureRawSidecar.
[[nodiscard]] std::string serialize_capture_sidecar_json(
    const CaptureSummary& summary);

// Parses and validates a CaptureRawSidecar JSON payload.
[[nodiscard]] AcquisitionResult<CaptureSummary> parse_capture_sidecar_json(
    std::string_view json_text);

struct CaptureStoreConfig {
  std::filesystem::path data_dir{"var/captures"};
  std::size_t max_ram_entries = 8;
  bool persist_captures = true;
  bool scan_existing_on_start = true;
  // Total size of persisted captures before the oldest are deleted; 0 keeps
  // everything. Counts only captures this store wrote or found at startup.
  std::uint64_t max_disk_bytes = 0;
};

// Invoked by the background persistence worker upon completion or failure of
// each capture write (always outside internal CaptureStore locks).
using PersistCallback = std::function<void(
    const CaptureId& capture_id, bool success, std::uint64_t bytes_written,
    std::optional<AcquisitionError> error)>;

// Manages the bounded RAM capture ring, asynchronous atomic background
// persistence into confined <data_dir>/<capture_id>.{bin,json}, zero-copy
// read-only mmap cold reload, and chunked raw-stream downloads (with RAM-only
// fallback when persistence is disabled or still in flight).
class CaptureStore final {
 public:
  explicit CaptureStore(CaptureStoreConfig config = {},
                        PersistCallback on_persisted = {});
  ~CaptureStore();

  CaptureStore(const CaptureStore&) = delete;
  CaptureStore& operator=(const CaptureStore&) = delete;
  CaptureStore(CaptureStore&&) = delete;
  CaptureStore& operator=(CaptureStore&&) = delete;

  // Stores a completed capture in the RAM ring (evicting the oldest RAM entry
  // if max_ram_entries is reached) and enqueues asynchronous atomic persistence
  // when enabled. The SlabHandle is additionally pinned by the background job
  // so RAM eviction before disk write completion never corrupts or loses data.
  [[nodiscard]] AcquisitionResult<CaptureSummary> store_capture(
      SlabHandle slab, CaptureSummary summary,
      std::optional<bool> persist_override = std::nullopt);

  // Evicts the oldest RAM-resident capture from the RAM ring, dropping its
  // SlabHandle outside locks. Returns true if an entry was evicted.
  bool evict_oldest_ram_entry();

  // Scans the RAM ring oldest-to-newest for the first entry whose SlabHandle
  // is unpinned (use_count() == 1 and not pending persistence), evicts only
  // that entry, and drops its SlabHandle outside locks so a slab is guaranteed
  // returned to SlabPool without disturbing pinned captures.
  bool evict_oldest_unpinned_ram_entry();

  // Drops all RAM-resident SlabHandles (preserving persisted metadata records).
  void release_ram_slabs();

  // Fast path: returns a RAM-pinned CaptureViewRef if in_ram == true.
  // Cold path: validates and mmaps confined <capture_id>.bin read-only with
  // 64-byte-aligned plane pointers and RAII munmap ownership.
  [[nodiscard]] AcquisitionResult<CaptureViewRef> get_capture_view(
      std::string_view capture_id);

  // Returns CaptureSummary from RAM/index or lazy confined disk reload.
  [[nodiscard]] AcquisitionResult<CaptureSummary> get_metadata(
      std::string_view capture_id);

  // Returns all known captures sorted newest-first with current in_ram and
  // persisted flags.
  [[nodiscard]] CaptureListResult list_captures() const;

  // Opens a chunked raw stream (Bin or Json) backed either by a confined
  // persisted file or by a pinned RAM-only snapshot.
  [[nodiscard]] AcquisitionResult<RawCaptureStreamInfo> open_raw_stream(
      std::string_view capture_id, RawCapturePart part);

  // Reads a single chunk [offset, offset + max_bytes) for capture_id and part.
  [[nodiscard]] AcquisitionResult<RawCaptureChunk> read_raw_chunk(
      std::string_view capture_id, RawCapturePart part, std::uint64_t offset,
      std::size_t max_bytes);

  // Blocks until all queued and active persistence jobs (and their callbacks)
  // finish, or until timeout expires. Returns true if drained.
  bool flush_persistence(
      std::chrono::milliseconds timeout = std::chrono::seconds(30));

  // Drains pending persistence jobs and joins the background worker thread.
  // Safe to call multiple times.
  void stop();

  // Hot-updates persistence setting for future captures.
  void set_persist_captures(bool enabled) noexcept {
    persist_captures_.store(enabled, std::memory_order_release);
  }

  [[nodiscard]] bool persist_captures() const noexcept {
    return persist_captures_.load(std::memory_order_acquire);
  }

  // Hot-updates the disk limit; the background worker applies it.
  void set_max_disk_bytes(std::uint64_t max_bytes);

  void set_persist_callback(PersistCallback callback);

  [[nodiscard]] const std::filesystem::path& data_dir() const noexcept {
    return data_dir_;
  }

  [[nodiscard]] std::size_t max_ram_entries() const noexcept {
    return max_ram_entries_;
  }

  [[nodiscard]] std::size_t ram_entry_count() const;
  [[nodiscard]] std::size_t total_entry_count() const;

 private:
  struct Record {
    CaptureSummary summary;
    SlabHandle slab;
    std::uint64_t insert_order = 0;
    bool persist_pending = false;
    std::uint64_t disk_bytes = 0;
    // Its files are being deleted. The record stays until they are gone, so a
    // lookup cannot re-create it from them.
    bool deleting_files = false;

    // Neither RAM nor disk holds this capture, or will soon.
    [[nodiscard]] bool is_gone() const noexcept {
      return !summary.in_ram && !summary.persisted && !persist_pending;
    }
  };

  struct PersistJob {
    CaptureId capture_id;
    CaptureSummary summary;
    SlabHandle slab;
  };

  struct TransparentStringHash {
    using is_transparent = void;

    [[nodiscard]] std::size_t operator()(std::string_view sv) const noexcept {
      return std::hash<std::string_view>{}(sv);
    }

    [[nodiscard]] std::size_t operator()(const std::string& s) const noexcept {
      return std::hash<std::string_view>{}(s);
    }
  };

  void scan_existing_captures();
  void worker_loop();
  // Deletes the oldest persisted captures until the rest fit the disk limit.
  // The newest one always stays. Open streams and views remain readable, and a
  // capture that is still in RAM stays available from there.
  void enforce_disk_limit();
  [[nodiscard]] std::vector<CaptureId> take_captures_over_limit_locked();
  [[nodiscard]] AcquisitionResult<std::uint64_t> write_capture_files(
      const PersistJob& job) const;
  [[nodiscard]] AcquisitionResult<CaptureSummary> load_metadata_from_disk(
      std::string_view capture_id) const;
  [[nodiscard]] AcquisitionResult<CaptureViewRef> mmap_capture_from_disk(
      std::string_view capture_id, const SampleMetadata& metadata) const;

  std::filesystem::path data_dir_;
  std::size_t max_ram_entries_ = 8;
  std::atomic<bool> persist_captures_{true};

  mutable std::mutex mutex_;
  std::condition_variable persist_cv_;
  std::condition_variable idle_cv_;

  std::unordered_map<CaptureId, Record, TransparentStringHash, std::equal_to<>>
      records_;
  std::deque<CaptureId> ram_fifo_;
  std::uint64_t next_insert_order_ = 0;

  std::deque<PersistJob> persist_queue_;
  std::size_t active_persist_jobs_ = 0;
  bool stopping_ = false;
  std::uint64_t max_disk_bytes_ = 0;
  bool disk_limit_dirty_ = true;
  PersistCallback persist_callback_;

  std::jthread worker_;
};

}  // namespace ws::systems::acquisition::detail

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_ACQUISITION_CAPTURE_STORE_H_
