#include "details/systems/transport/binary_ws_codec.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace ws::details::transport {

namespace {

using ws::systems::acquisition::PreviewEnvelopeReady;
using ws::systems::acquisition::SignalCoupling;
using ws::systems::transport::TransportError;
using ws::systems::transport::TransportErrorCode;
using ws::systems::transport::TransportResult;

[[nodiscard]] TransportError make_codec_error(std::string message) {
  return ws::make_error(TransportErrorCode::BadRequest, std::move(message),
                        std::string("transport"));
}

[[nodiscard]] constexpr bool is_valid_probe_attenuation(
    std::uint8_t value) noexcept {
  return value == 1U || value == 10U || value == 100U;
}

template <typename T>
void write_le(std::byte* dst, T value) noexcept {
  if constexpr (std::endian::native == std::endian::big) {
    if constexpr (sizeof(T) == 2) {
      auto bits = std::bit_cast<std::uint16_t>(value);
      bits = std::byteswap(bits);
      std::memcpy(dst, &bits, sizeof(bits));
      return;
    } else if constexpr (sizeof(T) == 4) {
      auto bits = std::bit_cast<std::uint32_t>(value);
      bits = std::byteswap(bits);
      std::memcpy(dst, &bits, sizeof(bits));
      return;
    } else if constexpr (sizeof(T) == 8) {
      auto bits = std::bit_cast<std::uint64_t>(value);
      bits = std::byteswap(bits);
      std::memcpy(dst, &bits, sizeof(bits));
      return;
    }
  }
  std::memcpy(dst, &value, sizeof(T));
}

template <typename T>
[[nodiscard]] T read_le(const std::byte* src) noexcept {
  if constexpr (std::endian::native == std::endian::big) {
    if constexpr (sizeof(T) == 2) {
      std::uint16_t bits = 0;
      std::memcpy(&bits, src, sizeof(bits));
      return std::bit_cast<T>(std::byteswap(bits));
    } else if constexpr (sizeof(T) == 4) {
      std::uint32_t bits = 0;
      std::memcpy(&bits, src, sizeof(bits));
      return std::bit_cast<T>(std::byteswap(bits));
    } else if constexpr (sizeof(T) == 8) {
      std::uint64_t bits = 0;
      std::memcpy(&bits, src, sizeof(bits));
      return std::bit_cast<T>(std::byteswap(bits));
    }
  }
  T value{};
  std::memcpy(&value, src, sizeof(T));
  return value;
}

[[nodiscard]] TransportResult<void> validate_scale_record(
    const BinaryChannelScaleRecord& scale) {
  if (scale.channel_index >= kMaxAnalogChannels) {
    return std::unexpected(
        make_codec_error("Channel scale index out of range [0, 3]"));
  }
  if (!is_valid_probe_attenuation(scale.probe_attenuation)) {
    return std::unexpected(
        make_codec_error("Probe attenuation must be 1, 10, or 100"));
  }
  if ((scale.channel_flags & ~kChannelFlagsAllowedMask) != 0U) {
    return std::unexpected(
        make_codec_error("Reserved channel_flags bits must be zero"));
  }
  if (scale.reserved != 0U) {
    return std::unexpected(
        make_codec_error("Channel scale reserved byte must be zero"));
  }
  if (!std::isfinite(scale.volts_per_count) ||
      !std::isfinite(scale.offset_volts)) {
    return std::unexpected(
        make_codec_error("Channel scale float values must be finite"));
  }
  return {};
}

[[nodiscard]] std::int16_t volts_to_clamped_raw(
    double volts,
    const ws::systems::acquisition::ChannelScale& scale) noexcept {
  if (!std::isfinite(volts) || !std::isfinite(scale.volts_per_count) ||
      scale.volts_per_count == 0.0) {
    return 0;
  }
  const double raw =
      std::round((volts - scale.offset_volts) / scale.volts_per_count);
  const double clamped = std::clamp(
      raw, static_cast<double>(std::numeric_limits<std::int16_t>::min()),
      static_cast<double>(std::numeric_limits<std::int16_t>::max()));
  return static_cast<std::int16_t>(clamped);
}

[[nodiscard]] TransportResult<std::uint8_t> validate_encode_input(
    const BinaryEnvelopeFrameInput& input) {
  if (input.frame_kind != BinaryFrameKind::PreviewEnvelope &&
      input.frame_kind != BinaryFrameKind::CaptureEnvelope) {
    return std::unexpected(make_codec_error("Invalid binary frame_kind"));
  }
  if ((input.flags & ~kFrameFlagsAllowedMask) != 0U) {
    return std::unexpected(
        make_codec_error("Reserved frame flags bits must be zero"));
  }
  if (input.bin_count == 0U) {
    return std::unexpected(make_codec_error("bin_count must be >= 1"));
  }
  if (input.analog_channels.size() > kMaxAnalogChannels) {
    return std::unexpected(
        make_codec_error("At most 4 analog channels are supported"));
  }

  std::uint8_t analog_mask = 0U;
  std::optional<std::uint8_t> prev_index;
  for (const auto& ch : input.analog_channels) {
    if (auto valid = validate_scale_record(ch.scale); !valid.has_value()) {
      return std::unexpected(std::move(valid.error()));
    }
    if (prev_index.has_value() && ch.scale.channel_index <= *prev_index) {
      return std::unexpected(make_codec_error(
          "Analog channels must be unique and ordered by ascending "
          "channel_index"));
    }
    prev_index = ch.scale.channel_index;
    if (ch.min_raw.size() != input.bin_count ||
        ch.max_raw.size() != input.bin_count) {
      return std::unexpected(make_codec_error(
          "Analog min_raw and max_raw spans must match bin_count"));
    }
    analog_mask =
        static_cast<std::uint8_t>(analog_mask | (1U << ch.scale.channel_index));
  }

  if (input.digital_mask != 0U) {
    if (!input.digital.has_value()) {
      return std::unexpected(make_codec_error(
          "Digital envelope payload is required when digital_mask != 0"));
    }
    if (input.digital->low_mask.size() != input.bin_count ||
        input.digital->high_mask.size() != input.bin_count ||
        input.digital->toggle_mask.size() != input.bin_count) {
      return std::unexpected(
          make_codec_error("Digital envelope mask spans must match bin_count"));
    }
  }
  return analog_mask;
}

void write_analog_payload(std::byte* ptr, std::size_t& offset,
                          std::span<const BinaryAnalogChannelInput> channels,
                          std::size_t bins) noexcept {
  for (const auto& ch : channels) {
    const std::int16_t* min_src = ch.min_raw.data();
    const std::int16_t* max_src = ch.max_raw.data();
    if constexpr (std::endian::native == std::endian::little) {
      std::byte* dst = ptr + offset;
      for (std::size_t b = 0; b < bins; ++b) {
        const std::array<std::int16_t, 2> pair{min_src[b], max_src[b]};
        std::memcpy(dst + (b * 4U), pair.data(), 4U);
      }
      offset += bins * 4U;
    } else {
      for (std::size_t b = 0; b < bins; ++b) {
        write_le<std::int16_t>(ptr + offset, min_src[b]);
        write_le<std::int16_t>(ptr + offset + 2U, max_src[b]);
        offset += 4U;
      }
    }
  }
}

void write_digital_payload(std::byte* ptr, std::size_t& offset,
                           const BinaryDigitalEnvelopeInput& digital,
                           std::size_t bins) noexcept {
  const std::uint16_t* low_src = digital.low_mask.data();
  const std::uint16_t* high_src = digital.high_mask.data();
  const std::uint16_t* toggle_src = digital.toggle_mask.data();
  if constexpr (std::endian::native == std::endian::little) {
    std::byte* dst = ptr + offset;
    for (std::size_t b = 0; b < bins; ++b) {
      const std::array<std::uint16_t, 3> triple{low_src[b], high_src[b],
                                                toggle_src[b]};
      std::memcpy(dst + (b * 6U), triple.data(), 6U);
    }
    offset += bins * 6U;
  } else {
    for (std::size_t b = 0; b < bins; ++b) {
      write_le<std::uint16_t>(ptr + offset, low_src[b]);
      write_le<std::uint16_t>(ptr + offset + 2U, high_src[b]);
      write_le<std::uint16_t>(ptr + offset + 4U, toggle_src[b]);
      offset += 6U;
    }
  }
}

[[nodiscard]] std::uint16_t resolve_preview_digital_mask(
    const PreviewEnvelopeReady& preview) noexcept {
  if (!preview.envelope.digital_envelope.has_value()) {
    return 0U;
  }
  std::uint16_t digital_mask = 0U;
  for (const std::uint8_t port : preview.metadata.enabled_digital_ports) {
    if (port == ws::systems::acquisition::kDigitalPort0) {
      digital_mask = static_cast<std::uint16_t>(digital_mask | 0x00FFU);
    } else if (port == ws::systems::acquisition::kDigitalPort1) {
      digital_mask = static_cast<std::uint16_t>(digital_mask | 0xFF00U);
    }
  }
  if (digital_mask == 0U &&
      !preview.envelope.digital_envelope->low_mask.empty()) {
    return 0xFFFFU;
  }
  return digital_mask;
}

[[nodiscard]] TransportResult<BinaryAnalogChannelInput>
build_preview_analog_input(
    const ws::systems::acquisition::AnalogEnvelopeSeries& series,
    std::uint32_t bin_count, std::vector<std::int16_t>& fallback_min,
    std::vector<std::int16_t>& fallback_max, bool& clipped_any) {
  if (series.channel >= kMaxAnalogChannels) {
    return std::unexpected(
        make_codec_error("Preview analog channel index out of range"));
  }
  std::uint8_t ch_flags = 0U;
  if (series.clipped) {
    ch_flags = static_cast<std::uint8_t>(ch_flags | kChannelFlagClipped);
    clipped_any = true;
  }
  if (series.scale.coupling == SignalCoupling::Ac) {
    ch_flags = static_cast<std::uint8_t>(ch_flags | kChannelFlagAcCoupled);
  }

  std::span<const std::int16_t> min_span;
  std::span<const std::int16_t> max_span;
  if (series.min_raw.size() == bin_count &&
      series.max_raw.size() == bin_count) {
    min_span = series.min_raw;
    max_span = series.max_raw;
  } else if (series.min_v.size() == bin_count &&
             series.max_v.size() == bin_count) {
    fallback_min.resize(bin_count);
    fallback_max.resize(bin_count);
    for (std::size_t b = 0; b < bin_count; ++b) {
      fallback_min[b] = volts_to_clamped_raw(series.min_v[b], series.scale);
      fallback_max[b] = volts_to_clamped_raw(series.max_v[b], series.scale);
    }
    min_span = fallback_min;
    max_span = fallback_max;
  } else {
    return std::unexpected(make_codec_error(
        "Preview analog series length does not match bin_count"));
  }

  return BinaryAnalogChannelInput{
      .scale =
          BinaryChannelScaleRecord{
              .volts_per_count =
                  static_cast<float>(series.scale.volts_per_count),
              .offset_volts = static_cast<float>(series.scale.offset_volts),
              .clip_low = series.scale.clip_low,
              .clip_high = series.scale.clip_high,
              .channel_index = series.channel,
              .probe_attenuation =
                  static_cast<std::uint8_t>(series.scale.probe_attenuation),
              .channel_flags = ch_flags,
              .reserved = 0U,
          },
      .min_raw = min_span,
      .max_raw = max_span,
  };
}

}  // namespace

