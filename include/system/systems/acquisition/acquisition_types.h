#ifndef SCOPE_LAB_SYSTEM_SYSTEMS_ACQUISITION_ACQUISITION_TYPES_H_
#define SCOPE_LAB_SYSTEM_SYSTEMS_ACQUISITION_ACQUISITION_TYPES_H_

#include <request_source.h>
#include <ws/error/error.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ws::systems::acquisition {

inline constexpr std::size_t kAnalogChannelCount = 4;
inline constexpr std::size_t kDigitalPortCount = 2;
inline constexpr std::size_t kDigitalPinsPerPort = 8;
inline constexpr std::size_t kDigitalChannelCount =
    kDigitalPortCount * kDigitalPinsPerPort;
inline constexpr std::size_t kSlabAlignmentBytes = 64;
inline constexpr std::size_t kMaxCaptureIdLength = 128;

inline constexpr std::uint8_t kChannelA = 0;
inline constexpr std::uint8_t kChannelB = 1;
inline constexpr std::uint8_t kChannelC = 2;
inline constexpr std::uint8_t kChannelD = 3;

inline constexpr std::uint8_t kDigitalPort0 = 0;
inline constexpr std::uint8_t kDigitalPort1 = 1;

// Acquisition domain error codes (1:1 with schemas/common.schema.json).
enum class AcquisitionErrorCode : std::uint8_t {
  SampleLimitExceeded,
  TimeoutOutOfRange,
  NoFreeSlab,
  CaptureNotFound,
  InvalidCaptureId,
  InvalidViewport,
  InvalidChannel,
  PersistenceFailed,
  QueueFull,
};

using AcquisitionError = ws::Error<AcquisitionErrorCode>;

template <typename T>
using AcquisitionResult = std::expected<T, AcquisitionError>;

[[nodiscard]] constexpr std::string_view to_string(
    AcquisitionErrorCode code) noexcept {
  switch (code) {
    case AcquisitionErrorCode::SampleLimitExceeded:
      return "SampleLimitExceeded";
    case AcquisitionErrorCode::TimeoutOutOfRange:
      return "TimeoutOutOfRange";
    case AcquisitionErrorCode::NoFreeSlab:
      return "NoFreeSlab";
    case AcquisitionErrorCode::CaptureNotFound:
      return "CaptureNotFound";
    case AcquisitionErrorCode::InvalidCaptureId:
      return "InvalidCaptureId";
    case AcquisitionErrorCode::InvalidViewport:
      return "InvalidViewport";
    case AcquisitionErrorCode::InvalidChannel:
      return "InvalidChannel";
    case AcquisitionErrorCode::PersistenceFailed:
      return "PersistenceFailed";
    case AcquisitionErrorCode::QueueFull:
      return "QueueFull";
  }
  return "UnknownAcquisitionErrorCode";
}

[[nodiscard]] inline std::string format_acquisition_error(
    const AcquisitionError& error) {
  return ws::format_error(
      error, [](AcquisitionErrorCode code) { return to_string(code); });
}

using CaptureId = std::string;

// Strictly validates daemon-issued capture identifiers against
// ^[A-Za-z0-9._-]+$ with length in [1, 128], explicitly forbidding '/', '\\',
// "..", ".", and NUL ('\0').
[[nodiscard]] constexpr bool is_valid_capture_id(std::string_view id) noexcept {
  if (id.empty() || id.size() > kMaxCaptureIdLength) {
    return false;
  }
  if (id == "." || id == "..") {
    return false;
  }
  if (id.find("..") != std::string_view::npos) {
    return false;
  }
  return std::ranges::all_of(id, [](const char ch) noexcept {
    if (ch == '\0' || ch == '/' || ch == '\\') {
      return false;
    }
    const bool is_upper = (ch >= 'A' && ch <= 'Z');
    const bool is_lower = (ch >= 'a' && ch <= 'z');
    const bool is_digit = (ch >= '0' && ch <= '9');
    const bool is_punct = (ch == '.' || ch == '_' || ch == '-');
    return is_upper || is_lower || is_digit || is_punct;
  });
}

[[nodiscard]] constexpr std::string_view analog_channel_name(
    std::uint8_t channel) noexcept {
  switch (channel) {
    case kChannelA:
      return "A";
    case kChannelB:
      return "B";
    case kChannelC:
      return "C";
    case kChannelD:
      return "D";
    default:
      return "UNKNOWN";
  }
}

