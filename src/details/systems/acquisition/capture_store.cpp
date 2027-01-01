#include "details/systems/acquisition/capture_store.h"

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <filesystem>
#include <iostream>
#include <limits>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace ws::systems::acquisition::detail {

static_assert(offsetof(SoaBinHeader, magic) == 0);
static_assert(offsetof(SoaBinHeader, version) == 8);
static_assert(offsetof(SoaBinHeader, header_size) == 12);
static_assert(offsetof(SoaBinHeader, num_samples) == 16);
static_assert(offsetof(SoaBinHeader, plane_stride_bytes) == 24);
static_assert(offsetof(SoaBinHeader, analog_channel_mask) == 32);
static_assert(offsetof(SoaBinHeader, digital_port_mask) == 36);
static_assert(offsetof(SoaBinHeader, resolution_bits) == 40);
static_assert(offsetof(SoaBinHeader, reserved) == 41);
static_assert(offsetof(SoaBinHeader, trigger_index) == 48);
static_assert(offsetof(SoaBinHeader, reserved_pad) == 56);

namespace {

constexpr std::size_t kMaxSidecarJsonBytes = std::size_t{16} * 1024U * 1024U;
constexpr std::uint32_t kAllAnalogMask = (1U << kAnalogChannelCount) - 1U;
constexpr std::uint32_t kAllDigitalMask = (1U << kDigitalPortCount) - 1U;

[[nodiscard]] AcquisitionError make_store_error(AcquisitionErrorCode code,
                                                std::string message) {
  return ws::make_error(code, std::move(message), std::string("acquisition"));
}

[[nodiscard]] AcquisitionError make_errno_error(AcquisitionErrorCode code,
                                                std::string_view context,
                                                int err_no) {
  const std::error_code ec(err_no, std::generic_category());
  return make_store_error(code, std::string(context) + ": " + ec.message());
}

[[nodiscard]] constexpr bool is_valid_resolution_bits(
    std::uint8_t bits) noexcept {
  return bits == 8U || bits == 12U || bits == 14U || bits == 15U || bits == 16U;
}

[[nodiscard]] constexpr bool is_valid_probe_attenuation(
    std::uint16_t atten) noexcept {
  return atten == 1U || atten == 10U || atten == 100U;
}

[[nodiscard]] bool checked_mul_u64(std::uint64_t a, std::uint64_t b,
                                   std::uint64_t& out) noexcept {
  if (a != 0U && b > (std::numeric_limits<std::uint64_t>::max() / a)) {
    return false;
  }
  out = a * b;
  return true;
}

[[nodiscard]] bool checked_add_u64(std::uint64_t a, std::uint64_t b,
                                   std::uint64_t& out) noexcept {
  if (b > (std::numeric_limits<std::uint64_t>::max() - a)) {
    return false;
  }
  out = a + b;
  return true;
}

void put_u32_le(std::span<std::uint8_t> out, std::size_t offset,
                std::uint32_t value) noexcept {
  out[offset + 0U] = static_cast<std::uint8_t>(value & 0xFFU);
  out[offset + 1U] = static_cast<std::uint8_t>((value >> 8U) & 0xFFU);
  out[offset + 2U] = static_cast<std::uint8_t>((value >> 16U) & 0xFFU);
  out[offset + 3U] = static_cast<std::uint8_t>((value >> 24U) & 0xFFU);
}

void put_u64_le(std::span<std::uint8_t> out, std::size_t offset,
                std::uint64_t value) noexcept {
  for (std::size_t i = 0; i < 8U; ++i) {
    out[offset + i] = static_cast<std::uint8_t>((value >> (i * 8U)) & 0xFFU);
  }
}

[[nodiscard]] std::uint32_t get_u32_le(std::span<const std::uint8_t> bytes,
                                       std::size_t offset) noexcept {
  return static_cast<std::uint32_t>(bytes[offset + 0U]) |
         (static_cast<std::uint32_t>(bytes[offset + 1U]) << 8U) |
         (static_cast<std::uint32_t>(bytes[offset + 2U]) << 16U) |
         (static_cast<std::uint32_t>(bytes[offset + 3U]) << 24U);
}

[[nodiscard]] std::uint64_t get_u64_le(std::span<const std::uint8_t> bytes,
                                       std::size_t offset) noexcept {
  std::uint64_t value = 0;
  for (std::size_t i = 0; i < 8U; ++i) {
    value |= static_cast<std::uint64_t>(bytes[offset + i]) << (i * 8U);
  }
  return value;
}

class ScopedFd final {
 public:
  ScopedFd() noexcept = default;
  explicit ScopedFd(int fd) noexcept : fd_(fd) {}

  ~ScopedFd() { reset(); }

  ScopedFd(const ScopedFd&) = delete;
  ScopedFd& operator=(const ScopedFd&) = delete;

  ScopedFd(ScopedFd&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}

  ScopedFd& operator=(ScopedFd&& other) noexcept {
    if (this != &other) {
      reset();
      fd_ = std::exchange(other.fd_, -1);
    }
    return *this;
  }

  void reset() noexcept {
    if (fd_ >= 0) {
      ::close(fd_);
      fd_ = -1;
    }
  }

  [[nodiscard]] int get() const noexcept { return fd_; }
  [[nodiscard]] bool valid() const noexcept { return fd_ >= 0; }

