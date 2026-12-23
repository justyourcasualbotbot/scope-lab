#ifndef SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_BINARY_WS_CODEC_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_BINARY_WS_CODEC_H_

#include <systems/acquisition/acquisition_types.h>
#include <systems/transport/transport_types.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace ws::details::transport {

// Exact Little-Endian binary WebSocket frame wire constants
// (docs/api_projection.md §4.3).
inline constexpr std::uint32_t kBinaryFrameMagic = 0x46504353U;  // "SCPF"
inline constexpr std::uint16_t kBinaryFrameVersion = 1U;
inline constexpr std::size_t kBinaryHeaderBytes = 40U;
inline constexpr std::size_t kChannelScaleRecordBytes = 16U;
inline constexpr std::size_t kMaxAnalogChannels = 4U;

inline constexpr std::uint16_t kFrameFlagClippedAny = 0x0001U;
inline constexpr std::uint16_t kFrameFlagTriggerFired = 0x0002U;
inline constexpr std::uint16_t kFrameFlagsAllowedMask = 0x0003U;

inline constexpr std::uint8_t kChannelFlagClipped = 0x01U;
inline constexpr std::uint8_t kChannelFlagAcCoupled = 0x02U;
inline constexpr std::uint8_t kChannelFlagsAllowedMask = 0x03U;

enum class BinaryFrameKind : std::uint8_t {
  PreviewEnvelope = 1,
  CaptureEnvelope = 2,
};

struct BinaryChannelScaleRecord {
  float volts_per_count = 0.0F;
  float offset_volts = 0.0F;
  std::int16_t clip_low = -32512;
  std::int16_t clip_high = 32512;
  std::uint8_t channel_index = 0;      // 0=A, 1=B, 2=C, 3=D
  std::uint8_t probe_attenuation = 1;  // 1, 10, or 100
  std::uint8_t channel_flags = 0;      // bit 0=clipped, bit 1=ac_coupled
  std::uint8_t reserved = 0;           // must be 0

  [[nodiscard]] bool operator==(const BinaryChannelScaleRecord&) const =
      default;
};

struct BinaryAnalogChannelInput {
  BinaryChannelScaleRecord scale;
  std::span<const std::int16_t> min_raw;
  std::span<const std::int16_t> max_raw;
};

struct BinaryDigitalEnvelopeInput {
  std::span<const std::uint16_t> low_mask;
  std::span<const std::uint16_t> high_mask;
  std::span<const std::uint16_t> toggle_mask;
};

struct BinaryEnvelopeFrameInput {
  BinaryFrameKind frame_kind = BinaryFrameKind::PreviewEnvelope;
  std::uint16_t digital_mask = 0;
  std::uint16_t flags = 0;
  std::uint32_t bin_count = 0;
  std::uint64_t capture_id_hash = 0;
  std::int64_t t_start_ns = 0;
  std::int64_t t_end_ns = 0;
  std::span<const BinaryAnalogChannelInput> analog_channels;
  std::optional<BinaryDigitalEnvelopeInput> digital = std::nullopt;
};

struct DecodedBinaryAnalogChannel {
  BinaryChannelScaleRecord scale;
  std::vector<std::int16_t> min_raw;
  std::vector<std::int16_t> max_raw;

  [[nodiscard]] bool operator==(const DecodedBinaryAnalogChannel&) const =
      default;
};

struct DecodedBinaryEnvelopeFrame {
  BinaryFrameKind frame_kind = BinaryFrameKind::PreviewEnvelope;
  std::uint8_t analog_mask = 0;
  std::uint16_t digital_mask = 0;
  std::uint16_t flags = 0;
  std::uint32_t bin_count = 0;
  std::uint64_t capture_id_hash = 0;
  std::int64_t t_start_ns = 0;
  std::int64_t t_end_ns = 0;
  std::vector<DecodedBinaryAnalogChannel> analog_channels;
  std::vector<std::uint16_t> digital_low_mask;
  std::vector<std::uint16_t> digital_high_mask;
  std::vector<std::uint16_t> digital_toggle_mask;

  [[nodiscard]] bool operator==(const DecodedBinaryEnvelopeFrame&) const =
      default;
};

// Standard 64-bit FNV-1a hash used for capture_id_hash in SCPF headers.
[[nodiscard]] constexpr std::uint64_t fnv1a_64(std::string_view text) noexcept {
  constexpr std::uint64_t kOffsetBasis = 14695981039346656037ULL;
  constexpr std::uint64_t kPrime = 1099511628211ULL;
  std::uint64_t hash = kOffsetBasis;
  for (const char ch : text) {
    hash ^= static_cast<std::uint64_t>(static_cast<std::uint8_t>(ch));
    hash *= kPrime;
  }
  return hash;
}

// Overflow-safe exact total wire size calculation:
//   40 + (16 * N_a) + (4 * N_a * B) + (digital_mask != 0 ? 6 * B : 0)
// Returns std::nullopt if analog_mask has reserved high bits set, bin_count ==
// 0, or arithmetic overflows size_t.
[[nodiscard]] std::optional<std::size_t> compute_binary_frame_size(
    std::uint8_t analog_mask, std::uint16_t digital_mask,
    std::uint32_t bin_count) noexcept;

// Encodes a binary SCPF v1 envelope frame directly into caller-provided `out`
// using a single resize (zero extra allocations when caller reuses capacity).
// Returns total bytes written on success.
[[nodiscard]] ws::systems::transport::TransportResult<std::size_t>
encode_binary_envelope_frame(const BinaryEnvelopeFrameInput& input,
                             std::vector<std::byte>& out);

// Convenience overload encoding an AcquisitionSystem PreviewEnvelopeReady event
// directly into a binary SCPF v1 preview frame (capture_id_hash = 0).
[[nodiscard]] ws::systems::transport::TransportResult<std::size_t>
encode_binary_envelope_frame(
    const ws::systems::acquisition::PreviewEnvelopeReady& preview,
    std::vector<std::byte>& out);

// Strictly validates and decodes a binary SCPF v1 envelope frame. Safe against
// truncated, oversized, misaligned, or malformed untrusted inputs.
[[nodiscard]] ws::systems::transport::TransportResult<
    DecodedBinaryEnvelopeFrame>
decode_binary_envelope_frame(std::span<const std::byte> frame);

}  // namespace ws::details::transport

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_BINARY_WS_CODEC_H_