[[nodiscard]] constexpr std::optional<std::uint8_t> parse_analog_channel(
    std::string_view name) noexcept {
  if (name == "A") {
    return kChannelA;
  }
  if (name == "B") {
    return kChannelB;
  }
  if (name == "C") {
    return kChannelC;
  }
  if (name == "D") {
    return kChannelD;
  }
  return std::nullopt;
}

[[nodiscard]] constexpr std::string_view digital_port_name(
    std::uint8_t port) noexcept {
  switch (port) {
    case kDigitalPort0:
      return "PORT0";
    case kDigitalPort1:
      return "PORT1";
    default:
      return "UNKNOWN";
  }
}

[[nodiscard]] constexpr std::optional<std::uint8_t> parse_digital_port(
    std::string_view name) noexcept {
  if (name == "PORT0") {
    return kDigitalPort0;
  }
  if (name == "PORT1") {
    return kDigitalPort1;
  }
  return std::nullopt;
}

enum class SignalCoupling : std::uint8_t {
  Dc,
  Ac,
};

[[nodiscard]] constexpr std::string_view to_string(
    SignalCoupling coupling) noexcept {
  switch (coupling) {
    case SignalCoupling::Dc:
      return "DC";
    case SignalCoupling::Ac:
      return "AC";
  }
  return "UNKNOWN";
}

// Linear ADC-to-volts scaling metadata matching schemas/common.schema.json
// ChannelScale and ws::systems::hardware::HardwareChannelScale.
// Conversion formula:
//   volts = static_cast<double>(raw_count) * volts_per_count + offset_volts
// where volts_per_count and offset_volts already include probe_attenuation.
struct ChannelScale {
  std::uint8_t channel = kChannelA;
  double volts_per_count = 0.0;
  double offset_volts = 0.0;
  std::uint32_t range_mv = 2000;
  std::uint16_t probe_attenuation = 1;
  SignalCoupling coupling = SignalCoupling::Dc;
  std::int16_t clip_low = -32512;
  std::int16_t clip_high = 32512;

  [[nodiscard]] constexpr double raw_to_volts(
      std::int16_t raw_count) const noexcept {
    return (static_cast<double>(raw_count) * volts_per_count) + offset_volts;
  }

  [[nodiscard]] constexpr bool is_clipped(
      std::int16_t raw_count) const noexcept {
    return raw_count <= clip_low || raw_count >= clip_high;
  }

  [[nodiscard]] bool operator==(const ChannelScale&) const = default;
};

struct SampleMetadata {
  CaptureId capture_id;
  std::uint64_t captured_at_ns = 0;
  double sample_rate_hz = 0.0;
  double sample_interval_ns = 0.0;
  std::uint64_t num_samples = 0;
  std::uint64_t trigger_index = 0;
  std::int64_t t_start_ns = 0;
  std::int64_t t_end_ns = 0;
  std::uint8_t resolution_bits = 12;
  bool trigger_fired = false;
  std::vector<ChannelScale> analog_scales;
  std::vector<std::uint8_t> enabled_digital_ports;

  [[nodiscard]] const ChannelScale* find_analog_scale(
      std::uint8_t channel) const noexcept {
    for (const auto& scale : analog_scales) {
      if (scale.channel == channel) {
        return &scale;
      }
    }
    return nullptr;
  }

  [[nodiscard]] bool has_digital_port(std::uint8_t port) const noexcept {
    return std::ranges::any_of(
        enabled_digital_ports,
        [port](const std::uint8_t enabled_port) noexcept {
          return enabled_port == port;
        });
  }

  [[nodiscard]] bool operator==(const SampleMetadata&) const = default;
};

struct AnalogStats {
  std::uint8_t channel = kChannelA;
  double min_v = 0.0;
  double max_v = 0.0;
  double mean_v = 0.0;
  bool clipped = false;

  [[nodiscard]] bool operator==(const AnalogStats&) const = default;
};

struct DigitalPortSummary {
  std::uint8_t port = kDigitalPort0;
  std::uint64_t transition_count = 0;
  std::uint8_t active_pin_mask = 0;

  [[nodiscard]] bool operator==(const DigitalPortSummary&) const = default;
};

struct AnalogEnvelopeBin {
  std::int16_t min_raw = 0;
  std::int16_t max_raw = 0;
  double min_v = 0.0;
  double max_v = 0.0;

  [[nodiscard]] bool operator==(const AnalogEnvelopeBin&) const = default;
};

struct AnalogEnvelopeSeries {
  std::uint8_t channel = kChannelA;
  ChannelScale scale;
  std::vector<double> min_v;
  std::vector<double> max_v;
  // Optional raw ADC min/max arrays populated for zero-overhead binary WS
  // frames.
  std::vector<std::int16_t> min_raw;
  std::vector<std::int16_t> max_raw;
  bool clipped = false;

