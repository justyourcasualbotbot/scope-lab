#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <optional>
#include <span>
#include <vector>

#include "details/systems/transport/binary_ws_codec.h"

namespace {

namespace tx = ws::details::transport;

constexpr std::uint32_t kBenchBins = 1200;
constexpr std::size_t kExpectedBytes =
    40U + (16U * 4U) + (4U * 4U * kBenchBins) + (6U * kBenchBins);  // 26,504 B
constexpr int kWarmupIterations = 32;
constexpr int kMeasuredIterations = 500;
constexpr double kTargetMs = 5.0;
constexpr double kCiCeilingMs = 10.0;

inline void clobber_ptr(const void* ptr) noexcept {
  __asm__ volatile("" : : "r"(ptr) : "memory");
}

[[nodiscard]] std::uint64_t checksum_bytes(
    std::span<const std::byte> data) noexcept {
  std::uint64_t acc = 14695981039346656037ULL;
  for (std::size_t i = 0; i < data.size(); i += 17U) {
    acc ^= static_cast<std::uint64_t>(std::to_integer<std::uint8_t>(data[i]));
    acc *= 1099511628211ULL;
  }
  if (!data.empty()) {
    acc ^=
        static_cast<std::uint64_t>(std::to_integer<std::uint8_t>(data.back()));
  }
  return acc;
}

}  // namespace

int main() {
  std::array<std::vector<std::int16_t>, 4> min_raws;
  std::array<std::vector<std::int16_t>, 4> max_raws;
  for (std::size_t ch = 0; ch < 4; ++ch) {
    min_raws[ch].resize(kBenchBins);
    max_raws[ch].resize(kBenchBins);
    for (std::uint32_t b = 0; b < kBenchBins; ++b) {
      const auto base = static_cast<std::int16_t>(
          -16000 +
          static_cast<int>((static_cast<std::size_t>(b) * 23U + ch * 1009U) %
                           28000U));
      min_raws[ch][b] = static_cast<std::int16_t>(base - 512);
      max_raws[ch][b] = static_cast<std::int16_t>(base + 512);
    }
  }

  std::vector<std::uint16_t> low_mask(kBenchBins);
  std::vector<std::uint16_t> high_mask(kBenchBins);
  std::vector<std::uint16_t> toggle_mask(kBenchBins);
  for (std::uint32_t b = 0; b < kBenchBins; ++b) {
    low_mask[b] = static_cast<std::uint16_t>(0xFFFFU ^ (b & 0x00FFU));
    high_mask[b] = static_cast<std::uint16_t>((b * 7U) & 0xFFFFU);
    toggle_mask[b] = static_cast<std::uint16_t>(low_mask[b] & high_mask[b]);
  }

  std::array<tx::BinaryAnalogChannelInput, 4> analog_inputs{};
  for (std::uint8_t ch = 0; ch < 4; ++ch) {
    analog_inputs[ch] = tx::BinaryAnalogChannelInput{
        .scale =
            tx::BinaryChannelScaleRecord{
                .volts_per_count = 2.0F / 32512.0F,
                .offset_volts = 0.0F,
                .clip_low = -32512,
                .clip_high = 32512,
                .channel_index = ch,
                .probe_attenuation =
                    static_cast<std::uint8_t>(ch == 1 ? 10 : 1),
                .channel_flags = static_cast<std::uint8_t>(
                    ch == 2 ? tx::kChannelFlagAcCoupled : 0U),
                .reserved = 0U,
            },
        .min_raw = min_raws[ch],
        .max_raw = max_raws[ch],
    };
  }

  const tx::BinaryEnvelopeFrameInput frame_input{
      .frame_kind = tx::BinaryFrameKind::PreviewEnvelope,
      .digital_mask = 0xFFFFU,
      .flags = tx::kFrameFlagTriggerFired,
      .bin_count = kBenchBins,
      .capture_id_hash = 0ULL,
      .t_start_ns = -50'000,
      .t_end_ns = 150'000,
      .analog_channels = analog_inputs,
      .digital =
          tx::BinaryDigitalEnvelopeInput{
              .low_mask = low_mask,
              .high_mask = high_mask,
              .toggle_mask = toggle_mask,
          },
  };

  std::vector<std::byte> encoded;
  encoded.reserve(kExpectedBytes);

  for (int w = 0; w < kWarmupIterations; ++w) {
    auto res = tx::encode_binary_envelope_frame(frame_input, encoded);
    if (!res.has_value() || *res != kExpectedBytes) {
      std::cerr << "FAIL: warmup encode returned unexpected size\n";
      return 1;
    }
  }

  // Verify round-trip decode correctness before timing.
  auto decoded = tx::decode_binary_envelope_frame(encoded);
  if (!decoded.has_value()) {
    std::cerr << "FAIL: round-trip decode failed: "
              << ws::systems::transport::format_transport_error(decoded.error())
              << '\n';
    return 1;
  }
  if (decoded->analog_channels.size() != 4U ||
      decoded->bin_count != kBenchBins || decoded->digital_mask != 0xFFFFU ||
      decoded->analog_channels[3].max_raw[kBenchBins - 1] !=
          max_raws[3][kBenchBins - 1] ||
      decoded->digital_toggle_mask[kBenchBins - 1] !=
          toggle_mask[kBenchBins - 1]) {
    std::cerr << "FAIL: round-trip decode payload mismatch\n";
    return 1;
  }

  std::vector<double> durations_us;
  durations_us.reserve(kMeasuredIterations);
  volatile std::uint64_t sink = 0;

  for (int iter = 0; iter < kMeasuredIterations; ++iter) {
    clobber_ptr(min_raws[0].data());
    clobber_ptr(low_mask.data());
    const auto t0 = std::chrono::steady_clock::now();
    auto res = tx::encode_binary_envelope_frame(frame_input, encoded);
    const auto t1 = std::chrono::steady_clock::now();
    if (!res.has_value() || *res != kExpectedBytes) {
      std::cerr << "FAIL: encode failed during measured run\n";
      return 1;
    }
    clobber_ptr(encoded.data());
    sink = sink ^ checksum_bytes(encoded);
    durations_us.push_back(
        std::chrono::duration<double, std::micro>(t1 - t0).count());
  }

  std::ranges::sort(durations_us);
  const double min_us = durations_us.front();
  const double median_us = durations_us[durations_us.size() / 2U];
  const double p95_us = durations_us[(durations_us.size() * 95U) / 100U];
  const double p95_ms = p95_us / 1000.0;
  const double median_ms = median_us / 1000.0;

  std::cout << "=== scope-lab Binary SCPF WS Encode Benchmark (4A + 16D, "
            << kBenchBins << " bins = " << kExpectedBytes << " bytes, "
            << kMeasuredIterations << " iterations) ===\n";
  std::cout << std::fixed << std::setprecision(3) << "  min:    " << min_us
            << " us (" << (min_us / 1000.0) << " ms)\n"
            << "  median: " << median_us << " us (" << median_ms << " ms)\n"
            << "  p95:    " << p95_us << " us (" << p95_ms << " ms)\n"
            << "  target: <= " << kTargetMs
            << " ms | CI fail ceiling: <= " << kCiCeilingMs << " ms\n";

  (void)sink;
  if (p95_ms > kCiCeilingMs) {
    std::cerr << "FAIL: ws_encode_bench p95 (" << p95_ms
              << " ms) exceeded CI ceiling (" << kCiCeilingMs << " ms)\n";
    return 1;
  }

  std::cout << "PASS: ws_encode_bench met CI ceiling (<= " << kCiCeilingMs
            << " ms) and round-trip decode verified.\n";
  return 0;
}