std::optional<std::size_t> compute_binary_frame_size(
    std::uint8_t analog_mask, std::uint16_t digital_mask,
    std::uint32_t bin_count) noexcept {
  if ((analog_mask & 0xF0U) != 0U || bin_count == 0U) {
    return std::nullopt;
  }
  const auto n_a = static_cast<std::uint64_t>(std::popcount(analog_mask));
  const auto bins = static_cast<std::uint64_t>(bin_count);

  const std::uint64_t header_and_scales =
      kBinaryHeaderBytes + (kChannelScaleRecordBytes * n_a);
  const std::uint64_t analog_bytes = 4ULL * n_a * bins;
  const std::uint64_t digital_bytes =
      (digital_mask != 0U) ? (6ULL * bins) : 0ULL;

  const std::uint64_t total = header_and_scales + analog_bytes + digital_bytes;
  if (total > std::numeric_limits<std::size_t>::max()) {
    return std::nullopt;
  }
  return static_cast<std::size_t>(total);
}

TransportResult<std::size_t> encode_binary_envelope_frame(
    const BinaryEnvelopeFrameInput& input, std::vector<std::byte>& out) {
  auto mask_res = validate_encode_input(input);
  if (!mask_res.has_value()) {
    return std::unexpected(std::move(mask_res.error()));
  }
  const std::uint8_t analog_mask = *mask_res;

  const auto expected_size = compute_binary_frame_size(
      analog_mask, input.digital_mask, input.bin_count);
  if (!expected_size.has_value()) {
    return std::unexpected(
        make_codec_error("Computed binary frame size overflows limit"));
  }

  out.resize(*expected_size);
  std::byte* ptr = out.data();

  // Fixed header (40 bytes, offsets 0..39)
  write_le<std::uint32_t>(ptr + 0, kBinaryFrameMagic);
  write_le<std::uint16_t>(ptr + 4, kBinaryFrameVersion);
  write_le<std::uint8_t>(ptr + 6, static_cast<std::uint8_t>(input.frame_kind));
  write_le<std::uint8_t>(ptr + 7, analog_mask);
  write_le<std::uint16_t>(ptr + 8, input.digital_mask);
  write_le<std::uint16_t>(ptr + 10, input.flags);
  write_le<std::uint32_t>(ptr + 12, input.bin_count);
  write_le<std::uint64_t>(ptr + 16, input.capture_id_hash);
  write_le<std::int64_t>(ptr + 24, input.t_start_ns);
  write_le<std::int64_t>(ptr + 32, input.t_end_ns);
  std::size_t offset = kBinaryHeaderBytes;

  // Per-channel scale table (16 * N_a bytes)
  for (const auto& ch : input.analog_channels) {
    std::byte* rec = ptr + offset;
    write_le<float>(rec + 0, ch.scale.volts_per_count);
    write_le<float>(rec + 4, ch.scale.offset_volts);
    write_le<std::int16_t>(rec + 8, ch.scale.clip_low);
    write_le<std::int16_t>(rec + 10, ch.scale.clip_high);
    write_le<std::uint8_t>(rec + 12, ch.scale.channel_index);
    write_le<std::uint8_t>(rec + 13, ch.scale.probe_attenuation);
    write_le<std::uint8_t>(rec + 14, ch.scale.channel_flags);
    write_le<std::uint8_t>(rec + 15, ch.scale.reserved);
    offset += kChannelScaleRecordBytes;
  }

  write_analog_payload(ptr, offset, input.analog_channels, input.bin_count);
  if (input.digital_mask != 0U && input.digital.has_value()) {
    write_digital_payload(ptr, offset, *input.digital, input.bin_count);
  }
  return offset;
}