  [[nodiscard]] bool operator==(const AnalogEnvelopeSeries&) const = default;
};

struct DigitalEnvelopeBin {
  std::uint16_t low_mask = 0;
  std::uint16_t high_mask = 0;
  std::uint16_t toggle_mask = 0;

  [[nodiscard]] bool operator==(const DigitalEnvelopeBin&) const = default;
};

struct DigitalEnvelopeSeries {
  std::vector<std::uint16_t> low_mask;
  std::vector<std::uint16_t> high_mask;
  std::vector<std::uint16_t> toggle_mask;

  [[nodiscard]] bool operator==(const DigitalEnvelopeSeries&) const = default;
};

struct DigitalTransition {
  std::int64_t timestamp_ns = 0;
  std::uint16_t bitmask = 0;

  [[nodiscard]] bool operator==(const DigitalTransition&) const = default;
};

struct CaptureSummary {
  CaptureId capture_id;
  std::optional<std::string> request_id = std::nullopt;
  bool deduplicated = false;
  std::uint64_t config_revision = 0;
  SampleMetadata metadata;
  std::vector<AnalogStats> analog_stats;
  std::vector<DigitalPortSummary> digital_summary;
  bool persisted = false;
  bool in_ram = true;
  // Only in memory, and nothing will write it to disk. False while a write is
  // queued or running.
  bool temporary = false;
  // It should be on disk, but writing it failed or its files are gone.
  bool save_failed = false;
  std::optional<ws::RequestSource> source = std::nullopt;

  [[nodiscard]] bool operator==(const CaptureSummary&) const = default;
};

struct CaptureListItem {
  CaptureId capture_id;
  std::uint64_t captured_at_ns = 0;
  std::uint64_t config_revision = 0;
  double sample_rate_hz = 0.0;
  std::uint64_t num_samples = 0;
  std::vector<std::uint8_t> analog_channels;
  std::vector<std::uint8_t> digital_ports;
  bool persisted = false;
  bool in_ram = false;
  bool temporary = false;
  bool save_failed = false;
  std::optional<ws::RequestSource> source = std::nullopt;

  [[nodiscard]] bool operator==(const CaptureListItem&) const = default;
};

struct CaptureListResult {
  std::vector<CaptureListItem> captures;

  [[nodiscard]] bool operator==(const CaptureListResult&) const = default;
};

struct EnvelopePayload {
  CaptureId capture_id;
  std::int64_t t_start_ns = 0;
  std::int64_t t_end_ns = 0;
  std::uint32_t bin_count = 0;
  double sample_rate_hz = 0.0;
  std::vector<AnalogEnvelopeSeries> analog;
  std::optional<DigitalEnvelopeSeries> digital_envelope = std::nullopt;
  // Every digital level change in the window, in time order, when requested
  // with include_transitions. digital_rle_truncated: later changes were cut
  // off.
  std::vector<DigitalTransition> digital_rle;
  bool digital_rle_truncated = false;

  [[nodiscard]] bool operator==(const EnvelopePayload&) const = default;
};

struct SliceRequest {
  CaptureId capture_id;
  std::optional<std::int64_t> t_start_ns = std::nullopt;
  std::optional<std::int64_t> t_end_ns = std::nullopt;
  std::optional<std::uint32_t> bins = std::nullopt;
  std::vector<std::string> channels;
  std::string source_tool;
  bool is_agent_inspection = false;
  bool include_transitions = false;

  [[nodiscard]] bool operator==(const SliceRequest&) const = default;
};

struct SliceResult {
  EnvelopePayload envelope;
  std::vector<AnalogStats> analog_stats;
  std::vector<DigitalPortSummary> digital_summary;

  [[nodiscard]] bool operator==(const SliceResult&) const = default;
};

enum class LogicSourceKind : std::uint8_t {
  DigitalPin,
  AnalogSchmitt,
};

[[nodiscard]] constexpr std::string_view to_string(
    LogicSourceKind kind) noexcept {
  switch (kind) {
    case LogicSourceKind::DigitalPin:
      return "digital_pin";
    case LogicSourceKind::AnalogSchmitt:
      return "analog_schmitt";
  }
  return "unknown";
}

struct LogicSourceSpec {
  LogicSourceKind kind = LogicSourceKind::DigitalPin;
  std::uint8_t digital_pin = 0;
  std::uint8_t analog_channel = kChannelA;
  double v_low = 0.8;
  double v_high = 2.0;