 private:
  int fd_ = -1;
};

struct ConfinedDir {
  ScopedFd fd;
  std::filesystem::path canonical_path;
};

[[nodiscard]] AcquisitionResult<ConfinedDir> open_confined_dir(
    const std::filesystem::path& data_dir, bool create_if_missing,
    AcquisitionErrorCode error_code) {
  if (data_dir.empty()) {
    return std::unexpected(
        make_store_error(error_code, "Capture data_dir must not be empty"));
  }

  std::error_code ec;
  if (create_if_missing) {
    std::filesystem::create_directories(data_dir, ec);
    if (ec) {
      return std::unexpected(make_store_error(
          error_code, "Failed to create capture data_dir: " + ec.message()));
    }
  }

  const int raw_fd =
      ::open(data_dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (raw_fd < 0) {
    const int err_no = errno;
    if (!create_if_missing && err_no == ENOENT) {
      return std::unexpected(
          make_store_error(AcquisitionErrorCode::CaptureNotFound,
                           "Capture directory not found"));
    }
    return std::unexpected(make_errno_error(
        error_code, "Failed to open capture data_dir", err_no));
  }

  ConfinedDir dir;
  dir.fd = ScopedFd(raw_fd);
  dir.canonical_path = std::filesystem::canonical(data_dir, ec);
  if (ec) {
    return std::unexpected(make_store_error(
        error_code,
        "Failed to canonicalize capture data_dir: " + ec.message()));
  }
  return dir;
}

[[nodiscard]] AcquisitionResult<std::string> build_confined_filename(
    const std::filesystem::path& canonical_dir, std::string_view capture_id,
    std::string_view suffix) {
  if (!is_valid_capture_id(capture_id)) {
    return std::unexpected(make_store_error(
        AcquisitionErrorCode::InvalidCaptureId, "Invalid capture_id"));
  }
  std::string filename;
  filename.reserve(capture_id.size() + suffix.size());
  filename.append(capture_id);
  filename.append(suffix);

  const std::filesystem::path candidate =
      (canonical_dir / filename).lexically_normal();
  if (candidate.parent_path() != canonical_dir ||
      candidate.filename() != filename) {
    return std::unexpected(
        make_store_error(AcquisitionErrorCode::InvalidCaptureId,
                         "Resolved capture path escaped confined data_dir"));
  }
  return filename;
}

[[nodiscard]] AcquisitionResult<void> reject_if_symlink(
    int dir_fd, const std::string& filename) {
  struct stat st{};
  if (::fstatat(dir_fd, filename.c_str(), &st, AT_SYMLINK_NOFOLLOW) == 0) {
    if (S_ISLNK(st.st_mode)) {
      return std::unexpected(
          make_store_error(AcquisitionErrorCode::InvalidCaptureId,
                           "Symlink rejected in confined capture directory"));
    }
  }
  return {};
}

struct OpenedReadonlyFile {
  ScopedFd fd;
  std::uint64_t size_bytes = 0;
};

[[nodiscard]] AcquisitionResult<OpenedReadonlyFile> open_confined_readonly(
    const ConfinedDir& dir, std::string_view capture_id,
    std::string_view suffix) {
  auto filename_res =
      build_confined_filename(dir.canonical_path, capture_id, suffix);
  if (!filename_res.has_value()) {
    return std::unexpected(filename_res.error());
  }

  const int raw_fd = ::openat(dir.fd.get(), filename_res->c_str(),
                              O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
  if (raw_fd < 0) {
    const int err_no = errno;
    if (err_no == ELOOP) {
      return std::unexpected(
          make_store_error(AcquisitionErrorCode::InvalidCaptureId,
                           "Symlink rejected in confined capture directory"));
    }
    if (err_no == ENOENT) {
      return std::unexpected(make_store_error(
          AcquisitionErrorCode::CaptureNotFound, "Capture file not found"));
    }
    return std::unexpected(
        make_errno_error(AcquisitionErrorCode::PersistenceFailed,
                         "Failed to open capture file", err_no));
  }

  ScopedFd fd(raw_fd);
  struct stat st{};
  if (::fstat(fd.get(), &st) != 0) {
    return std::unexpected(
        make_errno_error(AcquisitionErrorCode::PersistenceFailed,
                         "Failed to stat capture file", errno));
  }
  if (!S_ISREG(st.st_mode)) {
    return std::unexpected(make_store_error(
        AcquisitionErrorCode::InvalidCaptureId,
        "Non-regular file rejected in confined capture directory"));
  }
  if (st.st_size < 0) {
    return std::unexpected(make_store_error(
        AcquisitionErrorCode::PersistenceFailed, "Negative capture file size"));
  }
  return OpenedReadonlyFile{
      .fd = std::move(fd),
      .size_bytes = static_cast<std::uint64_t>(st.st_size),
  };
}

[[nodiscard]] int write_all_fd(int fd,
                               std::span<const std::uint8_t> bytes) noexcept {
  std::size_t written = 0;
  while (written < bytes.size()) {
    const ssize_t n =
        ::write(fd, bytes.data() + written, bytes.size() - written);
    if (n < 0) {
      if (errno == EINTR) {
        continue;
      }
      return errno;
    }
    if (n == 0) {
      return EIO;
    }
    written += static_cast<std::size_t>(n);
  }
  return 0;
}

[[nodiscard]] int fsync_fd(int fd) noexcept {
  while (::fsync(fd) != 0) {
    if (errno == EINTR) {
      continue;
    }
    return errno;
  }
  return 0;
}

[[nodiscard]] AcquisitionResult<std::string> read_text_fd(
    int fd, std::uint64_t size_bytes) {
  if (size_bytes > kMaxSidecarJsonBytes) {
    return std::unexpected(
        make_store_error(AcquisitionErrorCode::PersistenceFailed,
                         "Capture JSON sidecar exceeds maximum allowed size"));
  }
  std::string text(static_cast<std::size_t>(size_bytes), '\0');
  std::size_t offset = 0;
  while (offset < text.size()) {
    const ssize_t n = ::pread(fd, text.data() + offset, text.size() - offset,
                              static_cast<off_t>(offset));
    if (n < 0) {
      if (errno == EINTR) {
        continue;
      }
      return std::unexpected(
          make_errno_error(AcquisitionErrorCode::PersistenceFailed,
                           "Failed to read capture JSON sidecar", errno));
    }
    if (n == 0) {
      return std::unexpected(
          make_store_error(AcquisitionErrorCode::PersistenceFailed,
                           "Unexpected EOF reading capture JSON sidecar"));
    }
    offset += static_cast<std::size_t>(n);
  }
  return text;
}

[[nodiscard]] AcquisitionResult<RawCaptureChunk> pread_chunk_fd(
    int fd, std::uint64_t total_bytes, std::uint64_t offset,
    std::size_t max_bytes) {
  RawCaptureChunk chunk;
  chunk.offset_bytes = offset;
  if (offset >= total_bytes) {
    chunk.eof = true;
    return chunk;
  }
  if (max_bytes == 0U) {
    chunk.eof = false;
    return chunk;
  }

  const std::uint64_t remaining = total_bytes - offset;
  const auto to_read =
      static_cast<std::size_t>(std::min<std::uint64_t>(max_bytes, remaining));
  chunk.data.resize(to_read);

  std::size_t total_read = 0;
  while (total_read < to_read) {
    const auto file_offset = offset + static_cast<std::uint64_t>(total_read);
    if (file_offset >
        static_cast<std::uint64_t>(std::numeric_limits<off_t>::max())) {
      return std::unexpected(
          make_store_error(AcquisitionErrorCode::PersistenceFailed,
                           "Raw stream offset exceeds off_t range"));
    }
    const ssize_t n =
        ::pread(fd, chunk.data.data() + total_read, to_read - total_read,
                static_cast<off_t>(file_offset));
    if (n < 0) {
      if (errno == EINTR) {
        continue;
      }
      return std::unexpected(
          make_errno_error(AcquisitionErrorCode::PersistenceFailed,
                           "Failed to read capture raw chunk", errno));
    }
    if (n == 0) {
      chunk.data.resize(total_read);
      chunk.eof = true;
      return chunk;
    }
    total_read += static_cast<std::size_t>(n);
  }

  chunk.eof =
      (offset + static_cast<std::uint64_t>(chunk.data.size()) >= total_bytes);
  return chunk;
}

// For records that stay in the index while their files are being deleted.
[[nodiscard]] AcquisitionError deleted_capture_error() {
  return make_store_error(AcquisitionErrorCode::CaptureNotFound,
                          "Capture was deleted");
}

struct BinLayout {
  SoaBinHeader header;
  std::uint64_t total_bytes = 0;
};

[[nodiscard]] AcquisitionResult<BinLayout> build_bin_layout(
    const SampleMetadata& metadata) {
  if (metadata.num_samples == 0U) {
    return std::unexpected(
        make_store_error(AcquisitionErrorCode::PersistenceFailed,
                         "Capture num_samples must be >= 1"));
  }
  if (!is_valid_resolution_bits(metadata.resolution_bits)) {
    return std::unexpected(
        make_store_error(AcquisitionErrorCode::PersistenceFailed,
                         "Invalid capture resolution_bits"));
  }

  const std::uint64_t stride = compute_plane_stride_bytes(metadata.num_samples);
  if (stride == 0U) {
    return std::unexpected(
        make_store_error(AcquisitionErrorCode::SampleLimitExceeded,
                         "Capture plane_stride_bytes overflow"));
  }

  std::uint32_t analog_mask = 0;
  for (const auto& scale : metadata.analog_scales) {
    if (scale.channel >= kAnalogChannelCount) {
      return std::unexpected(
          make_store_error(AcquisitionErrorCode::InvalidChannel,
                           "Analog channel index out of range"));
    }
    const std::uint32_t bit = 1U << scale.channel;
    if ((analog_mask & bit) != 0U) {
      return std::unexpected(
          make_store_error(AcquisitionErrorCode::InvalidChannel,
                           "Duplicate analog channel in SampleMetadata"));
    }
    analog_mask |= bit;
  }

  std::uint32_t digital_mask = 0;
  for (const auto port : metadata.enabled_digital_ports) {
    if (port >= kDigitalPortCount) {
      return std::unexpected(
          make_store_error(AcquisitionErrorCode::InvalidChannel,
                           "Digital port index out of range"));
    }
    const std::uint32_t bit = 1U << port;
    if ((digital_mask & bit) != 0U) {
      return std::unexpected(
          make_store_error(AcquisitionErrorCode::InvalidChannel,
                           "Duplicate digital port in SampleMetadata"));
    }
    digital_mask |= bit;
  }

  const std::uint64_t plane_count =
      static_cast<std::uint64_t>(std::popcount(analog_mask)) +
      static_cast<std::uint64_t>(std::popcount(digital_mask));
  std::uint64_t payload_bytes = 0;
  std::uint64_t total_bytes = 0;
  if (!checked_mul_u64(plane_count, stride, payload_bytes) ||
      !checked_add_u64(kSoaBinHeaderSize, payload_bytes, total_bytes)) {
    return std::unexpected(
        make_store_error(AcquisitionErrorCode::SampleLimitExceeded,
                         "Capture binary total size overflow"));
  }

  BinLayout layout;
  layout.header.magic = kSoaBinMagic;
  layout.header.version = kSoaBinVersion;
  layout.header.header_size = kSoaBinHeaderSize;
  layout.header.num_samples = metadata.num_samples;
  layout.header.plane_stride_bytes = stride;
  layout.header.analog_channel_mask = analog_mask;
  layout.header.digital_port_mask = digital_mask;
  layout.header.resolution_bits = metadata.resolution_bits;
  layout.header.reserved.fill(0U);
  layout.header.trigger_index = metadata.trigger_index;
  layout.header.reserved_pad.fill(0U);
  layout.total_bytes = total_bytes;
  return layout;
}

[[nodiscard]] AcquisitionResult<void> validate_soa_bin_header(
    const SoaBinHeader& header, std::uint64_t file_size,
    const SampleMetadata* expected_meta = nullptr) {
  if (header.magic != kSoaBinMagic) {
    return std::unexpected(
        make_store_error(AcquisitionErrorCode::PersistenceFailed,
                         "Corrupt capture binary: invalid magic"));
  }
  if (header.version != kSoaBinVersion) {
    return std::unexpected(
        make_store_error(AcquisitionErrorCode::PersistenceFailed,
                         "Unsupported capture binary version"));
  }
  if (header.header_size != kSoaBinHeaderSize) {
    return std::unexpected(
        make_store_error(AcquisitionErrorCode::PersistenceFailed,
                         "Corrupt capture binary: invalid header_size"));
  }
  if (header.num_samples == 0U) {
    return std::unexpected(
        make_store_error(AcquisitionErrorCode::PersistenceFailed,
                         "Corrupt capture binary: num_samples is zero"));
  }
  if (!is_valid_resolution_bits(header.resolution_bits)) {
    return std::unexpected(
        make_store_error(AcquisitionErrorCode::PersistenceFailed,
                         "Corrupt capture binary: invalid resolution_bits"));
  }
  if ((header.analog_channel_mask & ~kAllAnalogMask) != 0U ||
      (header.digital_port_mask & ~kAllDigitalMask) != 0U) {
    return std::unexpected(
        make_store_error(AcquisitionErrorCode::PersistenceFailed,
                         "Corrupt capture binary: invalid channel/port mask"));
  }

  const std::uint64_t min_stride =
      compute_plane_stride_bytes(header.num_samples);
  if (min_stride == 0U || header.plane_stride_bytes < min_stride ||
      (header.plane_stride_bytes % kSlabAlignmentBytes) != 0U) {
    return std::unexpected(
        make_store_error(AcquisitionErrorCode::PersistenceFailed,
                         "Corrupt capture binary: invalid plane_stride_bytes"));
  }

  const std::uint64_t plane_count =
      static_cast<std::uint64_t>(std::popcount(header.analog_channel_mask)) +
      static_cast<std::uint64_t>(std::popcount(header.digital_port_mask));
  std::uint64_t payload_bytes = 0;
  std::uint64_t expected_size = 0;
  if (!checked_mul_u64(plane_count, header.plane_stride_bytes, payload_bytes) ||
      !checked_add_u64(header.header_size, payload_bytes, expected_size)) {
    return std::unexpected(make_store_error(
        AcquisitionErrorCode::PersistenceFailed,
        "Corrupt capture binary: file size calculation overflow"));
  }
  if (file_size != expected_size) {
    return std::unexpected(
        make_store_error(AcquisitionErrorCode::PersistenceFailed,
                         "Corrupt capture binary: file size mismatch"));
  }

  if (expected_meta != nullptr) {
    auto expected_layout = build_bin_layout(*expected_meta);
    if (!expected_layout.has_value()) {
      return std::unexpected(expected_layout.error());
    }
    const auto& exp = expected_layout->header;
    if (header.num_samples != exp.num_samples ||
        header.analog_channel_mask != exp.analog_channel_mask ||
        header.digital_port_mask != exp.digital_port_mask ||
        header.resolution_bits != exp.resolution_bits ||
        header.trigger_index != exp.trigger_index) {
      return std::unexpected(make_store_error(
          AcquisitionErrorCode::PersistenceFailed,
          "Capture binary header does not match JSON sidecar metadata"));
    }
  }
  return {};
}

[[nodiscard]] AcquisitionResult<SoaBinHeader> read_and_validate_bin_header(
    int fd, std::uint64_t file_size,
    const SampleMetadata* expected_meta = nullptr) {
  if (file_size < kSoaBinHeaderSize) {
    return std::unexpected(make_store_error(
        AcquisitionErrorCode::PersistenceFailed,
        "Corrupt capture binary: file truncated below 64-byte header"));
  }
  std::array<std::uint8_t, kSoaBinHeaderSize> raw_header{};
  std::size_t total_read = 0;
  while (total_read < raw_header.size()) {
    const ssize_t n =
        ::pread(fd, raw_header.data() + total_read,
                raw_header.size() - total_read, static_cast<off_t>(total_read));
    if (n < 0) {
      if (errno == EINTR) {
        continue;
      }
      return std::unexpected(
          make_errno_error(AcquisitionErrorCode::PersistenceFailed,
                           "Failed to read capture binary header", errno));
    }
    if (n == 0) {
      return std::unexpected(
          make_store_error(AcquisitionErrorCode::PersistenceFailed,
                           "Unexpected EOF reading capture binary header"));
    }
    total_read += static_cast<std::size_t>(n);
  }

  const SoaBinHeader header = decode_soa_bin_header(raw_header);
  if (auto valid = validate_soa_bin_header(header, file_size, expected_meta);
      !valid.has_value()) {
    return std::unexpected(valid.error());
  }
  return header;
}

[[nodiscard]] RawCaptureChunk synthesize_ram_bin_chunk(const BinLayout& layout,
                                                       const SlabHandle& slab,
                                                       std::uint64_t offset,
                                                       std::size_t max_bytes) {
  RawCaptureChunk chunk;
  chunk.offset_bytes = offset;
  if (offset >= layout.total_bytes) {
    chunk.eof = true;
    return chunk;
  }
  if (max_bytes == 0U) {
    chunk.eof = false;
    return chunk;
  }

  const std::uint64_t remaining = layout.total_bytes - offset;
  const auto to_read =
      static_cast<std::size_t>(std::min<std::uint64_t>(max_bytes, remaining));
  chunk.data.assign(to_read, 0U);

  const std::uint64_t req_begin = offset;
  const std::uint64_t req_end = offset + static_cast<std::uint64_t>(to_read);

  auto copy_segment = [&](std::uint64_t seg_begin, const std::uint8_t* src,
                          std::uint64_t seg_len) {
    const std::uint64_t seg_end = seg_begin + seg_len;
    const std::uint64_t ov_begin = std::max(req_begin, seg_begin);
    const std::uint64_t ov_end = std::min(req_end, seg_end);
    if (ov_begin < ov_end) {
      const auto copy_len = static_cast<std::size_t>(ov_end - ov_begin);
      const auto dst_off = static_cast<std::size_t>(ov_begin - req_begin);
      const auto src_off = static_cast<std::size_t>(ov_begin - seg_begin);
      std::memcpy(chunk.data.data() + dst_off, src + src_off, copy_len);
    }
  };

  if (req_begin < kSoaBinHeaderSize) {
    std::array<std::uint8_t, kSoaBinHeaderSize> header_bytes{};
    encode_soa_bin_header(layout.header, header_bytes);
    copy_segment(0U, header_bytes.data(), kSoaBinHeaderSize);
  }

  const std::uint64_t plane_data_bytes =
      layout.header.num_samples * sizeof(std::int16_t);
  std::uint64_t plane_offset = kSoaBinHeaderSize;

  for (std::uint8_t ch = 0; ch < kAnalogChannelCount; ++ch) {
    if ((layout.header.analog_channel_mask & (1U << ch)) == 0U) {
      continue;
    }
    const auto span = slab.const_analog_span(ch);
    const auto* src = reinterpret_cast<const std::uint8_t*>(span.data());
    copy_segment(plane_offset, src, plane_data_bytes);
    plane_offset += layout.header.plane_stride_bytes;
  }

  for (std::uint8_t port = 0; port < kDigitalPortCount; ++port) {
    if ((layout.header.digital_port_mask & (1U << port)) == 0U) {
      continue;
    }
    const auto span = slab.const_digital_span(port);
    const auto* src = reinterpret_cast<const std::uint8_t*>(span.data());
    copy_segment(plane_offset, src, plane_data_bytes);
    plane_offset += layout.header.plane_stride_bytes;
  }

  chunk.eof = (req_end >= layout.total_bytes);
  return chunk;
}

[[nodiscard]] RawCaptureChunk slice_string_chunk(const std::string& content,
                                                 std::uint64_t offset,
                                                 std::size_t max_bytes) {
  RawCaptureChunk chunk;
  chunk.offset_bytes = offset;
  const std::uint64_t total_bytes = content.size();
  if (offset >= total_bytes) {
    chunk.eof = true;
    return chunk;
  }
  if (max_bytes == 0U) {
    chunk.eof = false;
    return chunk;
  }

  const std::uint64_t remaining = total_bytes - offset;
  const auto to_read =
      static_cast<std::size_t>(std::min<std::uint64_t>(max_bytes, remaining));
  chunk.data.resize(to_read);
  std::memcpy(chunk.data.data(), content.data() + offset, to_read);
  chunk.eof = (offset + to_read >= total_bytes);
  return chunk;
}

// ---------------------------------------------------------------------------
// JSON Sidecar Parsing Helpers (strict, exception-free)
// ---------------------------------------------------------------------------

[[nodiscard]] bool read_uint64_field(const nlohmann::json& obj, const char* key,
                                     std::uint64_t& out) {
  const auto it = obj.find(key);
  if (it == obj.end()) {
    return false;
  }
  if (it->is_number_unsigned()) {
    out = it->get<std::uint64_t>();
    return true;
  }
  if (it->is_number_integer()) {
    const auto signed_val = it->get<std::int64_t>();
    if (signed_val >= 0) {
      out = static_cast<std::uint64_t>(signed_val);
      return true;
    }
  }
  return false;
}

[[nodiscard]] bool read_int64_field(const nlohmann::json& obj, const char* key,
                                    std::int64_t& out) {
  const auto it = obj.find(key);
  if (it == obj.end()) {
    return false;
  }
  if (it->is_number_integer()) {
    out = it->get<std::int64_t>();
    return true;
  }
  if (it->is_number_unsigned()) {
    const auto uval = it->get<std::uint64_t>();
    if (uval <=
        static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
      out = static_cast<std::int64_t>(uval);
      return true;
    }
  }
  return false;
}

[[nodiscard]] bool read_double_field(const nlohmann::json& obj, const char* key,
                                     double& out) {
  const auto it = obj.find(key);
  if (it == obj.end() || !it->is_number()) {
    return false;
  }
  const double val = it->get<double>();
  if (!std::isfinite(val)) {
    return false;
  }
  out = val;
  return true;
}

[[nodiscard]] bool read_bool_field(const nlohmann::json& obj, const char* key,
                                   bool& out) {
  const auto it = obj.find(key);
  if (it == obj.end() || !it->is_boolean()) {
    return false;
  }
  out = it->get<bool>();
  return true;
}

[[nodiscard]] bool read_string_field(const nlohmann::json& obj, const char* key,
                                     std::string& out) {
  const auto it = obj.find(key);
  if (it == obj.end() || !it->is_string()) {
    return false;
  }
  out = it->get<std::string>();
  return true;
}

[[nodiscard]] std::optional<ChannelScale> parse_channel_scale(
    const nlohmann::json& obj) {
  if (!obj.is_object()) {
    return std::nullopt;
  }
  std::string ch_name;
  std::string coupling_name;
  std::uint64_t range_mv = 0;
  std::uint64_t probe_atten = 0;
  std::int64_t clip_low = 0;
  std::int64_t clip_high = 0;
  ChannelScale scale;

  if (!read_string_field(obj, "channel", ch_name) ||
      !read_double_field(obj, "volts_per_count", scale.volts_per_count) ||
      !read_double_field(obj, "offset_volts", scale.offset_volts) ||
      !read_uint64_field(obj, "range_mv", range_mv) ||
      !read_uint64_field(obj, "probe_attenuation", probe_atten) ||
      !read_string_field(obj, "coupling", coupling_name) ||
      !read_int64_field(obj, "clip_low", clip_low) ||
      !read_int64_field(obj, "clip_high", clip_high)) {
    return std::nullopt;
  }

  const auto parsed_ch = parse_analog_channel(ch_name);
  if (!parsed_ch.has_value()) {
    return std::nullopt;
  }
  scale.channel = *parsed_ch;

  if (range_mv < 10U || range_mv > std::numeric_limits<std::uint32_t>::max()) {
    return std::nullopt;
  }
  scale.range_mv = static_cast<std::uint32_t>(range_mv);

  if (probe_atten > std::numeric_limits<std::uint16_t>::max() ||
      !is_valid_probe_attenuation(static_cast<std::uint16_t>(probe_atten))) {
    return std::nullopt;
  }
  scale.probe_attenuation = static_cast<std::uint16_t>(probe_atten);

  if (coupling_name == "DC") {
    scale.coupling = SignalCoupling::Dc;
  } else if (coupling_name == "AC") {
    scale.coupling = SignalCoupling::Ac;
  } else {
    return std::nullopt;
  }

  if (clip_low < std::numeric_limits<std::int16_t>::min() ||
      clip_low > std::numeric_limits<std::int16_t>::max() ||
      clip_high < std::numeric_limits<std::int16_t>::min() ||
      clip_high > std::numeric_limits<std::int16_t>::max()) {
    return std::nullopt;
  }
  scale.clip_low = static_cast<std::int16_t>(clip_low);
  scale.clip_high = static_cast<std::int16_t>(clip_high);
  return scale;
}

[[nodiscard]] std::optional<SampleMetadata> parse_sample_metadata(
    const nlohmann::json& obj) {
  if (!obj.is_object()) {
    return std::nullopt;
  }
  SampleMetadata meta;
  std::uint64_t res_bits = 0;

  if (!read_string_field(obj, "capture_id", meta.capture_id) ||
      !is_valid_capture_id(meta.capture_id) ||
      !read_uint64_field(obj, "captured_at_ns", meta.captured_at_ns) ||
      !read_double_field(obj, "sample_rate_hz", meta.sample_rate_hz) ||
      !read_double_field(obj, "sample_interval_ns", meta.sample_interval_ns) ||
      !read_uint64_field(obj, "num_samples", meta.num_samples) ||
      !read_uint64_field(obj, "trigger_index", meta.trigger_index) ||
      !read_int64_field(obj, "t_start_ns", meta.t_start_ns) ||
      !read_int64_field(obj, "t_end_ns", meta.t_end_ns) ||
      !read_uint64_field(obj, "resolution_bits", res_bits) ||
      !read_bool_field(obj, "trigger_fired", meta.trigger_fired)) {
    return std::nullopt;
  }

  if (meta.sample_rate_hz <= 0.0 || meta.sample_interval_ns <= 0.0 ||
      meta.num_samples == 0U ||
      res_bits > std::numeric_limits<std::uint8_t>::max() ||
      !is_valid_resolution_bits(static_cast<std::uint8_t>(res_bits))) {
    return std::nullopt;
  }
  meta.resolution_bits = static_cast<std::uint8_t>(res_bits);

  const auto scales_it = obj.find("analog_scales");
  const auto ports_it = obj.find("enabled_digital_ports");
  if (scales_it == obj.end() || !scales_it->is_array() ||
      ports_it == obj.end() || !ports_it->is_array()) {
    return std::nullopt;
  }

  std::uint32_t seen_channels = 0;
  meta.analog_scales.reserve(scales_it->size());
  for (const auto& item : *scales_it) {
    auto scale = parse_channel_scale(item);
    if (!scale.has_value()) {
      return std::nullopt;
    }
    const std::uint32_t bit = 1U << scale->channel;
    if ((seen_channels & bit) != 0U) {
      return std::nullopt;
    }
    seen_channels |= bit;
    meta.analog_scales.push_back(*scale);
  }

  std::uint32_t seen_ports = 0;
  meta.enabled_digital_ports.reserve(ports_it->size());
  for (const auto& item : *ports_it) {
    if (!item.is_string()) {
      return std::nullopt;
    }
    const auto parsed_port = parse_digital_port(item.get<std::string>());
    if (!parsed_port.has_value()) {
      return std::nullopt;
    }
    const std::uint32_t bit = 1U << *parsed_port;
    if ((seen_ports & bit) != 0U) {
      return std::nullopt;
    }
    seen_ports |= bit;
    meta.enabled_digital_ports.push_back(*parsed_port);
  }

  return meta;
}

[[nodiscard]] std::optional<AnalogStats> parse_analog_stats_item(
    const nlohmann::json& obj) {
  if (!obj.is_object()) {
    return std::nullopt;
  }
  std::string ch_name;
  AnalogStats stats;
  if (!read_string_field(obj, "channel", ch_name) ||
      !read_double_field(obj, "min_v", stats.min_v) ||
      !read_double_field(obj, "max_v", stats.max_v) ||
      !read_double_field(obj, "mean_v", stats.mean_v) ||
      !read_bool_field(obj, "clipped", stats.clipped)) {
    return std::nullopt;
  }
  const auto parsed_ch = parse_analog_channel(ch_name);
  if (!parsed_ch.has_value()) {
    return std::nullopt;
  }
  stats.channel = *parsed_ch;
  return stats;
}

[[nodiscard]] std::optional<DigitalPortSummary> parse_digital_summary_item(
    const nlohmann::json& obj) {
  if (!obj.is_object()) {
    return std::nullopt;
  }
  std::string port_name;
  std::uint64_t active_mask = 0;
  DigitalPortSummary summary;
  if (!read_string_field(obj, "port", port_name) ||
      !read_uint64_field(obj, "transition_count", summary.transition_count) ||
      !read_uint64_field(obj, "active_pin_mask", active_mask)) {
    return std::nullopt;
  }
  const auto parsed_port = parse_digital_port(port_name);
  if (!parsed_port.has_value() || active_mask > 255U) {
    return std::nullopt;
  }
  summary.port = *parsed_port;
  summary.active_pin_mask = static_cast<std::uint8_t>(active_mask);
  return summary;
}

struct MmapDeleter {
  std::size_t length = 0;

  void operator()(const void* ptr) const noexcept {
    if (ptr != nullptr && length > 0U) {
      // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
      ::munmap(const_cast<void*>(ptr), length);
    }
  }
};

[[nodiscard]] AcquisitionResult<RawCaptureStreamInfo> open_disk_raw_stream(
    const std::filesystem::path& data_dir, std::string_view capture_id,
    RawCapturePart part, const std::string& content_type) {
  auto dir = open_confined_dir(data_dir, false,
                               AcquisitionErrorCode::PersistenceFailed);
  if (!dir.has_value()) {
    return std::unexpected(dir.error());
  }

  const std::string_view suffix =
      (part == RawCapturePart::Bin) ? ".bin" : ".json";
  auto file = open_confined_readonly(*dir, capture_id, suffix);
  if (!file.has_value()) {
    return std::unexpected(file.error());
  }

  if (part == RawCapturePart::Bin) {
    if (auto hdr =
            read_and_validate_bin_header(file->fd.get(), file->size_bytes);
        !hdr.has_value()) {
      return std::unexpected(hdr.error());
    }
  }

  auto shared_fd = std::make_shared<ScopedFd>(std::move(file->fd));
  const std::uint64_t total_bytes = file->size_bytes;
  RawCaptureStreamInfo info;
  info.capture_id = std::string(capture_id);
  info.part = part;
  info.content_type = content_type;
  info.total_bytes = total_bytes;
  info.read_chunk =
      [fd = std::move(shared_fd), total_bytes](
          std::uint64_t offset,
          std::size_t max_bytes) -> AcquisitionResult<RawCaptureChunk> {
    return pread_chunk_fd(fd->get(), total_bytes, offset, max_bytes);
  };
  return info;
}

[[nodiscard]] AcquisitionResult<RawCaptureStreamInfo> open_ram_raw_stream(
    std::string_view capture_id, RawCapturePart part,
    const std::string& content_type, const CaptureSummary& summary,
    SlabHandle slab) {
  if (part == RawCapturePart::Json) {
    auto json_ptr =
        std::make_shared<std::string>(serialize_capture_sidecar_json(summary));
    RawCaptureStreamInfo info;
    info.capture_id = std::string(capture_id);
    info.part = part;
    info.content_type = content_type;
    info.total_bytes = json_ptr->size();
    info.read_chunk =
        [json_ptr = std::move(json_ptr)](
            std::uint64_t offset,
            std::size_t max_bytes) -> AcquisitionResult<RawCaptureChunk> {
      return slice_string_chunk(*json_ptr, offset, max_bytes);
    };
    return info;
  }

  auto layout = build_bin_layout(summary.metadata);
  if (!layout.has_value()) {
    return std::unexpected(layout.error());
  }

  RawCaptureStreamInfo info;
  info.capture_id = std::string(capture_id);
  info.part = part;
  info.content_type = content_type;
  info.total_bytes = layout->total_bytes;
  info.read_chunk =
      [bin_layout = *layout, pinned_slab = std::move(slab)](
          std::uint64_t offset,
          std::size_t max_bytes) -> AcquisitionResult<RawCaptureChunk> {
    return synthesize_ram_bin_chunk(bin_layout, pinned_slab, offset, max_bytes);
  };
  return info;
}

[[nodiscard]] int write_bin_planes_fd(int fd, const SoaBinHeader& header,
                                      const SlabHandle& slab) noexcept {
  const std::size_t plane_data_bytes =
      static_cast<std::size_t>(header.num_samples) * sizeof(std::int16_t);
  const std::size_t pad_bytes =
      static_cast<std::size_t>(header.plane_stride_bytes) - plane_data_bytes;
  std::array<std::uint8_t, kSlabAlignmentBytes> zero_pad{};

  auto write_plane = [&](std::span<const std::int16_t> samples) -> int {
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(samples.data());
    if (const int err = write_all_fd(fd, {bytes, plane_data_bytes}); err != 0) {
      return err;
    }
    if (pad_bytes > 0U) {
      return write_all_fd(
          fd, std::span<const std::uint8_t>(zero_pad.data(), pad_bytes));
    }
    return 0;
  };

  for (std::uint8_t ch = 0; ch < kAnalogChannelCount; ++ch) {
    if ((header.analog_channel_mask & (1U << ch)) == 0U) {
      continue;
    }
    if (const int err = write_plane(slab.const_analog_span(ch)); err != 0) {
      return err;
    }
  }

  for (std::uint8_t port = 0; port < kDigitalPortCount; ++port) {
    if ((header.digital_port_mask & (1U << port)) == 0U) {
      continue;
    }
    if (const int err = write_plane(slab.const_digital_span(port)); err != 0) {
      return err;
    }
  }
  return 0;
}

[[nodiscard]] AcquisitionResult<void> write_bin_file_atomic(
    int dir_fd, const std::string& tmp_name, const std::string& final_name,
    const SoaBinHeader& header, const SlabHandle& slab) {
  const int raw_fd =
      ::openat(dir_fd, tmp_name.c_str(),
               O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644);
  if (raw_fd < 0) {
    return std::unexpected(
        make_errno_error(AcquisitionErrorCode::PersistenceFailed,
                         "Failed to open temporary capture .bin file", errno));
  }
  ScopedFd bin_fd(raw_fd);
  auto cleanup_tmp = [&]() {
    bin_fd.reset();
    ::unlinkat(dir_fd, tmp_name.c_str(), 0);
  };

  std::array<std::uint8_t, kSoaBinHeaderSize> header_bytes{};
  encode_soa_bin_header(header, header_bytes);
  if (const int err = write_all_fd(bin_fd.get(), header_bytes); err != 0) {
    cleanup_tmp();
    return std::unexpected(
        make_errno_error(AcquisitionErrorCode::PersistenceFailed,
                         "Failed to write capture .bin header", err));
  }

  if (const int err = write_bin_planes_fd(bin_fd.get(), header, slab);
      err != 0) {
    cleanup_tmp();
    return std::unexpected(
        make_errno_error(AcquisitionErrorCode::PersistenceFailed,
                         "Failed to write capture .bin planes", err));
  }

  if (const int err = fsync_fd(bin_fd.get()); err != 0) {
    cleanup_tmp();
    return std::unexpected(
        make_errno_error(AcquisitionErrorCode::PersistenceFailed,
                         "Failed to fsync capture .bin file", err));
  }
  bin_fd.reset();

  if (::renameat(dir_fd, tmp_name.c_str(), dir_fd, final_name.c_str()) != 0) {
    const int err = errno;
    ::unlinkat(dir_fd, tmp_name.c_str(), 0);
    return std::unexpected(
        make_errno_error(AcquisitionErrorCode::PersistenceFailed,
                         "Failed to atomically rename capture .bin file", err));
  }
  // Best-effort directory fsync for crash-durable rename ordering.
  (void)fsync_fd(dir_fd);
  return {};
}

[[nodiscard]] AcquisitionResult<void> write_json_file_atomic(
    int dir_fd, const std::string& tmp_name, const std::string& final_name,
    std::string_view json_text) {
  const int raw_fd =
      ::openat(dir_fd, tmp_name.c_str(),
               O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644);
  if (raw_fd < 0) {
    return std::unexpected(make_errno_error(
        AcquisitionErrorCode::PersistenceFailed,
        "Failed to open temporary capture .json sidecar", errno));
  }
  ScopedFd json_fd(raw_fd);
  auto cleanup_tmp = [&]() {
    json_fd.reset();
    ::unlinkat(dir_fd, tmp_name.c_str(), 0);
  };

  const auto* bytes = reinterpret_cast<const std::uint8_t*>(json_text.data());
  if (const int err = write_all_fd(json_fd.get(), {bytes, json_text.size()});
      err != 0) {
    cleanup_tmp();
    return std::unexpected(
        make_errno_error(AcquisitionErrorCode::PersistenceFailed,
                         "Failed to write capture .json sidecar", err));
  }

  if (const int err = fsync_fd(json_fd.get()); err != 0) {
    cleanup_tmp();
    return std::unexpected(
        make_errno_error(AcquisitionErrorCode::PersistenceFailed,
                         "Failed to fsync capture .json sidecar", err));
  }
  json_fd.reset();

  if (::renameat(dir_fd, tmp_name.c_str(), dir_fd, final_name.c_str()) != 0) {
    const int err = errno;
    ::unlinkat(dir_fd, tmp_name.c_str(), 0);
    return std::unexpected(make_errno_error(
        AcquisitionErrorCode::PersistenceFailed,
        "Failed to atomically rename capture .json sidecar", err));
  }
  // Best-effort directory fsync for crash-durable rename ordering.
  (void)fsync_fd(dir_fd);
  return {};
}

}  // namespace

void encode_soa_bin_header(const SoaBinHeader& header,
                           std::span<std::uint8_t, kSoaBinHeaderSize> out) {
  std::ranges::fill(out, std::uint8_t{0});
  for (std::size_t i = 0; i < header.magic.size(); ++i) {
    out[i] = static_cast<std::uint8_t>(header.magic[i]);
  }
  put_u32_le(out, 8U, header.version);
  put_u32_le(out, 12U, header.header_size);
  put_u64_le(out, 16U, header.num_samples);
  put_u64_le(out, 24U, header.plane_stride_bytes);
  put_u32_le(out, 32U, header.analog_channel_mask);
  put_u32_le(out, 36U, header.digital_port_mask);
  out[40U] = header.resolution_bits;
  for (std::size_t i = 0; i < header.reserved.size(); ++i) {
    out[41U + i] = header.reserved[i];
  }
  put_u64_le(out, 48U, header.trigger_index);
  for (std::size_t i = 0; i < header.reserved_pad.size(); ++i) {
    out[56U + i] = header.reserved_pad[i];
  }
}

SoaBinHeader decode_soa_bin_header(
    std::span<const std::uint8_t, kSoaBinHeaderSize> bytes) noexcept {
  SoaBinHeader header{};
  for (std::size_t i = 0; i < header.magic.size(); ++i) {
    header.magic[i] = static_cast<char>(bytes[i]);
  }
  header.version = get_u32_le(bytes, 8U);
  header.header_size = get_u32_le(bytes, 12U);
  header.num_samples = get_u64_le(bytes, 16U);
  header.plane_stride_bytes = get_u64_le(bytes, 24U);
  header.analog_channel_mask = get_u32_le(bytes, 32U);
  header.digital_port_mask = get_u32_le(bytes, 36U);
  header.resolution_bits = bytes[40U];
  for (std::size_t i = 0; i < header.reserved.size(); ++i) {
    header.reserved[i] = bytes[41U + i];
  }
  header.trigger_index = get_u64_le(bytes, 48U);
  for (std::size_t i = 0; i < header.reserved_pad.size(); ++i) {
    header.reserved_pad[i] = bytes[56U + i];
  }
  return header;
}

std::string serialize_capture_sidecar_json(const CaptureSummary& summary) {
  nlohmann::json analog_scales = nlohmann::json::array();
  for (const auto& scale : summary.metadata.analog_scales) {
    analog_scales.push_back(nlohmann::json{
        {"channel", std::string(analog_channel_name(scale.channel))},
        {"volts_per_count", scale.volts_per_count},
        {"offset_volts", scale.offset_volts},
        {"range_mv", scale.range_mv},
        {"probe_attenuation", scale.probe_attenuation},
        {"coupling", std::string(to_string(scale.coupling))},
        {"clip_low", scale.clip_low},
        {"clip_high", scale.clip_high},
    });
  }

  nlohmann::json enabled_ports = nlohmann::json::array();
  for (const auto port : summary.metadata.enabled_digital_ports) {
    enabled_ports.push_back(std::string(digital_port_name(port)));
  }

  nlohmann::json analog_stats = nlohmann::json::array();
  for (const auto& stats : summary.analog_stats) {
    analog_stats.push_back(nlohmann::json{
        {"channel", std::string(analog_channel_name(stats.channel))},
        {"min_v", stats.min_v},
        {"max_v", stats.max_v},
        {"mean_v", stats.mean_v},
        {"clipped", stats.clipped},
    });
  }

  nlohmann::json digital_summary = nlohmann::json::array();
  for (const auto& port_sum : summary.digital_summary) {
    digital_summary.push_back(nlohmann::json{
        {"port", std::string(digital_port_name(port_sum.port))},
        {"transition_count", port_sum.transition_count},
        {"active_pin_mask", port_sum.active_pin_mask},
    });
  }

  nlohmann::json metadata_json{
      {"capture_id", summary.metadata.capture_id},
      {"captured_at_ns", summary.metadata.captured_at_ns},
      {"sample_rate_hz", summary.metadata.sample_rate_hz},
      {"sample_interval_ns", summary.metadata.sample_interval_ns},
      {"num_samples", summary.metadata.num_samples},
      {"trigger_index", summary.metadata.trigger_index},
      {"t_start_ns", summary.metadata.t_start_ns},
      {"t_end_ns", summary.metadata.t_end_ns},
      {"resolution_bits", summary.metadata.resolution_bits},
      {"trigger_fired", summary.metadata.trigger_fired},
      {"analog_scales", std::move(analog_scales)},
      {"enabled_digital_ports", std::move(enabled_ports)},
  };

  nlohmann::json root{
      {"schema_version", std::string(kSidecarSchemaVersion)},
      {"capture_id", summary.capture_id},
      {"config_revision", summary.config_revision},
      {"bin_format", std::string(kSoaBinFormatName)},
      {"metadata", std::move(metadata_json)},
      {"analog_stats", std::move(analog_stats)},
      {"digital_summary", std::move(digital_summary)},
  };
  if (summary.source.has_value()) {
    root["source"] = std::string(ws::to_string(*summary.source));
  }

  return root.dump();
}

AcquisitionResult<CaptureSummary> parse_capture_sidecar_json(
    std::string_view json_text) {
  const nlohmann::json root =
      nlohmann::json::parse(json_text.begin(), json_text.end(), nullptr, false);
  if (root.is_discarded() || !root.is_object()) {
    return std::unexpected(
        make_store_error(AcquisitionErrorCode::PersistenceFailed,
                         "Corrupt capture sidecar: invalid JSON object"));
  }

  std::string schema_version;
  std::string capture_id;
  std::string bin_format;
  std::uint64_t config_revision = 0;

  if (!read_string_field(root, "schema_version", schema_version) ||
      schema_version.empty() ||
      !read_string_field(root, "capture_id", capture_id) ||
      !is_valid_capture_id(capture_id) ||
      !read_uint64_field(root, "config_revision", config_revision) ||
      !read_string_field(root, "bin_format", bin_format) ||
      bin_format != kSoaBinFormatName) {
    return std::unexpected(make_store_error(
        AcquisitionErrorCode::PersistenceFailed,
        "Corrupt capture sidecar: missing or invalid top-level fields"));
  }

  const auto meta_it = root.find("metadata");
  const auto stats_it = root.find("analog_stats");
  const auto dig_it = root.find("digital_summary");
  if (meta_it == root.end() || stats_it == root.end() ||
      !stats_it->is_array() || dig_it == root.end() || !dig_it->is_array()) {
    return std::unexpected(make_store_error(
        AcquisitionErrorCode::PersistenceFailed,
        "Corrupt capture sidecar: missing metadata or stats arrays"));
  }

  auto meta = parse_sample_metadata(*meta_it);
  if (!meta.has_value() || meta->capture_id != capture_id) {
    return std::unexpected(
        make_store_error(AcquisitionErrorCode::PersistenceFailed,
                         "Corrupt capture sidecar: invalid SampleMetadata"));
  }

  CaptureSummary summary;
  summary.capture_id = std::move(capture_id);
  summary.config_revision = config_revision;
  summary.metadata = std::move(*meta);
  summary.persisted = true;
  summary.in_ram = false;
  // Only a label: a missing or unknown one never hides the capture.
  if (std::string source; read_string_field(root, "source", source)) {
    summary.source = ws::parse_request_source(source);
  }

  summary.analog_stats.reserve(stats_it->size());
  for (const auto& item : *stats_it) {
    auto parsed = parse_analog_stats_item(item);
    if (!parsed.has_value()) {
      return std::unexpected(make_store_error(
          AcquisitionErrorCode::PersistenceFailed,
          "Corrupt capture sidecar: invalid AnalogChannelStats"));
    }
    summary.analog_stats.push_back(*parsed);
  }

  summary.digital_summary.reserve(dig_it->size());
  for (const auto& item : *dig_it) {
    auto parsed = parse_digital_summary_item(item);
    if (!parsed.has_value()) {
      return std::unexpected(make_store_error(
          AcquisitionErrorCode::PersistenceFailed,
          "Corrupt capture sidecar: invalid DigitalPortSummary"));
    }
    summary.digital_summary.push_back(*parsed);
  }

  return summary;
}

// ---------------------------------------------------------------------------
// CaptureStore implementation
// ---------------------------------------------------------------------------

CaptureStore::CaptureStore(CaptureStoreConfig config,
                           PersistCallback on_persisted)
    : data_dir_(std::move(config.data_dir)),
      max_ram_entries_(std::max<std::size_t>(1U, config.max_ram_entries)),
      persist_captures_(config.persist_captures),
      max_disk_bytes_(config.max_disk_bytes),
      persist_callback_(std::move(on_persisted)) {
  if (config.scan_existing_on_start) {
    scan_existing_captures();
  }
  worker_ = std::jthread([this]() { worker_loop(); });
}

CaptureStore::~CaptureStore() {
  stop();
  release_ram_slabs();
}

void CaptureStore::set_persist_callback(PersistCallback callback) {
  std::scoped_lock lock(mutex_);
  persist_callback_ = std::move(callback);
}

void CaptureStore::set_max_disk_bytes(std::uint64_t max_bytes) {
  {
    std::scoped_lock lock(mutex_);
    if (max_disk_bytes_ == max_bytes) {
      return;
    }
    max_disk_bytes_ = max_bytes;
    disk_limit_dirty_ = true;
  }
  persist_cv_.notify_one();
}

std::size_t CaptureStore::ram_entry_count() const {
  std::scoped_lock lock(mutex_);
  return ram_fifo_.size();
}

std::size_t CaptureStore::total_entry_count() const {
  std::scoped_lock lock(mutex_);
  return static_cast<std::size_t>(std::ranges::count_if(
      records_, [](const auto& entry) { return !entry.second.is_gone(); }));
}

AcquisitionResult<CaptureSummary> CaptureStore::store_capture(
    SlabHandle slab, CaptureSummary summary,
    std::optional<bool> persist_override) {
  if (!is_valid_capture_id(summary.capture_id)) {
    return std::unexpected(make_store_error(
        AcquisitionErrorCode::InvalidCaptureId, "Invalid capture_id"));
  }
  if (summary.metadata.capture_id != summary.capture_id) {
    return std::unexpected(make_store_error(
        AcquisitionErrorCode::InvalidCaptureId,
        "CaptureSummary.capture_id must match SampleMetadata.capture_id"));
  }
  if (!slab.valid()) {
    return std::unexpected(
        make_store_error(AcquisitionErrorCode::NoFreeSlab,
                         "Cannot store capture with invalid SlabHandle"));
  }
  if (summary.metadata.num_samples == 0U ||
      summary.metadata.num_samples > slab.capacity_samples()) {
    return std::unexpected(make_store_error(
        AcquisitionErrorCode::SampleLimitExceeded,
        "Capture num_samples must be in [1, slab.capacity_samples()]"));
  }
  if (auto layout = build_bin_layout(summary.metadata); !layout.has_value()) {
    return std::unexpected(layout.error());
  }

  const bool should_persist = persist_override.value_or(
      persist_captures_.load(std::memory_order_acquire));

  summary.in_ram = true;
  summary.persisted = false;

  std::vector<SlabHandle> slabs_to_release;
  CaptureSummary stored_copy = summary;
  bool notify_worker = false;

  {
    std::scoped_lock lock(mutex_);
    const bool enqueue_persist = should_persist && !stopping_;
    summary.temporary = !enqueue_persist;
    stored_copy.temporary = summary.temporary;

    // If replacing an existing ID, remove it from ram_fifo_ first.
    if (auto existing_it = records_.find(summary.capture_id);
        existing_it != records_.end()) {
      if (existing_it->second.slab.valid()) {
        slabs_to_release.push_back(std::move(existing_it->second.slab));
      }
      std::erase(ram_fifo_, summary.capture_id);
      records_.erase(existing_it);
    }

    while (ram_fifo_.size() >= max_ram_entries_) {
      const CaptureId evict_id = std::move(ram_fifo_.front());
      ram_fifo_.pop_front();
      if (auto evict_it = records_.find(evict_id); evict_it != records_.end()) {
        if (evict_it->second.slab.valid()) {
          slabs_to_release.push_back(std::move(evict_it->second.slab));
        }
        evict_it->second.summary.in_ram = false;
        if (evict_it->second.is_gone() && !evict_it->second.deleting_files) {
          records_.erase(evict_it);
        }
      }
    }

    const std::uint64_t order = ++next_insert_order_;
    CaptureId id_key = summary.capture_id;

    if (enqueue_persist) {
      persist_queue_.push_back(PersistJob{
          .capture_id = id_key,
          .summary = summary,
          .slab = slab,
      });
      notify_worker = true;
    }

    ram_fifo_.push_back(id_key);
    records_.insert_or_assign(std::move(id_key),
                              Record{
                                  .summary = std::move(summary),
                                  .slab = std::move(slab),
                                  .insert_order = order,
                                  .persist_pending = enqueue_persist,
                              });
  }

  // Drop evicted slabs strictly outside mutex_.
  slabs_to_release.clear();

  if (notify_worker) {
    persist_cv_.notify_one();
  }
  return stored_copy;
}

bool CaptureStore::evict_oldest_ram_entry() {
  SlabHandle evicted_slab;
  bool evicted = false;
  {
    std::scoped_lock lock(mutex_);
    if (ram_fifo_.empty()) {
      return false;
    }
    const CaptureId evict_id = std::move(ram_fifo_.front());
    ram_fifo_.pop_front();
    if (auto it = records_.find(evict_id); it != records_.end()) {
      evicted_slab = std::move(it->second.slab);
      it->second.summary.in_ram = false;
      if (it->second.is_gone() && !it->second.deleting_files) {
        records_.erase(it);
      }
      evicted = true;
    }
  }
  evicted_slab.reset();
  return evicted;
}

bool CaptureStore::evict_oldest_unpinned_ram_entry() {
  SlabHandle evicted_slab;
  bool evicted = false;
  {
    std::scoped_lock lock(mutex_);
    for (auto fifo_it = ram_fifo_.begin(); fifo_it != ram_fifo_.end();) {
      auto rec_it = records_.find(*fifo_it);
      if (rec_it == records_.end()) {
        fifo_it = ram_fifo_.erase(fifo_it);
        continue;
      }
      if (!rec_it->second.slab.valid()) {
        rec_it->second.summary.in_ram = false;
        fifo_it = ram_fifo_.erase(fifo_it);
        continue;
      }
      // Skip entries pinned by active CaptureViewRefs, open RAM streams, or
      // pending background persistence jobs.
      if (rec_it->second.persist_pending ||
          rec_it->second.slab.use_count() != 1U) {
        ++fifo_it;
        continue;
      }
      evicted_slab = std::move(rec_it->second.slab);
      rec_it->second.summary.in_ram = false;
      if (rec_it->second.is_gone() && !rec_it->second.deleting_files) {
        records_.erase(rec_it);
      }
      ram_fifo_.erase(fifo_it);
      evicted = true;
      break;
    }
  }
  evicted_slab.reset();
  return evicted;
}

void CaptureStore::release_ram_slabs() {
  std::vector<SlabHandle> slabs_to_release;
  {
    std::scoped_lock lock(mutex_);
    slabs_to_release.reserve(ram_fifo_.size());
    for (const auto& id : ram_fifo_) {
      if (auto it = records_.find(id); it != records_.end()) {
        if (it->second.slab.valid()) {
          slabs_to_release.push_back(std::move(it->second.slab));
        }
        it->second.summary.in_ram = false;
        if (it->second.is_gone() && !it->second.deleting_files) {
          records_.erase(it);
        }
      }
    }
    ram_fifo_.clear();
  }
  slabs_to_release.clear();
}

AcquisitionResult<CaptureViewRef> CaptureStore::get_capture_view(
    std::string_view capture_id) {
  if (!is_valid_capture_id(capture_id)) {
    return std::unexpected(make_store_error(
        AcquisitionErrorCode::InvalidCaptureId, "Invalid capture_id"));
  }

  std::optional<SampleMetadata> known_meta;
  {
    std::unique_lock lock(mutex_);
    auto it = records_.find(capture_id);
    if (it != records_.end() &&
        !(it->second.summary.in_ram && it->second.slab.valid()) &&
        it->second.persist_pending) {
      // Wait for in-flight background persistence to finish so a capture
      // evicted from RAM mid-persistence never returns transient
      // CaptureNotFound.
      idle_cv_.wait(lock, [&]() {
        const auto cur = records_.find(capture_id);
        return cur == records_.end() || !cur->second.persist_pending ||
               (cur->second.summary.in_ram && cur->second.slab.valid());
      });
      it = records_.find(capture_id);
    }
    if (it != records_.end()) {
      if (it->second.summary.in_ram && it->second.slab.valid()) {
        return CaptureViewRef::from_slab(it->second.slab,
                                         it->second.summary.metadata);
      }
      if (it->second.is_gone()) {
        return std::unexpected(deleted_capture_error());
      }
      known_meta = it->second.summary.metadata;
    }
  }

  if (!known_meta.has_value()) {
    auto loaded = load_metadata_from_disk(capture_id);
    if (!loaded.has_value()) {
      return std::unexpected(loaded.error());
    }
    known_meta = loaded->metadata;

    std::scoped_lock lock(mutex_);
    if (!records_.contains(capture_id)) {
      const std::uint64_t order = ++next_insert_order_;
      CaptureId key(capture_id);
      records_.emplace(std::move(key), Record{
                                           .summary = std::move(*loaded),
                                           .slab = {},
                                           .insert_order = order,
                                           .persist_pending = false,
                                       });
    }
  }

  return mmap_capture_from_disk(capture_id, *known_meta);
}

AcquisitionResult<CaptureSummary> CaptureStore::get_metadata(
    std::string_view capture_id) {
  if (!is_valid_capture_id(capture_id)) {
    return std::unexpected(make_store_error(
        AcquisitionErrorCode::InvalidCaptureId, "Invalid capture_id"));
  }

  {
    std::scoped_lock lock(mutex_);
    if (auto it = records_.find(capture_id); it != records_.end()) {
      if (it->second.is_gone()) {
        return std::unexpected(deleted_capture_error());
      }
      return it->second.summary;
    }
  }

  auto loaded = load_metadata_from_disk(capture_id);
  if (!loaded.has_value()) {
    return std::unexpected(loaded.error());
  }

  {
    std::scoped_lock lock(mutex_);
    if (!records_.contains(capture_id)) {
      const std::uint64_t order = ++next_insert_order_;
      CaptureId key(capture_id);
      records_.emplace(std::move(key), Record{
                                           .summary = *loaded,
                                           .slab = {},
                                           .insert_order = order,
                                           .persist_pending = false,
                                       });
    }
  }
  return loaded;
}

CaptureListResult CaptureStore::list_captures() const {
  struct SortItem {
    std::uint64_t captured_at_ns = 0;
    std::uint64_t insert_order = 0;
    CaptureListItem item;
  };

  std::vector<SortItem> items;
  {
    std::scoped_lock lock(mutex_);
    items.reserve(records_.size());
    for (const auto& [id, rec] : records_) {
      if (rec.is_gone()) {
        continue;
      }
      CaptureListItem item;
      item.capture_id = rec.summary.capture_id;
      item.captured_at_ns = rec.summary.metadata.captured_at_ns;
      item.config_revision = rec.summary.config_revision;
      item.sample_rate_hz = rec.summary.metadata.sample_rate_hz;
      item.num_samples = rec.summary.metadata.num_samples;
      item.persisted = rec.summary.persisted;
      item.in_ram = rec.summary.in_ram;
      item.temporary = rec.summary.temporary;
      item.save_failed = rec.summary.save_failed;
      item.source = rec.summary.source;

      item.analog_channels.reserve(rec.summary.metadata.analog_scales.size());
      for (const auto& scale : rec.summary.metadata.analog_scales) {
        item.analog_channels.push_back(scale.channel);
      }
      std::ranges::sort(item.analog_channels);

      item.digital_ports = rec.summary.metadata.enabled_digital_ports;
      std::ranges::sort(item.digital_ports);

      items.push_back(SortItem{
          .captured_at_ns = item.captured_at_ns,
          .insert_order = rec.insert_order,
          .item = std::move(item),
      });
    }
  }

  std::ranges::sort(items, [](const SortItem& a, const SortItem& b) {
    if (a.captured_at_ns != b.captured_at_ns) {
      return a.captured_at_ns > b.captured_at_ns;
    }
    if (a.insert_order != b.insert_order) {
      return a.insert_order > b.insert_order;
    }
    return a.item.capture_id > b.item.capture_id;
  });

  CaptureListResult result;
  result.captures.reserve(items.size());
  for (auto& entry : items) {
    result.captures.push_back(std::move(entry.item));
  }
  return result;
}

AcquisitionResult<RawCaptureStreamInfo> CaptureStore::open_raw_stream(
    std::string_view capture_id, RawCapturePart part) {
  if (!is_valid_capture_id(capture_id)) {
    return std::unexpected(make_store_error(
        AcquisitionErrorCode::InvalidCaptureId, "Invalid capture_id"));
  }

  std::optional<CaptureSummary> ram_summary;
  SlabHandle ram_slab;
  bool try_disk_first = true;

  {
    std::unique_lock lock(mutex_);
    auto it = records_.find(capture_id);
    if (it != records_.end() &&
        !(it->second.summary.in_ram && it->second.slab.valid()) &&
        it->second.persist_pending) {
      idle_cv_.wait(lock, [&]() {
        const auto cur = records_.find(capture_id);
        return cur == records_.end() || !cur->second.persist_pending ||
               (cur->second.summary.in_ram && cur->second.slab.valid());
      });
      it = records_.find(capture_id);
    }
    if (it != records_.end()) {
      if (it->second.summary.in_ram && it->second.slab.valid()) {
        ram_summary = it->second.summary;
        ram_slab = it->second.slab;
        try_disk_first = it->second.summary.persisted;
      } else if (it->second.is_gone()) {
        return std::unexpected(deleted_capture_error());
      }
    }
  }

  const std::string content_type = (part == RawCapturePart::Bin)
                                       ? "application/octet-stream"
                                       : "application/json";

  if (try_disk_first) {
    auto disk_stream =
        open_disk_raw_stream(data_dir_, capture_id, part, content_type);
    if (disk_stream.has_value()) {
      return disk_stream;
    }
    if (disk_stream.error().code == AcquisitionErrorCode::InvalidCaptureId ||
        !ram_summary.has_value()) {
      return std::unexpected(disk_stream.error());
    }
  }

  if (!ram_summary.has_value() || !ram_slab.valid()) {
    return std::unexpected(make_store_error(
        AcquisitionErrorCode::CaptureNotFound, "Capture not found"));
  }

  return open_ram_raw_stream(capture_id, part, content_type, *ram_summary,
                             std::move(ram_slab));
}

AcquisitionResult<RawCaptureChunk> CaptureStore::read_raw_chunk(
    std::string_view capture_id, RawCapturePart part, std::uint64_t offset,
    std::size_t max_bytes) {
  auto stream = open_raw_stream(capture_id, part);
  if (!stream.has_value()) {
    return std::unexpected(stream.error());
  }
  return stream->read_chunk(offset, max_bytes);
}

bool CaptureStore::flush_persistence(std::chrono::milliseconds timeout) {
  std::unique_lock lock(mutex_);
  return idle_cv_.wait_for(lock, timeout, [this]() {
    return persist_queue_.empty() && active_persist_jobs_ == 0U;
  });
}

void CaptureStore::stop() {
  {
    std::scoped_lock lock(mutex_);
    stopping_ = true;
  }
  persist_cv_.notify_all();
  if (worker_.joinable()) {
    worker_.join();
  }
}

void CaptureStore::scan_existing_captures() {
  auto dir = open_confined_dir(data_dir_, false,
                               AcquisitionErrorCode::PersistenceFailed);
  if (!dir.has_value()) {
    return;
  }

  std::error_code ec;
  for (const auto& entry :
       std::filesystem::directory_iterator(dir->canonical_path, ec)) {
    if (ec) {
      break;
    }
    const auto status = entry.symlink_status(ec);
    if (ec || status.type() != std::filesystem::file_type::regular) {
      continue;
    }
    const std::string filename = entry.path().filename().string();
    constexpr std::string_view kJsonExt = ".json";
    if (filename.size() <= kJsonExt.size() || !filename.ends_with(kJsonExt)) {
      continue;
    }
    const std::string capture_id =
        filename.substr(0U, filename.size() - kJsonExt.size());
    if (!is_valid_capture_id(capture_id)) {
      continue;
    }

    auto meta_res = load_metadata_from_disk(capture_id);
    if (!meta_res.has_value()) {
      continue;
    }

    auto bin_file = open_confined_readonly(*dir, capture_id, ".bin");
    if (!bin_file.has_value()) {
      continue;
    }
    if (auto hdr = read_and_validate_bin_header(
            bin_file->fd.get(), bin_file->size_bytes, &meta_res->metadata);
        !hdr.has_value()) {
      continue;
    }

    std::error_code size_ec;
    const std::uint64_t json_bytes = entry.file_size(size_ec);
    const std::uint64_t order = ++next_insert_order_;
    records_.insert_or_assign(
        capture_id,
        Record{
            .summary = std::move(*meta_res),
            .slab = {},
            .insert_order = order,
            .persist_pending = false,
            .disk_bytes = bin_file->size_bytes + (size_ec ? 0U : json_bytes),
        });
  }
}

void CaptureStore::worker_loop() {
  for (;;) {
    PersistJob job;
    {
      std::unique_lock lock(mutex_);
      persist_cv_.wait(lock, [this]() {
        return stopping_ || disk_limit_dirty_ || !persist_queue_.empty();
      });
      if (persist_queue_.empty()) {
        if (stopping_) {
          break;
        }
        disk_limit_dirty_ = false;
        lock.unlock();
        enforce_disk_limit();
        continue;
      }
      job = std::move(persist_queue_.front());
      persist_queue_.pop_front();
      ++active_persist_jobs_;
    }

    auto write_result = write_capture_files(job);

    // Release SlabHandle strictly outside mutex_ and before notifying idle_cv_
    // so flush_persistence() guarantees evicted slabs have already returned to
    // SlabPool.
    job.slab.reset();

    PersistCallback callback;
    {
      std::scoped_lock lock(mutex_);
      callback = persist_callback_;
      if (auto it = records_.find(job.capture_id); it != records_.end()) {
        it->second.persist_pending = false;
        if (write_result.has_value()) {
          it->second.summary.persisted = true;
          it->second.disk_bytes = *write_result;
        } else if (!it->second.summary.in_ram) {
          records_.erase(it);
        } else {
          it->second.summary.temporary = true;
          it->second.summary.save_failed = true;
        }
      }
      // Wake any reader waiting specifically on this capture's persist_pending
      // flag as soon as its files are durable on disk.
      idle_cv_.notify_all();
    }

    enforce_disk_limit();

    if (callback) {
      if (write_result.has_value()) {
        callback(job.capture_id, true, *write_result, std::nullopt);
      } else {
        callback(job.capture_id, false, 0U, write_result.error());
      }
    }

    {
      std::scoped_lock lock(mutex_);
      --active_persist_jobs_;
      if (persist_queue_.empty() && active_persist_jobs_ == 0U) {
        idle_cv_.notify_all();
      }
    }
  }
  idle_cv_.notify_all();
}

std::vector<CaptureId> CaptureStore::take_captures_over_limit_locked() {
  struct OnDisk {
    std::uint64_t captured_at_ns = 0;
    std::uint64_t insert_order = 0;
    Record* record = nullptr;
  };
  std::uint64_t total = 0;
  for (const auto& [id, rec] : records_) {
    total += rec.disk_bytes;
  }
  std::vector<CaptureId> victims;
  if (max_disk_bytes_ == 0U || total <= max_disk_bytes_) {
    return victims;
  }

  std::vector<OnDisk> on_disk;
  for (auto& [id, rec] : records_) {
    if (rec.disk_bytes > 0U) {
      on_disk.push_back(OnDisk{
          .captured_at_ns = rec.summary.metadata.captured_at_ns,
          .insert_order = rec.insert_order,
          .record = &rec,
      });
    }
  }
  std::ranges::sort(on_disk, {}, [](const OnDisk& item) {
    return std::pair(item.captured_at_ns, item.insert_order);
  });
  for (std::size_t i = 0; i + 1U < on_disk.size() && total > max_disk_bytes_;
       ++i) {
    Record& rec = *on_disk[i].record;
    total -= rec.disk_bytes;
    rec.disk_bytes = 0U;
    rec.summary.persisted = false;
    rec.summary.temporary = true;
    rec.summary.save_failed = true;
    rec.deleting_files = true;
    victims.push_back(rec.summary.capture_id);
  }
  return victims;
}

void CaptureStore::enforce_disk_limit() {
  std::vector<CaptureId> victims;
  {
    std::scoped_lock lock(mutex_);
    victims = take_captures_over_limit_locked();
  }
  if (victims.empty()) {
    return;
  }

  if (const auto dir = open_confined_dir(
          data_dir_, false, AcquisitionErrorCode::PersistenceFailed);
      dir.has_value()) {
    for (const auto& id : victims) {
      // The .bin goes first: a leftover sidecar is tiny and ignored on startup.
      for (const std::string_view suffix : {".bin", ".json"}) {
        const auto name =
            build_confined_filename(dir->canonical_path, id, suffix);
        if (name.has_value() &&
            ::unlinkat(dir->fd.get(), name->c_str(), 0) != 0 &&
            errno != ENOENT) {
          std::cerr << "[acquisition] could not delete old capture file "
                    << *name << ": " << std::strerror(errno) << '\n';
        }
      }
    }
  }

  std::scoped_lock lock(mutex_);
  for (const auto& id : victims) {
    if (const auto it = records_.find(id); it != records_.end()) {
      it->second.deleting_files = false;
      if (it->second.is_gone()) {
        records_.erase(it);
      }
    }
  }
}

AcquisitionResult<std::uint64_t> CaptureStore::write_capture_files(
    const PersistJob& job) const {
  auto dir = open_confined_dir(data_dir_, true,
                               AcquisitionErrorCode::PersistenceFailed);
  if (!dir.has_value()) {
    return std::unexpected(dir.error());
  }

  auto layout = build_bin_layout(job.summary.metadata);
  if (!layout.has_value()) {
    return std::unexpected(layout.error());
  }

  auto bin_tmp_res =
      build_confined_filename(dir->canonical_path, job.capture_id, ".bin.tmp");
  auto bin_final_res =
      build_confined_filename(dir->canonical_path, job.capture_id, ".bin");
  auto json_tmp_res =
      build_confined_filename(dir->canonical_path, job.capture_id, ".json.tmp");
  auto json_final_res =
      build_confined_filename(dir->canonical_path, job.capture_id, ".json");
  if (!bin_tmp_res.has_value() || !bin_final_res.has_value() ||
      !json_tmp_res.has_value() || !json_final_res.has_value()) {
    return std::unexpected(make_store_error(
        AcquisitionErrorCode::InvalidCaptureId, "Invalid capture_id"));
  }

  if (auto bin_res =
          write_bin_file_atomic(dir->fd.get(), *bin_tmp_res, *bin_final_res,
                                layout->header, job.slab);
      !bin_res.has_value()) {
    return std::unexpected(bin_res.error());
  }

  const std::string sidecar_json = serialize_capture_sidecar_json(job.summary);
  if (auto json_res = write_json_file_atomic(dir->fd.get(), *json_tmp_res,
                                             *json_final_res, sidecar_json);
      !json_res.has_value()) {
    return std::unexpected(json_res.error());
  }

  return layout->total_bytes + static_cast<std::uint64_t>(sidecar_json.size());
}

AcquisitionResult<CaptureSummary> CaptureStore::load_metadata_from_disk(
    std::string_view capture_id) const {
  auto dir = open_confined_dir(data_dir_, false,
                               AcquisitionErrorCode::PersistenceFailed);
  if (!dir.has_value()) {
    return std::unexpected(dir.error());
  }

  // Reject symlink escape on either .bin or .json before reading metadata.
  auto bin_name =
      build_confined_filename(dir->canonical_path, capture_id, ".bin");
  if (!bin_name.has_value()) {
    return std::unexpected(bin_name.error());
  }
  if (auto check = reject_if_symlink(dir->fd.get(), *bin_name);
      !check.has_value()) {
    return std::unexpected(check.error());
  }

  auto json_file = open_confined_readonly(*dir, capture_id, ".json");
  if (!json_file.has_value()) {
    return std::unexpected(json_file.error());
  }

  auto text = read_text_fd(json_file->fd.get(), json_file->size_bytes);
  if (!text.has_value()) {
    return std::unexpected(text.error());
  }

  auto parsed = parse_capture_sidecar_json(*text);
  if (!parsed.has_value()) {
    return std::unexpected(parsed.error());
  }
  if (parsed->capture_id != capture_id) {
    return std::unexpected(make_store_error(
        AcquisitionErrorCode::PersistenceFailed,
        "Capture sidecar capture_id does not match requested capture_id"));
  }
  return parsed;
}

AcquisitionResult<CaptureViewRef> CaptureStore::mmap_capture_from_disk(
    std::string_view capture_id, const SampleMetadata& metadata) const {
  auto dir = open_confined_dir(data_dir_, false,
                               AcquisitionErrorCode::PersistenceFailed);
  if (!dir.has_value()) {
    return std::unexpected(dir.error());
  }

  auto bin_file = open_confined_readonly(*dir, capture_id, ".bin");
  if (!bin_file.has_value()) {
    return std::unexpected(bin_file.error());
  }

  auto header_res = read_and_validate_bin_header(
      bin_file->fd.get(), bin_file->size_bytes, &metadata);
  if (!header_res.has_value()) {
    return std::unexpected(header_res.error());
  }

  if (bin_file->size_bytes > std::numeric_limits<std::size_t>::max()) {
    return std::unexpected(
        make_store_error(AcquisitionErrorCode::PersistenceFailed,
                         "Capture binary exceeds addressable size_t range"));
  }
  const auto map_length = static_cast<std::size_t>(bin_file->size_bytes);

  void* mapped = ::mmap(nullptr, map_length, PROT_READ, MAP_PRIVATE,
                        bin_file->fd.get(), 0);
  if (mapped == MAP_FAILED) {
    const int map_errno = errno;
    bin_file->fd.reset();
    return std::unexpected(
        make_errno_error(AcquisitionErrorCode::PersistenceFailed,
                         "Failed to mmap capture binary file", map_errno));
  }
  // POSIX guarantees the mapping stays valid after closing the descriptor.
  bin_file->fd.reset();

  if (mapped == nullptr) {
    return std::unexpected(
        make_store_error(AcquisitionErrorCode::PersistenceFailed,
                         "Failed to mmap capture binary file: null mapping"));
  }

  std::shared_ptr<const void> owner;
  try {
    owner =
        std::shared_ptr<const void>(mapped, MmapDeleter{.length = map_length});
  } catch (...) {
    ::munmap(mapped, map_length);
    throw;
  }

  const auto* base = static_cast<const std::uint8_t*>(owner.get());
  if ((reinterpret_cast<std::uintptr_t>(base) % kSlabAlignmentBytes) != 0U) {
    return std::unexpected(
        make_store_error(AcquisitionErrorCode::PersistenceFailed,
                         "mmap base pointer is not 64-byte aligned"));
  }

  std::array<std::span<const std::int16_t>, kAnalogChannelCount> analog_spans{};
  std::array<std::span<const std::int16_t>, kDigitalPortCount> digital_spans{};

  std::size_t offset = kSoaBinHeaderSize;
  const auto sample_count = static_cast<std::size_t>(header_res->num_samples);
  const auto stride_bytes =
      static_cast<std::size_t>(header_res->plane_stride_bytes);

  for (std::uint8_t ch = 0; ch < kAnalogChannelCount; ++ch) {
    if ((header_res->analog_channel_mask & (1U << ch)) == 0U) {
      continue;
    }
    const void* plane_void = static_cast<const void*>(base + offset);
    const auto* plane_ptr = static_cast<const std::int16_t*>(plane_void);
    analog_spans[ch] = {plane_ptr, sample_count};
    offset += stride_bytes;
  }

  for (std::uint8_t port = 0; port < kDigitalPortCount; ++port) {
    if ((header_res->digital_port_mask & (1U << port)) == 0U) {
      continue;
    }
    const void* plane_void = static_cast<const void*>(base + offset);
    const auto* plane_ptr = static_cast<const std::int16_t*>(plane_void);
    digital_spans[port] = {plane_ptr, sample_count};
    offset += stride_bytes;
  }

  return CaptureViewRef::from_backing(std::move(owner), metadata, analog_spans,
                                      digital_spans);
}

}  // namespace ws::systems::acquisition::detail