TransportResult<std::size_t> encode_binary_envelope_frame(
    const PreviewEnvelopeReady& preview, std::vector<std::byte>& out) {
  const auto& env = preview.envelope;
  if (env.bin_count == 0U) {
    return std::unexpected(
        make_codec_error("PreviewEnvelopeReady bin_count must be >= 1"));
  }
  if (env.analog.size() > kMaxAnalogChannels) {
    return std::unexpected(make_codec_error(
        "PreviewEnvelopeReady exceeds maximum 4 analog channels"));
  }

  std::vector<const ws::systems::acquisition::AnalogEnvelopeSeries*> sorted;
  sorted.reserve(env.analog.size());
  for (const auto& series : env.analog) {
    sorted.push_back(&series);
  }
  std::ranges::sort(sorted, [](const auto* lhs, const auto* rhs) {
    return lhs->channel < rhs->channel;
  });

  std::array<std::vector<std::int16_t>, kMaxAnalogChannels> fallback_min;
  std::array<std::vector<std::int16_t>, kMaxAnalogChannels> fallback_max;
  std::vector<BinaryAnalogChannelInput> analog_inputs;
  analog_inputs.reserve(sorted.size());

  bool clipped_any = false;
  for (std::size_t i = 0; i < sorted.size(); ++i) {
    auto ch_in =
        build_preview_analog_input(*sorted[i], env.bin_count, fallback_min[i],
                                   fallback_max[i], clipped_any);
    if (!ch_in.has_value()) {
      return std::unexpected(std::move(ch_in.error()));
    }
    analog_inputs.push_back(*ch_in);
  }

  clipped_any = clipped_any ||
                std::ranges::any_of(preview.analog_stats,
                                    [](const auto& st) { return st.clipped; });

  const std::uint16_t digital_mask = resolve_preview_digital_mask(preview);
  std::optional<BinaryDigitalEnvelopeInput> digital_input = std::nullopt;
  if (digital_mask != 0U && env.digital_envelope.has_value()) {
    digital_input = BinaryDigitalEnvelopeInput{
        .low_mask = env.digital_envelope->low_mask,
        .high_mask = env.digital_envelope->high_mask,
        .toggle_mask = env.digital_envelope->toggle_mask,
    };
  }

  std::uint16_t flags = 0U;
  if (clipped_any) {
    flags = static_cast<std::uint16_t>(flags | kFrameFlagClippedAny);
  }
  if (preview.trigger_fired || preview.metadata.trigger_fired) {
    flags = static_cast<std::uint16_t>(flags | kFrameFlagTriggerFired);
  }

  return encode_binary_envelope_frame(
      BinaryEnvelopeFrameInput{
          .frame_kind = BinaryFrameKind::PreviewEnvelope,
          .digital_mask = digital_mask,
          .flags = flags,
          .bin_count = env.bin_count,
          .capture_id_hash = 0ULL,
          .t_start_ns = env.t_start_ns,
          .t_end_ns = env.t_end_ns,
          .analog_channels = analog_inputs,
          .digital = digital_input,
      },
      out);
}