  [[nodiscard]] bool operator==(const LogicSourceSpec&) const = default;
};

struct AgentInspectionEvent {
  CaptureId capture_id;
  std::int64_t t_start_ns = 0;
  std::int64_t t_end_ns = 0;
  std::vector<std::string> channels;
  std::uint32_t bins = 0;
  std::string source_tool;
  std::optional<std::string> summary = std::nullopt;

  [[nodiscard]] bool operator==(const AgentInspectionEvent&) const = default;
};

enum class RawCapturePart : std::uint8_t {
  Bin,
  Json,
};

[[nodiscard]] constexpr std::string_view to_string(
    RawCapturePart part) noexcept {
  switch (part) {
    case RawCapturePart::Bin:
      return "bin";
    case RawCapturePart::Json:
      return "json";
  }
  return "unknown";
}

struct RawCaptureChunk {
  std::uint64_t offset_bytes = 0;
  std::vector<std::uint8_t> data;
  bool eof = false;

  [[nodiscard]] bool operator==(const RawCaptureChunk&) const = default;
};

struct RawCaptureStreamInfo {
  CaptureId capture_id;
  RawCapturePart part = RawCapturePart::Bin;
  std::string content_type;
  std::uint64_t total_bytes = 0;
  std::function<AcquisitionResult<RawCaptureChunk>(std::uint64_t offset,
                                                   std::size_t max_bytes)>
      read_chunk;
};

// ---------------------------------------------------------------------------
// Zero-copy RAII ref-counted SlabHandle & read-only CaptureViewRef
// ---------------------------------------------------------------------------

enum class SlabKind : std::uint8_t {
  Preview,
  Capture,
};

[[nodiscard]] constexpr std::string_view to_string(SlabKind kind) noexcept {
  switch (kind) {
    case SlabKind::Preview:
      return "preview";
    case SlabKind::Capture:
      return "capture";
  }
  return "unknown";
}

// Pre-allocated fixed-slot control block owned by SlabPool. Cache-line aligned
// to prevent false sharing between concurrent pin/unpin operations.
struct alignas(kSlabAlignmentBytes) SlabControlBlock {
  using ReleaseFn = void (*)(SlabControlBlock* block) noexcept;

  std::atomic<std::uint32_t> ref_count{0};
  SlabKind kind = SlabKind::Capture;
  std::uint32_t slot_index = 0;
  std::size_t capacity_samples = 0;
  std::array<std::int16_t*, kAnalogChannelCount> analog_ptrs{};
  std::array<std::int16_t*, kDigitalPortCount> digital_ptrs{};
  void* owner = nullptr;
  ReleaseFn release_fn = nullptr;
};

// Structural equivalent to ws::systems::hardware::CaptureBufferTarget so
// SlabHandle::as_capture_buffer_target() remains 100% self-contained under
// scope_lab::user_headers while instantiating directly to
// hardware::CaptureBufferTarget when callers pass that template argument.
struct SlabBufferSpans {
  std::array<std::span<std::int16_t>, kAnalogChannelCount> analog{};
  std::array<std::span<std::int16_t>, kDigitalPortCount> digital{};
};

// Lightweight atomic-ref-counted handle referencing a fixed-slot
// SlabControlBlock inside SlabPool. Performs zero heap allocations across
// copy, move, pin, unpin, and release.
class SlabHandle {
 public:
  SlabHandle() noexcept = default;

  // Adopts ownership of a control block whose ref_count has already been set
  // to >= 1 by its owning SlabPool.
  [[nodiscard]] static SlabHandle adopt(SlabControlBlock* block) noexcept {
    return SlabHandle(block);
  }

  SlabHandle(const SlabHandle& other) noexcept : block_(other.block_) {
    if (block_ != nullptr) {
      block_->ref_count.fetch_add(1U, std::memory_order_relaxed);
    }
  }

  SlabHandle(SlabHandle&& other) noexcept
      : block_(std::exchange(other.block_, nullptr)) {}

  SlabHandle& operator=(const SlabHandle& other) noexcept {
    if (this == &other) {
      return *this;
    }
    if (other.block_ != nullptr) {
      other.block_->ref_count.fetch_add(1U, std::memory_order_relaxed);
    }
    reset();
    block_ = other.block_;
    return *this;
  }

  SlabHandle& operator=(SlabHandle&& other) noexcept {
    if (this == &other) {
      return *this;
    }
    reset();
    block_ = std::exchange(other.block_, nullptr);
    return *this;
  }

  ~SlabHandle() { reset(); }

  void reset() noexcept {
    if (block_ != nullptr) {
      SlabControlBlock* released = std::exchange(block_, nullptr);
      if (released->ref_count.fetch_sub(1U, std::memory_order_acq_rel) == 1U) {
        if (released->release_fn != nullptr) {
          released->release_fn(released);
        }
      }
    }
  }

  [[nodiscard]] bool valid() const noexcept { return block_ != nullptr; }
  [[nodiscard]] explicit operator bool() const noexcept { return valid(); }

  [[nodiscard]] SlabKind kind() const noexcept {
    return block_ != nullptr ? block_->kind : SlabKind::Capture;
  }

  [[nodiscard]] std::uint32_t slot_index() const noexcept {
    return block_ != nullptr ? block_->slot_index : 0U;
  }

  [[nodiscard]] std::size_t capacity_samples() const noexcept {
    return block_ != nullptr ? block_->capacity_samples : 0U;
  }

  [[nodiscard]] std::uint32_t use_count() const noexcept {
    return block_ != nullptr ? block_->ref_count.load(std::memory_order_acquire)
                             : 0U;
  }

  [[nodiscard]] std::span<std::int16_t> analog_span(
      std::size_t channel) const noexcept {
    if (block_ == nullptr || channel >= kAnalogChannelCount) {
      return {};
    }
    return {block_->analog_ptrs[channel], block_->capacity_samples};
  }

  [[nodiscard]] std::span<const std::int16_t> const_analog_span(
      std::size_t channel) const noexcept {
    if (block_ == nullptr || channel >= kAnalogChannelCount) {
      return {};
    }
    return {block_->analog_ptrs[channel], block_->capacity_samples};
  }

  [[nodiscard]] std::span<std::int16_t> digital_span(
      std::size_t port) const noexcept {
    if (block_ == nullptr || port >= kDigitalPortCount) {
      return {};
    }
    return {block_->digital_ptrs[port], block_->capacity_samples};
  }

  [[nodiscard]] std::span<const std::int16_t> const_digital_span(
      std::size_t port) const noexcept {
    if (block_ == nullptr || port >= kDigitalPortCount) {
      return {};
    }
    return {block_->digital_ptrs[port], block_->capacity_samples};
  }

  // Returns non-owning 64-byte-aligned sample spans truncated to
  // min(num_samples, capacity_samples()). Pass
  // ws::systems::hardware::CaptureBufferTarget as BufferTarget when calling
  // HardwareSystem::ExecuteBlockCapture.
  template <typename BufferTarget = SlabBufferSpans>
  [[nodiscard]] BufferTarget as_capture_buffer_target(
      std::size_t num_samples) const noexcept {
    BufferTarget out{};
    const std::size_t cap = capacity_samples();
    const std::size_t count = num_samples < cap ? num_samples : cap;
    for (std::size_t ch = 0; ch < kAnalogChannelCount; ++ch) {
      out.analog[ch] = analog_span(ch).first(count);
    }
    for (std::size_t port = 0; port < kDigitalPortCount; ++port) {
      out.digital[port] = digital_span(port).first(count);
    }
    return out;
  }

  [[nodiscard]] bool operator==(const SlabHandle& other) const noexcept {
    return block_ == other.block_;
  }

 private:
  explicit SlabHandle(SlabControlBlock* block) noexcept : block_(block) {}

  SlabControlBlock* block_ = nullptr;
};

// Read-only zero-copy capture view referencing either a pinned RAM SlabHandle
// or an mmap-backed owner handle (e.g. cold disk reload in CaptureStore)
// together with its SampleMetadata.
class CaptureViewRef {
 public:
  CaptureViewRef() = default;

  [[nodiscard]] static CaptureViewRef from_slab(SlabHandle slab,
                                                SampleMetadata metadata) {
    CaptureViewRef view;
    if (!slab.valid()) {
      return view;
    }
    const std::size_t cap = slab.capacity_samples();
    const std::size_t count =
        metadata.num_samples < cap
            ? static_cast<std::size_t>(metadata.num_samples)
            : cap;
    for (const auto& scale : metadata.analog_scales) {
      if (scale.channel < kAnalogChannelCount) {
        view.analog_[scale.channel] =
            slab.const_analog_span(scale.channel).first(count);
      }
    }
    for (const auto port : metadata.enabled_digital_ports) {
      if (port < kDigitalPortCount) {
        view.digital_[port] = slab.const_digital_span(port).first(count);
      }
    }
    view.slab_ = std::move(slab);
    view.metadata_ = std::move(metadata);
    return view;
  }