TransportResult<DecodedBinaryEnvelopeFrame> decode_binary_envelope_frame(
    std::span<const std::byte> frame) {
  if (frame.size() < kBinaryHeaderBytes) {
    return std::unexpected(
        make_codec_error("Binary SCPF frame shorter than 40-byte header"));
  }

  const std::byte* ptr = frame.data();
  const auto magic = read_le<std::uint32_t>(ptr + 0);
  if (magic != kBinaryFrameMagic) {
    return std::unexpected(
        make_codec_error("Binary SCPF frame has invalid magic"));
  }

  const auto version = read_le<std::uint16_t>(ptr + 4);
  if (version != kBinaryFrameVersion) {
    return std::unexpected(
        make_codec_error("Unsupported binary SCPF frame version"));
  }

  const auto raw_kind = read_le<std::uint8_t>(ptr + 6);
  if (raw_kind != static_cast<std::uint8_t>(BinaryFrameKind::PreviewEnvelope) &&
      raw_kind != static_cast<std::uint8_t>(BinaryFrameKind::CaptureEnvelope)) {
    return std::unexpected(
        make_codec_error("Binary SCPF frame has invalid frame_kind"));
  }

  const auto analog_mask = read_le<std::uint8_t>(ptr + 7);
  if ((analog_mask & 0xF0U) != 0U) {
    return std::unexpected(make_codec_error(
        "Binary SCPF frame has reserved analog_mask bits set"));
  }

  const auto digital_mask = read_le<std::uint16_t>(ptr + 8);
  const auto flags = read_le<std::uint16_t>(ptr + 10);
  if ((flags & ~kFrameFlagsAllowedMask) != 0U) {
    return std::unexpected(
        make_codec_error("Binary SCPF frame has reserved flags bits set"));
  }

  const auto bin_count = read_le<std::uint32_t>(ptr + 12);
  if (bin_count == 0U) {
    return std::unexpected(
        make_codec_error("Binary SCPF frame bin_count must be >= 1"));
  }

  const auto expected_size =
      compute_binary_frame_size(analog_mask, digital_mask, bin_count);
  if (!expected_size.has_value() || frame.size() != *expected_size) {
    return std::unexpected(make_codec_error(
        "Binary SCPF frame byte length does not match header layout"));
  }

  DecodedBinaryEnvelopeFrame decoded;
  decoded.frame_kind = static_cast<BinaryFrameKind>(raw_kind);
  decoded.analog_mask = analog_mask;
  decoded.digital_mask = digital_mask;
  decoded.flags = flags;
  decoded.bin_count = bin_count;
  decoded.capture_id_hash = read_le<std::uint64_t>(ptr + 16);
  decoded.t_start_ns = read_le<std::int64_t>(ptr + 24);
  decoded.t_end_ns = read_le<std::int64_t>(ptr + 32);

  std::vector<std::uint8_t> expected_channels;
  expected_channels.reserve(kMaxAnalogChannels);
  for (std::uint8_t ch = 0; ch < kMaxAnalogChannels; ++ch) {
    if ((analog_mask & (1U << ch)) != 0U) {
      expected_channels.push_back(ch);
    }
  }

  std::size_t offset = kBinaryHeaderBytes;
  decoded.analog_channels.reserve(expected_channels.size());
  for (const std::uint8_t expected_ch : expected_channels) {
    const std::byte* rec = ptr + offset;
    BinaryChannelScaleRecord scale{
        .volts_per_count = read_le<float>(rec + 0),
        .offset_volts = read_le<float>(rec + 4),
        .clip_low = read_le<std::int16_t>(rec + 8),
        .clip_high = read_le<std::int16_t>(rec + 10),
        .channel_index = read_le<std::uint8_t>(rec + 12),
        .probe_attenuation = read_le<std::uint8_t>(rec + 13),
        .channel_flags = read_le<std::uint8_t>(rec + 14),
        .reserved = read_le<std::uint8_t>(rec + 15),
    };
    if (auto valid = validate_scale_record(scale); !valid.has_value()) {
      return std::unexpected(std::move(valid.error()));
    }
    if (scale.channel_index != expected_ch) {
      return std::unexpected(make_codec_error(
          "Channel scale table index does not match ascending analog_mask "
          "order"));
    }
    DecodedBinaryAnalogChannel ch_out;
    ch_out.scale = scale;
    decoded.analog_channels.push_back(std::move(ch_out));
    offset += kChannelScaleRecordBytes;
  }

  const std::size_t bins = bin_count;
  for (auto& ch : decoded.analog_channels) {
    ch.min_raw.resize(bins);
    ch.max_raw.resize(bins);
    for (std::size_t b = 0; b < bins; ++b) {
      ch.min_raw[b] = read_le<std::int16_t>(ptr + offset);
      ch.max_raw[b] = read_le<std::int16_t>(ptr + offset + 2U);
      offset += 4U;
    }
  }

  if (digital_mask != 0U) {
    decoded.digital_low_mask.resize(bins);
    decoded.digital_high_mask.resize(bins);
    decoded.digital_toggle_mask.resize(bins);
    for (std::size_t b = 0; b < bins; ++b) {
      decoded.digital_low_mask[b] = read_le<std::uint16_t>(ptr + offset);
      decoded.digital_high_mask[b] = read_le<std::uint16_t>(ptr + offset + 2U);
      decoded.digital_toggle_mask[b] =
          read_le<std::uint16_t>(ptr + offset + 4U);
      offset += 6U;
    }
  }

  return decoded;
}

}  // namespace ws::details::transport