  [[nodiscard]] static CaptureViewRef from_backing(
      std::shared_ptr<const void> backing_owner, SampleMetadata metadata,
      std::array<std::span<const std::int16_t>, kAnalogChannelCount> analog,
      std::array<std::span<const std::int16_t>, kDigitalPortCount> digital) {
    CaptureViewRef view;
    if (backing_owner == nullptr) {
      return view;
    }
    view.backing_owner_ = std::move(backing_owner);
    view.metadata_ = std::move(metadata);
    view.analog_ = analog;
    view.digital_ = digital;
    return view;
  }

  [[nodiscard]] bool valid() const noexcept {
    return slab_.valid() || backing_owner_ != nullptr;
  }

  [[nodiscard]] explicit operator bool() const noexcept { return valid(); }

  [[nodiscard]] bool is_in_ram() const noexcept { return slab_.valid(); }

  [[nodiscard]] const SampleMetadata& metadata() const noexcept {
    return metadata_;
  }

  [[nodiscard]] std::uint64_t num_samples() const noexcept {
    return metadata_.num_samples;
  }

  [[nodiscard]] std::span<const std::int16_t> analog_span(
      std::size_t channel) const noexcept {
    if (channel >= kAnalogChannelCount) {
      return {};
    }
    return analog_[channel];
  }

  [[nodiscard]] std::span<const std::int16_t> digital_span(
      std::size_t port) const noexcept {
    if (port >= kDigitalPortCount) {
      return {};
    }
    return digital_[port];
  }

  [[nodiscard]] const SlabHandle& slab_handle() const noexcept { return slab_; }

 private:
  SlabHandle slab_;
  std::shared_ptr<const void> backing_owner_;
  SampleMetadata metadata_;
  std::array<std::span<const std::int16_t>, kAnalogChannelCount> analog_{};
  std::array<std::span<const std::int16_t>, kDigitalPortCount> digital_{};
};

// ---------------------------------------------------------------------------
// Structured capture error & asynchronous submission carrier
// ---------------------------------------------------------------------------

// Structured error carrier for RequestCapture / CaptureFailed preserving any
// originating upstream domain & machine-readable error code (for example
// upstream_domain = "hardware", upstream_code = "ManualLockActive") without
// scraping human-readable message text or introducing cross-system includes
// into acquisition_types.h.
//
// Contract: wire_domain() and wire_code() are the canonical machine-readable
// error identifiers whenever is_upstream_error() is true (in which case
// error.code may carry a sentinel such as CaptureNotFound). Callers should
// only switch on error.code when !is_upstream_error().
struct CaptureError {
  AcquisitionError error;
  std::optional<std::string> upstream_domain = std::nullopt;
  std::optional<std::string> upstream_code = std::nullopt;

  [[nodiscard]] bool is_upstream_error() const noexcept {
    return upstream_code.has_value() && !upstream_code->empty();
  }

  [[nodiscard]] std::string_view wire_code() const noexcept {
    if (upstream_code.has_value() && !upstream_code->empty()) {
      return *upstream_code;
    }
    return to_string(error.code);
  }

  [[nodiscard]] std::string_view wire_domain() const noexcept {
    if (upstream_domain.has_value() && !upstream_domain->empty()) {
      return *upstream_domain;
    }
    return "acquisition";
  }

  [[nodiscard]] static CaptureError from_acquisition(AcquisitionError err) {
    return CaptureError{
        .error = std::move(err),
        .upstream_domain = std::nullopt,
        .upstream_code = std::nullopt,
    };
  }

  [[nodiscard]] bool operator==(const CaptureError&) const = default;
};

using CaptureResult = std::expected<CaptureSummary, CaptureError>;

// Formats CaptureError using the canonical ws::format_error layout:
//   "<wire_code>: <message> [<source>]"
// where <source> falls back to wire_domain() if error.source is empty.
[[nodiscard]] inline std::string format_capture_error(const CaptureError& err) {
  AcquisitionError formatted_err = err.error;
  if (!formatted_err.source.has_value() || formatted_err.source->empty()) {
    formatted_err.source = std::string(err.wire_domain());
  }
  return ws::format_error(formatted_err, [&err](AcquisitionErrorCode) noexcept {
    return err.wire_code();
  });
}

// Non-blocking admission handle returned promptly by RequestCapture so
// acquisition.work never blocks on hardware waits and concurrent duplicate
// request_id retries immediately attach in-flight or hit the completed cache.
struct CaptureSubmission {
  std::shared_future<CaptureResult> future;
  bool deduplicated = false;
  // Identifies the queued capture for CancelQueuedCapture. Zero when this
  // caller does not own it (deduplicated request_id retries).
  std::uint64_t submission_id = 0;

  [[nodiscard]] bool valid() const noexcept { return future.valid(); }

  // Waits up to timeout for capture completion. On wait timeout, returns an
  // upstream CaptureError (is_upstream_error() == true, wire_domain() ==
  // "hardware", wire_code() == "CaptureTimeout"); always inspect wire_domain()
  // and wire_code() when is_upstream_error() is true and only switch on
  // error.code when !is_upstream_error().
  [[nodiscard]] CaptureResult wait_for(
      std::chrono::milliseconds timeout) const {
    if (!future.valid()) {
      return std::unexpected(CaptureError::from_acquisition(ws::make_error(
          AcquisitionErrorCode::CaptureNotFound,
          std::string("CaptureSubmission has no associated future"),
          std::string("acquisition"))));
    }
    if (future.wait_for(timeout) != std::future_status::ready) {
      return std::unexpected(CaptureError{
          .error = ws::make_error(
              AcquisitionErrorCode::CaptureNotFound,
              std::string("Timed out waiting for capture completion"),
              std::string("acquisition")),
          .upstream_domain = std::string("hardware"),
          .upstream_code = std::string("CaptureTimeout"),
      });
    }
    return future.get();
  }

  [[nodiscard]] CaptureResult get() const {
    if (!future.valid()) {
      return std::unexpected(CaptureError::from_acquisition(ws::make_error(
          AcquisitionErrorCode::CaptureNotFound,
          std::string("CaptureSubmission has no associated future"),
          std::string("acquisition"))));
    }
    return future.get();
  }
};

// ---------------------------------------------------------------------------
// AcquisitionSystem bus events
// ---------------------------------------------------------------------------

struct CaptureReady {
  CaptureSummary summary;

  [[nodiscard]] bool operator==(const CaptureReady&) const = default;
};

// Without capture_id the capture never happened. With it, the capture succeeded
// (CaptureReady came first) but could not be saved: error is PersistenceFailed.
struct CaptureFailed {
  std::optional<std::string> request_id = std::nullopt;
  AcquisitionError error;
  std::optional<std::string> upstream_domain = std::nullopt;
  std::optional<std::string> upstream_code = std::nullopt;
  std::optional<CaptureId> capture_id = std::nullopt;

  [[nodiscard]] bool is_upstream_error() const noexcept {
    return upstream_code.has_value() && !upstream_code->empty();
  }

  [[nodiscard]] std::string_view wire_code() const noexcept {
    if (upstream_code.has_value() && !upstream_code->empty()) {
      return *upstream_code;
    }
    return to_string(error.code);
  }

  [[nodiscard]] std::string_view wire_domain() const noexcept {
    if (upstream_domain.has_value() && !upstream_domain->empty()) {
      return *upstream_domain;
    }
    return "acquisition";
  }

  [[nodiscard]] bool operator==(const CaptureFailed&) const = default;
};

struct CapturePersisted {
  CaptureId capture_id;
  std::uint64_t bytes_written = 0;

  [[nodiscard]] bool operator==(const CapturePersisted&) const = default;
};

struct PreviewEnvelopeReady {
  std::uint64_t sequence = 0;
  std::uint64_t config_revision = 0;
  bool trigger_fired = false;
  SampleMetadata metadata;
  EnvelopePayload envelope;
  std::vector<AnalogStats> analog_stats;
  std::vector<DigitalPortSummary> digital_summary;

  [[nodiscard]] bool operator==(const PreviewEnvelopeReady&) const = default;
};

struct AgentInspectionRecorded {
  AgentInspectionEvent inspection;

  [[nodiscard]] bool operator==(const AgentInspectionRecorded&) const = default;
};

// ---------------------------------------------------------------------------
// AcquisitionSystem bus requests (each declares its exact Response type)
// ---------------------------------------------------------------------------

struct RequestCapture {
  using Response = AcquisitionResult<CaptureSubmission>;

  std::optional<std::uint32_t> timeout_ms = std::nullopt;
  std::optional<std::uint64_t> num_samples = std::nullopt;
  // Canonical JSON matching schemas/common.schema.json AcquisitionConfig so
  // this header remains strictly self-contained under scope_lab::user_headers.
  std::optional<std::string> config_override_json = std::nullopt;
  std::optional<std::uint64_t> expected_config_revision = std::nullopt;
  std::optional<std::string> holder_id = std::nullopt;
  std::optional<std::string> request_id = std::nullopt;
  std::optional<bool> persist = std::nullopt;
  std::optional<ws::RequestSource> source = std::nullopt;

  [[nodiscard]] bool operator==(const RequestCapture&) const = default;
};

// Withdraws a capture that has not started yet, failing its submission (and any
// attached request_id retries) with QueueFull. Returns false when the capture
// already started, finished, or is unknown; it never interrupts hardware.
struct CancelQueuedCapture {
  using Response = bool;

  std::uint64_t submission_id = 0;

  [[nodiscard]] bool operator==(const CancelQueuedCapture&) const = default;
};

enum class CancelCaptureOutcome : std::uint8_t {
  NotFound,   // No queued or running capture has this request_id.
  NotOwner,   // The capture belongs to a different holder_id.
  Withdrawn,  // Still queued; it will not run.
  Aborting,   // Running; an abort was sent to the hardware.
};

// Cancels the capture submitted with request_id on behalf of its caller. Its
// submission (and any attached retries) fails with CaptureAborted. An abort can
// miss a capture that is just being armed, so callers repeat the request until
// it stops returning Aborting.
struct CancelCapture {
  using Response = CancelCaptureOutcome;

  std::string request_id;
  std::optional<std::string> holder_id = std::nullopt;

  [[nodiscard]] bool operator==(const CancelCapture&) const = default;
};

struct GetCaptureEnvelope {
  using Response = AcquisitionResult<EnvelopePayload>;

  CaptureId capture_id;
  std::optional<std::int64_t> t_start_ns = std::nullopt;
  std::optional<std::int64_t> t_end_ns = std::nullopt;
  std::optional<std::uint32_t> bins = std::nullopt;
  std::vector<std::string> channels;
  bool include_transitions = false;

  [[nodiscard]] bool operator==(const GetCaptureEnvelope&) const = default;
};

struct GetCaptureSlice {
  using Response = AcquisitionResult<SliceResult>;

  SliceRequest request;

  [[nodiscard]] bool operator==(const GetCaptureSlice&) const = default;
};

struct ListCaptures {
  using Response = AcquisitionResult<CaptureListResult>;

  [[nodiscard]] bool operator==(const ListCaptures&) const = default;
};

struct GetCaptureMetadata {
  using Response = AcquisitionResult<CaptureSummary>;

  CaptureId capture_id;

  [[nodiscard]] bool operator==(const GetCaptureMetadata&) const = default;
};

struct OpenCaptureRawStream {
  using Response = AcquisitionResult<RawCaptureStreamInfo>;

  CaptureId capture_id;
  RawCapturePart part = RawCapturePart::Bin;

  [[nodiscard]] bool operator==(const OpenCaptureRawStream&) const = default;
};

struct GetCaptureView {
  using Response = AcquisitionResult<CaptureViewRef>;

  CaptureId capture_id;

  [[nodiscard]] bool operator==(const GetCaptureView&) const = default;
};

struct CapturePreviewFrame {
  using Response = AcquisitionResult<PreviewEnvelopeReady>;

  std::optional<std::uint32_t> bins = std::nullopt;
  std::optional<std::uint64_t> num_samples = std::nullopt;

  [[nodiscard]] bool operator==(const CapturePreviewFrame&) const = default;
};

struct StartPreviewStream {
  using Response = AcquisitionResult<void>;

  // Defaults to the configured preview_target_fps, including later changes.
  std::optional<std::uint32_t> target_fps = std::nullopt;
  std::optional<std::uint32_t> bins = std::nullopt;
  std::optional<std::uint64_t> num_samples = std::nullopt;

  [[nodiscard]] bool operator==(const StartPreviewStream&) const = default;
};

struct StopPreviewStream {
  using Response = AcquisitionResult<void>;

  [[nodiscard]] bool operator==(const StopPreviewStream&) const = default;
};

struct AcquisitionLimits {
  std::uint64_t max_samples_per_capture = 4'000'000;
  std::uint32_t preview_slab_count = 2;
  std::uint32_t capture_ring_slabs = 8;
  std::uint32_t default_envelope_bins = 1200;
  bool persist_captures = true;

  [[nodiscard]] bool operator==(const AcquisitionLimits&) const = default;
};

struct GetAcquisitionLimits {
  using Response = AcquisitionLimits;

  [[nodiscard]] bool operator==(const GetAcquisitionLimits&) const = default;
};

}  // namespace ws::systems::acquisition

#endif  // SCOPE_LAB_SYSTEM_SYSTEMS_ACQUISITION_ACQUISITION_TYPES_H_
