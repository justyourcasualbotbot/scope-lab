#include "details/systems/acquisition/capture_store.h"

#include <systems/acquisition/acquisition_types.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <limits>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <variant>
#include <vector>

#include "details/systems/acquisition/request_id_cache.h"
#include "details/systems/acquisition/slab_pool.h"

namespace {

using namespace ws::systems::acquisition;
using namespace ws::systems::acquisition::detail;

class ScopedTempDir final {
 public:
  ScopedTempDir() {
    std::string tmpl = (std::filesystem::temp_directory_path() /
                        "scope_lab_capture_store_test_XXXXXX")
                           .string();
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    char* created = ::mkdtemp(buf.data());
    REQUIRE(created != nullptr);
    path_ = std::filesystem::path(created);
  }

  ~ScopedTempDir() {
    if (!path_.empty()) {
      std::error_code ec;
      std::filesystem::remove_all(path_, ec);
    }
  }

  ScopedTempDir(const ScopedTempDir&) = delete;
  ScopedTempDir& operator=(const ScopedTempDir&) = delete;
  ScopedTempDir(ScopedTempDir&&) = delete;
  ScopedTempDir& operator=(ScopedTempDir&&) = delete;

  [[nodiscard]] const std::filesystem::path& path() const noexcept {
    return path_;
  }

 private:
  std::filesystem::path path_;
};

[[nodiscard]] CaptureSummary make_test_summary(
    std::string capture_id, std::uint64_t captured_at_ns,
    std::uint64_t num_samples, std::uint64_t config_revision = 7) {
  ChannelScale scale_a{
      .channel = kChannelA,
      .volts_per_count = 2.0 / 32512.0,
      .offset_volts = 0.0,
      .range_mv = 2000,
      .probe_attenuation = 1,
      .coupling = SignalCoupling::Dc,
      .clip_low = -32512,
      .clip_high = 32512,
  };
  ChannelScale scale_c{
      .channel = kChannelC,
      .volts_per_count = 10.0 / 32512.0,
      .offset_volts = -0.25,
      .range_mv = 1000,
      .probe_attenuation = 10,
      .coupling = SignalCoupling::Ac,
      .clip_low = -32512,
      .clip_high = 32512,
  };

  SampleMetadata meta{
      .capture_id = capture_id,
      .captured_at_ns = captured_at_ns,
      .sample_rate_hz = 100'000'000.0,
      .sample_interval_ns = 10.0,
      .num_samples = num_samples,
      .trigger_index = num_samples / 4U,
      .t_start_ns = -static_cast<std::int64_t>(num_samples / 4U) * 10,
      .t_end_ns =
          static_cast<std::int64_t>(num_samples - (num_samples / 4U)) * 10,
      .resolution_bits = 12,
      .trigger_fired = true,
      .analog_scales = {scale_a, scale_c},
      .enabled_digital_ports = {kDigitalPort0, kDigitalPort1},
  };

  CaptureSummary summary;
  summary.capture_id = std::move(capture_id);
  summary.config_revision = config_revision;
  summary.metadata = std::move(meta);
  summary.analog_stats = {
      AnalogStats{
          .channel = kChannelA,
          .min_v = -1.5,
          .max_v = 1.5,
          .mean_v = 0.01,
          .clipped = false,
      },
      AnalogStats{
          .channel = kChannelC,
          .min_v = -4.2,
          .max_v = 4.8,
          .mean_v = -0.25,
          .clipped = true,
      },
  };
  summary.digital_summary = {
      DigitalPortSummary{
          .port = kDigitalPort0,
          .transition_count = 42,
          .active_pin_mask = 0x5AU,
      },
      DigitalPortSummary{
          .port = kDigitalPort1,
          .transition_count = 17,
          .active_pin_mask = 0x0FU,
      },
  };
  return summary;
}

void fill_deterministic_slab(const SlabHandle& slab, std::size_t num_samples,
                             std::int16_t seed) {
  auto ch_a = slab.analog_span(kChannelA);
  auto ch_c = slab.analog_span(kChannelC);
  auto port0 = slab.digital_span(kDigitalPort0);
  auto port1 = slab.digital_span(kDigitalPort1);

  for (std::size_t i = 0; i < num_samples; ++i) {
    ch_a[i] = static_cast<std::int16_t>(
        (((static_cast<int>(i) * 13) + (static_cast<int>(seed) * 101)) %
         30000) -
        15000);
    ch_c[i] = static_cast<std::int16_t>(
        ((static_cast<int>(i) * -17) + (static_cast<int>(seed) * 53)) % 30000);
    port0[i] =
        static_cast<std::int16_t>((i + static_cast<std::size_t>(seed)) & 0xFFU);
    port1[i] = static_cast<std::int16_t>(
        ((i * 3U) ^ static_cast<std::size_t>(seed)) & 0xFFU);
  }
}

[[nodiscard]] std::vector<std::uint8_t> read_all_from_stream(
    const RawCaptureStreamInfo& stream, std::size_t chunk_size) {
  std::vector<std::uint8_t> out;
  out.reserve(static_cast<std::size_t>(stream.total_bytes));
  std::uint64_t offset = 0;
  for (;;) {
    auto chunk = stream.read_chunk(offset, chunk_size);
    REQUIRE(chunk.has_value());
    REQUIRE(chunk->offset_bytes == offset);
    out.insert(out.end(), chunk->data.begin(), chunk->data.end());
    offset += chunk->data.size();
    if (chunk->eof) {
      break;
    }
    REQUIRE(!chunk->data.empty());
  }
  REQUIRE(out.size() == stream.total_bytes);
  return out;
}

[[nodiscard]] std::vector<std::uint8_t> read_file_bytes(
    const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  REQUIRE(in.is_open());
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

}  // namespace

TEST_CASE("CaptureStore rejects path traversal and symlink escapes",
          "[acquisition][capture_store][security]") {
  ScopedTempDir root;
  const std::filesystem::path data_dir = root.path() / "captures";
  std::filesystem::create_directories(data_dir);

  auto pool_res = SlabPool::create(SlabPoolConfig{
      .max_samples_per_capture = 128,
      .preview_slab_count = 2,
      .capture_ring_slabs = 2,
  });
  REQUIRE(pool_res.has_value());
  auto& pool = *pool_res;

  // Create an external secret file outside data_dir and symlinks inside
  // data_dir pointing outside.
  const std::filesystem::path external_secret = root.path() / "secret.txt";
  {
    std::ofstream out(external_secret, std::ios::binary);
    out << "CONFIDENTIAL_OUTSIDE_DATA_DIR";
  }

  // Symlink for .bin paired with a regular .json sidecar.
  {
    CaptureSummary dummy = make_test_summary("sym_bin_escape", 1000, 64);
    std::ofstream json_out(data_dir / "sym_bin_escape.json", std::ios::binary);
    json_out << serialize_capture_sidecar_json(dummy);
    std::filesystem::create_symlink(external_secret,
                                    data_dir / "sym_bin_escape.bin");
  }
  // Symlink for .json.
  std::filesystem::create_symlink(external_secret,
                                  data_dir / "sym_json_escape.json");

  CaptureStore store(CaptureStoreConfig{
      .data_dir = data_dir,
      .max_ram_entries = 2,
      .persist_captures = true,
      .scan_existing_on_start = true,
  });

  // Startup scan must skip symlinks cleanly.
  REQUIRE(store.list_captures().captures.empty());

  const std::string nul_id = std::string("cap_") + '\0' + "evil";
  const std::string too_long_id(kMaxCaptureIdLength + 1U, 'a');
  const std::vector<std::string> bad_ids = {
      "",       ".",        "..",       "../evil", "a/b",       "a\\b",
      "cap..1", "/etc/pwd", "cap name", nul_id,    too_long_id,
  };

  for (const auto& bad : bad_ids) {
    auto slab_res = pool->acquire_capture();
    REQUIRE(slab_res.has_value());
    CaptureSummary summary = make_test_summary(bad, 1000, 64);
    auto store_res = store.store_capture(std::move(*slab_res), summary);
    REQUIRE(!store_res.has_value());
    CHECK(store_res.error().code == AcquisitionErrorCode::InvalidCaptureId);

    auto view_res = store.get_capture_view(bad);
    REQUIRE(!view_res.has_value());
    CHECK(view_res.error().code == AcquisitionErrorCode::InvalidCaptureId);

    auto meta_res = store.get_metadata(bad);
    REQUIRE(!meta_res.has_value());
    CHECK(meta_res.error().code == AcquisitionErrorCode::InvalidCaptureId);

    auto stream_res = store.open_raw_stream(bad, RawCapturePart::Bin);
    REQUIRE(!stream_res.has_value());
    CHECK(stream_res.error().code == AcquisitionErrorCode::InvalidCaptureId);

    auto chunk_res = store.read_raw_chunk(bad, RawCapturePart::Json, 0, 64);
    REQUIRE(!chunk_res.has_value());
    CHECK(chunk_res.error().code == AcquisitionErrorCode::InvalidCaptureId);
  }

  // Symlink escapes inside data_dir must be rejected with InvalidCaptureId.
  {
    auto view_res = store.get_capture_view("sym_bin_escape");
    REQUIRE(!view_res.has_value());
    CHECK(view_res.error().code == AcquisitionErrorCode::InvalidCaptureId);

    auto meta_res = store.get_metadata("sym_bin_escape");
    REQUIRE(!meta_res.has_value());
    CHECK(meta_res.error().code == AcquisitionErrorCode::InvalidCaptureId);

    auto stream_res =
        store.open_raw_stream("sym_bin_escape", RawCapturePart::Bin);
    REQUIRE(!stream_res.has_value());
    CHECK(stream_res.error().code == AcquisitionErrorCode::InvalidCaptureId);
  }

  {
    auto meta_res = store.get_metadata("sym_json_escape");
    REQUIRE(!meta_res.has_value());
    CHECK(meta_res.error().code == AcquisitionErrorCode::InvalidCaptureId);

    auto view_res = store.get_capture_view("sym_json_escape");
    REQUIRE(!view_res.has_value());
    CHECK(view_res.error().code == AcquisitionErrorCode::InvalidCaptureId);

    auto stream_res =
        store.open_raw_stream("sym_json_escape", RawCapturePart::Json);
    REQUIRE(!stream_res.has_value());
    CHECK(stream_res.error().code == AcquisitionErrorCode::InvalidCaptureId);
  }
}

TEST_CASE(
    "CaptureStore async persistence, RAM eviction, SlabPool return, and "
    "64B-aligned mmap cold reload",
    "[acquisition][capture_store][mmap]") {
  ScopedTempDir root;
  const std::filesystem::path data_dir = root.path() / "var_captures";

  // Non-multiple of 32 samples (517) to verify 64-byte stride padding.
  constexpr std::size_t kNumSamples = 517;
  auto pool_res = SlabPool::create(SlabPoolConfig{
      .max_samples_per_capture = kNumSamples,
      .preview_slab_count = 2,
      .capture_ring_slabs = 2,
  });
  REQUIRE(pool_res.has_value());
  auto& pool = *pool_res;

  struct CallbackEvent {
    CaptureId id;
    bool success = false;
    std::uint64_t bytes = 0;
    std::optional<AcquisitionError> error;
  };
  std::mutex cb_mutex;
  std::vector<CallbackEvent> events;

  {
    CaptureStore store(
        CaptureStoreConfig{
            .data_dir = data_dir,
            .max_ram_entries = 1,
            .persist_captures = true,
            .scan_existing_on_start = true,
        },
        [&](const CaptureId& id, bool success, std::uint64_t bytes_written,
            std::optional<AcquisitionError> error) {
          std::scoped_lock lock(cb_mutex);
          events.push_back(CallbackEvent{
              .id = id,
              .success = success,
              .bytes = bytes_written,
              .error = std::move(error),
          });
        });

    // Insert 6 captures into a 2-slab SlabPool with max_ram_entries = 1.
    for (int idx = 1; idx <= 6; ++idx) {
      auto slab_res = pool->acquire_capture();
      if (!slab_res.has_value()) {
        REQUIRE(store.flush_persistence(std::chrono::seconds(5)));
        slab_res = pool->acquire_capture();
      }
      REQUIRE(slab_res.has_value());
      fill_deterministic_slab(*slab_res, kNumSamples,
                              static_cast<std::int16_t>(idx));

      CaptureSummary summary =
          make_test_summary("cap_000" + std::to_string(idx),
                            static_cast<std::uint64_t>(idx) * 1'000'000ULL,
                            kNumSamples, static_cast<std::uint64_t>(idx));
      auto stored = store.store_capture(std::move(*slab_res), summary);
      REQUIRE(stored.has_value());
      CHECK(stored->in_ram);
    }

    REQUIRE(store.flush_persistence(std::chrono::seconds(10)));

    // Only cap_0006 remains pinned in RAM; the other slab returned to SlabPool.
    CHECK(store.ram_entry_count() == 1U);
    CHECK(store.total_entry_count() == 6U);
    CHECK(pool->free_capture_slabs() == 1U);
    CHECK(pool->pinned_capture_slabs() == 1U);

    // All 6 persistence callbacks succeeded with zero leftover .tmp files.
    {
      std::scoped_lock lock(cb_mutex);
      REQUIRE(events.size() == 6U);
      for (const auto& ev : events) {
        CHECK(ev.success);
        CHECK(ev.bytes > kSoaBinHeaderSize);
        CHECK(!ev.error.has_value());
      }
    }
    for (const auto& entry : std::filesystem::directory_iterator(data_dir)) {
      const std::string name = entry.path().filename().string();
      CHECK(!name.ends_with(".tmp"));
    }

    // List captures newest-first with exact in_ram/persisted flags.
    const CaptureListResult listed = store.list_captures();
    REQUIRE(listed.captures.size() == 6U);
    for (std::size_t i = 0; i < 6U; ++i) {
      const int expected_idx = 6 - static_cast<int>(i);
      const auto& item = listed.captures[i];
      CHECK(item.capture_id == "cap_000" + std::to_string(expected_idx));
      CHECK(item.persisted);
      CHECK(item.in_ram == (expected_idx == 6));
      CHECK(item.analog_channels ==
            std::vector<std::uint8_t>({kChannelA, kChannelC}));
      CHECK(item.digital_ports ==
            std::vector<std::uint8_t>({kDigitalPort0, kDigitalPort1}));
    }

    // Fast path for cap_0006 (RAM), cold mmap path for cap_0001..cap_0005.
    for (int idx = 1; idx <= 6; ++idx) {
      const std::string id = "cap_000" + std::to_string(idx);
      auto view_res = store.get_capture_view(id);
      REQUIRE(view_res.has_value());
      const CaptureViewRef& view = *view_res;
      REQUIRE(view.valid());
      CHECK(view.is_in_ram() == (idx == 6));
      CHECK(view.num_samples() == kNumSamples);

      const auto a_span = view.analog_span(kChannelA);
      const auto b_span = view.analog_span(kChannelB);
      const auto c_span = view.analog_span(kChannelC);
      const auto d_span = view.analog_span(kChannelD);
      const auto p0_span = view.digital_span(kDigitalPort0);
      const auto p1_span = view.digital_span(kDigitalPort1);

      REQUIRE(a_span.size() == kNumSamples);
      CHECK(b_span.empty());
      REQUIRE(c_span.size() == kNumSamples);
      CHECK(d_span.empty());
      REQUIRE(p0_span.size() == kNumSamples);
      REQUIRE(p1_span.size() == kNumSamples);

      // Every enabled plane pointer (both RAM and cold mmap) MUST be 64B
      // aligned!
      CHECK((reinterpret_cast<std::uintptr_t>(a_span.data()) %
             kSlabAlignmentBytes) == 0U);
      CHECK((reinterpret_cast<std::uintptr_t>(c_span.data()) %
             kSlabAlignmentBytes) == 0U);
      CHECK((reinterpret_cast<std::uintptr_t>(p0_span.data()) %
             kSlabAlignmentBytes) == 0U);
      CHECK((reinterpret_cast<std::uintptr_t>(p1_span.data()) %
             kSlabAlignmentBytes) == 0U);

      // Bit-for-bit sample equality check.
      for (std::size_t s = 0; s < kNumSamples; ++s) {
        const auto exp_a = static_cast<std::int16_t>(
            (((static_cast<int>(s) * 13) + (idx * 101)) % 30000) - 15000);
        const auto exp_c = static_cast<std::int16_t>(
            ((static_cast<int>(s) * -17) + (idx * 53)) % 30000);
        const auto exp_p0 = static_cast<std::int16_t>(
            (s + static_cast<std::size_t>(idx)) & 0xFFU);
        const auto exp_p1 = static_cast<std::int16_t>(
            ((s * 3U) ^ static_cast<std::size_t>(idx)) & 0xFFU);
        REQUIRE(a_span[s] == exp_a);
        REQUIRE(c_span[s] == exp_c);
        REQUIRE(p0_span[s] == exp_p0);
        REQUIRE(p1_span[s] == exp_p1);
      }
    }

    // Explicit eviction releases the final RAM slab back to SlabPool.
    CHECK(store.evict_oldest_ram_entry());
    CHECK(!store.evict_oldest_ram_entry());
    CHECK(pool->free_capture_slabs() == 2U);
    CHECK(pool->pinned_capture_slabs() == 0U);
  }

  // Simulate daemon restart: fresh CaptureStore scans persisted data_dir.
  CaptureStore restarted(CaptureStoreConfig{
      .data_dir = data_dir,
      .max_ram_entries = 4,
      .persist_captures = true,
      .scan_existing_on_start = true,
  });
  const CaptureListResult recovered = restarted.list_captures();
  REQUIRE(recovered.captures.size() == 6U);
  CHECK(recovered.captures.front().capture_id == "cap_0006");
  CHECK(!recovered.captures.front().in_ram);
  CHECK(recovered.captures.front().persisted);

  auto reloaded_view = restarted.get_capture_view("cap_0003");
  REQUIRE(reloaded_view.has_value());
  CHECK(!reloaded_view->is_in_ram());
  CHECK((reinterpret_cast<std::uintptr_t>(
             reloaded_view->analog_span(kChannelA).data()) %
         kSlabAlignmentBytes) == 0U);
  CHECK(reloaded_view->analog_span(kChannelA)[0] ==
        static_cast<std::int16_t>(((3 * 101) % 30000) - 15000));
}

TEST_CASE(
    "CaptureStore rejects corrupt or truncated .bin and .json files "
    "without crashing or reading OOB",
    "[acquisition][capture_store][corrupt]") {
  ScopedTempDir root;
  const std::filesystem::path data_dir = root.path() / "captures";

  auto pool_res = SlabPool::create(SlabPoolConfig{
      .max_samples_per_capture = 256,
      .preview_slab_count = 2,
      .capture_ring_slabs = 2,
  });
  REQUIRE(pool_res.has_value());
  auto& pool = *pool_res;

  {
    CaptureStore store(CaptureStoreConfig{
        .data_dir = data_dir,
        .max_ram_entries = 1,
        .persist_captures = true,
    });

    auto slab = pool->acquire_capture();
    REQUIRE(slab.has_value());
    fill_deterministic_slab(*slab, 256, 9);
    auto stored = store.store_capture(
        std::move(*slab), make_test_summary("cap_corrupt", 500, 256));
    REQUIRE(stored.has_value());
    REQUIRE(store.flush_persistence(std::chrono::seconds(5)));
    REQUIRE(store.evict_oldest_ram_entry());

    const std::filesystem::path bin_path = data_dir / "cap_corrupt.bin";
    const std::vector<std::uint8_t> original_bin = read_file_bytes(bin_path);
    REQUIRE(original_bin.size() > kSoaBinHeaderSize);

    // 1. Corrupt magic bytes.
    {
      std::vector<std::uint8_t> bad_magic = original_bin;
      std::memcpy(bad_magic.data(), "BADMAGIC", 8);
      std::ofstream out(bin_path, std::ios::binary | std::ios::trunc);
      out.write(reinterpret_cast<const char*>(bad_magic.data()),
                static_cast<std::streamsize>(bad_magic.size()));
      out.close();

      auto view = store.get_capture_view("cap_corrupt");
      REQUIRE(!view.has_value());
      CHECK(view.error().code == AcquisitionErrorCode::PersistenceFailed);

      auto stream = store.open_raw_stream("cap_corrupt", RawCapturePart::Bin);
      REQUIRE(!stream.has_value());
      CHECK(stream.error().code == AcquisitionErrorCode::PersistenceFailed);
    }

    // 2. Truncated below 64-byte header.
    {
      std::ofstream out(bin_path, std::ios::binary | std::ios::trunc);
      out.write(reinterpret_cast<const char*>(original_bin.data()), 20);
      out.close();

      auto view = store.get_capture_view("cap_corrupt");
      REQUIRE(!view.has_value());
      CHECK(view.error().code == AcquisitionErrorCode::PersistenceFailed);
    }

    // 3. Valid header, truncated payload (missing 100 bytes).
    {
      std::ofstream out(bin_path, std::ios::binary | std::ios::trunc);
      out.write(reinterpret_cast<const char*>(original_bin.data()),
                static_cast<std::streamsize>(original_bin.size() - 100U));
      out.close();

      auto view = store.get_capture_view("cap_corrupt");
      REQUIRE(!view.has_value());
      CHECK(view.error().code == AcquisitionErrorCode::PersistenceFailed);
    }

    // 4. Non-64B-aligned plane_stride_bytes in header.
    {
      std::vector<std::uint8_t> bad_stride = original_bin;
      SoaBinHeader hdr = decode_soa_bin_header(
          std::span<const std::uint8_t, kSoaBinHeaderSize>(bad_stride.data(),
                                                           kSoaBinHeaderSize));
      hdr.plane_stride_bytes += 2U;
      encode_soa_bin_header(hdr, std::span<std::uint8_t, kSoaBinHeaderSize>(
                                     bad_stride.data(), kSoaBinHeaderSize));
      std::ofstream out(bin_path, std::ios::binary | std::ios::trunc);
      out.write(reinterpret_cast<const char*>(bad_stride.data()),
                static_cast<std::streamsize>(bad_stride.size()));
      out.close();

      auto view = store.get_capture_view("cap_corrupt");
      REQUIRE(!view.has_value());
      CHECK(view.error().code == AcquisitionErrorCode::PersistenceFailed);
    }

    // 5. Deleted .bin file -> CaptureNotFound.
    std::filesystem::remove(bin_path);
    auto missing_view = store.get_capture_view("cap_corrupt");
    REQUIRE(!missing_view.has_value());
    CHECK(missing_view.error().code == AcquisitionErrorCode::CaptureNotFound);
  }

  // 6. Corrupt JSON sidecar on disk -> startup scan skips it, get_metadata
  // returns PersistenceFailed.
  {
    std::ofstream bad_json(data_dir / "cap_bad_json.json",
                           std::ios::binary | std::ios::trunc);
    bad_json << "{not valid json";
  }
  CaptureStore fresh(CaptureStoreConfig{
      .data_dir = data_dir,
      .max_ram_entries = 2,
      .persist_captures = true,
      .scan_existing_on_start = true,
  });
  CHECK(fresh.list_captures().captures.empty());
  auto bad_meta = fresh.get_metadata("cap_bad_json");
  REQUIRE(!bad_meta.has_value());
  CHECK(bad_meta.error().code == AcquisitionErrorCode::PersistenceFailed);
}

TEST_CASE(
    "CaptureStore degrades gracefully on PersistenceFailed while keeping "
    "RAM copy intact",
    "[acquisition][capture_store][degradation]") {
  ScopedTempDir root;
  // Point data_dir at a regular file so directory creation/open always fails,
  // even when tests run as root inside a container.
  const std::filesystem::path blocking_file = root.path() / "not_a_directory";
  {
    std::ofstream out(blocking_file);
    out << "blocker";
  }

  auto pool_res = SlabPool::create(SlabPoolConfig{
      .max_samples_per_capture = 128,
      .preview_slab_count = 2,
      .capture_ring_slabs = 2,
  });
  REQUIRE(pool_res.has_value());
  auto& pool = *pool_res;

  std::atomic<int> failures{0};
  AcquisitionError last_error =
      ws::make_error(AcquisitionErrorCode::CaptureNotFound, std::string(""),
                     std::string("acquisition"));
  std::mutex err_mutex;

  CaptureStore store(
      CaptureStoreConfig{
          .data_dir = blocking_file,
          .max_ram_entries = 2,
          .persist_captures = true,
      },
      [&](const CaptureId& /*id*/, bool success, std::uint64_t bytes_written,
          std::optional<AcquisitionError> error) {
        if (!success) {
          CHECK(bytes_written == 0U);
          REQUIRE(error.has_value());
          std::scoped_lock lock(err_mutex);
          last_error = *error;
          failures.fetch_add(1, std::memory_order_relaxed);
        }
      });

  auto slab = pool->acquire_capture();
  REQUIRE(slab.has_value());
  fill_deterministic_slab(*slab, 128, 42);

  auto stored = store.store_capture(
      std::move(*slab), make_test_summary("cap_ram_only", 999, 128));
  REQUIRE(stored.has_value());
  REQUIRE(store.flush_persistence(std::chrono::seconds(5)));

  CHECK(failures.load() == 1);
  {
    std::scoped_lock lock(err_mutex);
    CHECK(last_error.code == AcquisitionErrorCode::PersistenceFailed);
  }

  // Capture MUST remain intact and queryable from RAM.
  auto meta = store.get_metadata("cap_ram_only");
  REQUIRE(meta.has_value());
  CHECK(meta->in_ram);
  CHECK(!meta->persisted);
  CHECK(meta->temporary);  // The write failed: nothing will save it now.
  CHECK(meta->save_failed);
  const auto failed_list = store.list_captures();
  REQUIRE(failed_list.captures.size() == 1U);
  CHECK(failed_list.captures.front().save_failed);

  auto view = store.get_capture_view("cap_ram_only");
  REQUIRE(view.has_value());
  CHECK(view->is_in_ram());
  CHECK(view->analog_span(kChannelA).size() == 128U);
  CHECK(view->analog_span(kChannelA)[0] ==
        static_cast<std::int16_t>(((42 * 101) % 30000) - 15000));

  auto bin_stream = store.open_raw_stream("cap_ram_only", RawCapturePart::Bin);
  REQUIRE(bin_stream.has_value());
  CHECK(bin_stream->content_type == "application/octet-stream");
  CHECK(read_all_from_stream(*bin_stream, 29).size() ==
        bin_stream->total_bytes);

  auto json_stream =
      store.open_raw_stream("cap_ram_only", RawCapturePart::Json);
  REQUIRE(json_stream.has_value());
  CHECK(json_stream->content_type == "application/json");
  CHECK(read_all_from_stream(*json_stream, 31).size() ==
        json_stream->total_bytes);
}

TEST_CASE(
    "CaptureStore chunked raw streams match disk .bin/.json bit-for-bit "
    "and satisfy CaptureRawSidecar schema",
    "[acquisition][capture_store][raw_stream]") {
  ScopedTempDir root;
  const std::filesystem::path data_dir = root.path() / "captures";

  constexpr std::size_t kNumSamples = 100;
  auto pool_res = SlabPool::create(SlabPoolConfig{
      .max_samples_per_capture = kNumSamples,
      .preview_slab_count = 2,
      .capture_ring_slabs = 2,
  });
  REQUIRE(pool_res.has_value());
  auto& pool = *pool_res;

  CaptureStore store(CaptureStoreConfig{
      .data_dir = data_dir,
      .max_ram_entries = 2,
      .persist_captures = false,
  });
  CHECK(!store.persist_captures());

  // Store RAM-only capture first (persist_captures == false).
  auto slab1 = pool->acquire_capture();
  REQUIRE(slab1.has_value());
  fill_deterministic_slab(*slab1, kNumSamples, 7);
  CaptureSummary summary =
      make_test_summary("cap_stream_check", 123456789ULL, kNumSamples, 3);
  REQUIRE(store.store_capture(std::move(*slab1), summary).has_value());
  REQUIRE(store.flush_persistence(std::chrono::seconds(5)));
  CHECK(!std::filesystem::exists(data_dir / "cap_stream_check.bin"));
  CHECK(!std::filesystem::exists(data_dir / "cap_stream_check.json"));

  // Open RAM-only Bin and Json streams with tiny odd chunk sizes.
  auto ram_bin_stream =
      store.open_raw_stream("cap_stream_check", RawCapturePart::Bin);
  REQUIRE(ram_bin_stream.has_value());
  const std::vector<std::uint8_t> ram_bin_bytes =
      read_all_from_stream(*ram_bin_stream, 37);

  auto ram_json_stream =
      store.open_raw_stream("cap_stream_check", RawCapturePart::Json);
  REQUIRE(ram_json_stream.has_value());
  const std::vector<std::uint8_t> ram_json_bytes =
      read_all_from_stream(*ram_json_stream, 17);

  // Verify CaptureRawSidecar JSON strictly matches schemas/api.schema.json &
  // schemas/common.schema.json field names and enums.
  const std::string json_str(ram_json_bytes.begin(), ram_json_bytes.end());
  const nlohmann::json parsed = nlohmann::json::parse(json_str);
  REQUIRE(parsed.is_object());
  CHECK(parsed.size() == 7U);
  CHECK(parsed.at("schema_version") == "0.1.0");
  CHECK(parsed.at("capture_id") == "cap_stream_check");
  CHECK(parsed.at("config_revision") == 3U);
  CHECK(parsed.at("bin_format") == "soa_int16_le_v1");

  const auto& meta = parsed.at("metadata");
  REQUIRE(meta.is_object());
  CHECK(meta.size() == 12U);
  CHECK(meta.at("capture_id") == "cap_stream_check");
  CHECK(meta.at("captured_at_ns") == 123456789ULL);
  CHECK(meta.at("sample_rate_hz") == Catch::Approx(100'000'000.0));
  CHECK(meta.at("sample_interval_ns") == Catch::Approx(10.0));
  CHECK(meta.at("num_samples") == kNumSamples);
  CHECK(meta.at("trigger_index") == kNumSamples / 4U);
  CHECK(meta.at("resolution_bits") == 12);
  CHECK(meta.at("trigger_fired") == true);

  const auto& scales = meta.at("analog_scales");
  REQUIRE(scales.is_array());
  REQUIRE(scales.size() == 2U);
  CHECK(scales[0].size() == 8U);
  CHECK(scales[0].at("channel") == "A");
  CHECK(scales[0].at("coupling") == "DC");
  CHECK(scales[0].at("probe_attenuation") == 1);
  CHECK(scales[1].at("channel") == "C");
  CHECK(scales[1].at("coupling") == "AC");
  CHECK(scales[1].at("probe_attenuation") == 10);

  const auto& ports = meta.at("enabled_digital_ports");
  REQUIRE(ports.is_array());
  REQUIRE(ports.size() == 2U);
  CHECK(ports[0] == "PORT0");
  CHECK(ports[1] == "PORT1");

  const auto& stats = parsed.at("analog_stats");
  REQUIRE(stats.is_array());
  REQUIRE(stats.size() == 2U);
  CHECK(stats[0].size() == 5U);
  CHECK(stats[0].at("channel") == "A");
  CHECK(stats[1].at("channel") == "C");
  CHECK(stats[1].at("clipped") == true);

  const auto& dig = parsed.at("digital_summary");
  REQUIRE(dig.is_array());
  REQUIRE(dig.size() == 2U);
  CHECK(dig[0].size() == 3U);
  CHECK(dig[0].at("port") == "PORT0");
  CHECK(dig[0].at("transition_count") == 42U);
  CHECK(dig[0].at("active_pin_mask") == 0x5AU);
  CHECK(dig[1].at("port") == "PORT1");

  // Open RAM-only stream remains valid even after RAM eviction.
  {
    auto pinned_stream =
        store.open_raw_stream("cap_stream_check", RawCapturePart::Bin);
    REQUIRE(pinned_stream.has_value());
    REQUIRE(store.evict_oldest_ram_entry());
    CHECK(read_all_from_stream(*pinned_stream, 128) == ram_bin_bytes);
  }
  ram_bin_stream->read_chunk = nullptr;

  // Hot-enable persist_captures and persist identical capture to disk.
  store.set_persist_captures(true);
  CHECK(store.persist_captures());

  auto slab2 = pool->acquire_capture();
  REQUIRE(slab2.has_value());
  fill_deterministic_slab(*slab2, kNumSamples, 7);
  REQUIRE(store.store_capture(std::move(*slab2), summary).has_value());
  REQUIRE(store.flush_persistence(std::chrono::seconds(5)));

  const std::vector<std::uint8_t> disk_bin_bytes =
      read_file_bytes(data_dir / "cap_stream_check.bin");
  const std::vector<std::uint8_t> disk_json_bytes =
      read_file_bytes(data_dir / "cap_stream_check.json");

  CHECK(ram_bin_bytes == disk_bin_bytes);
  CHECK(ram_json_bytes == disk_json_bytes);

  // Verify disk-backed open_raw_stream and standalone read_raw_chunk edge
  // cases.
  auto disk_bin_stream =
      store.open_raw_stream("cap_stream_check", RawCapturePart::Bin);
  REQUIRE(disk_bin_stream.has_value());
  CHECK(read_all_from_stream(*disk_bin_stream, 53) == disk_bin_bytes);

  auto eof_chunk = store.read_raw_chunk("cap_stream_check", RawCapturePart::Bin,
                                        disk_bin_bytes.size() + 10U, 64);
  REQUIRE(eof_chunk.has_value());
  CHECK(eof_chunk->data.empty());
  CHECK(eof_chunk->eof);

  auto zero_chunk =
      store.read_raw_chunk("cap_stream_check", RawCapturePart::Bin, 0, 0);
  REQUIRE(zero_chunk.has_value());
  CHECK(zero_chunk->data.empty());
  CHECK(!zero_chunk->eof);

  auto full_chunk =
      store.read_raw_chunk("cap_stream_check", RawCapturePart::Json, 0,
                           std::numeric_limits<std::size_t>::max());
  REQUIRE(full_chunk.has_value());
  CHECK(full_chunk->data == disk_json_bytes);
  CHECK(full_chunk->eof);
}

TEST_CASE(
    "RequestIdCache handles completed hits, TSan concurrent in-flight "
    "attachment, non-cached failures, TTL expiry, LRU eviction, and "
    "cancel_all",
    "[acquisition][request_id_cache]") {
  const auto epoch = std::chrono::steady_clock::now();
  std::atomic<std::int64_t> elapsed_s{0};
  auto fake_clock = [&]() {
    return epoch +
           std::chrono::seconds(elapsed_s.load(std::memory_order_acquire));
  };

  RequestIdCache cache(RequestIdCacheConfig{
      .max_entries = 3,
      .ttl_s = 60,
      .clock_now = fake_clock,
  });
  CHECK(cache.max_entries() == 3U);
  CHECK(cache.ttl_s() == 60U);

  // 1. Owner starts and completes -> subsequent lookup returns CachedHit with
  // deduplicated = true.
  {
    auto res = cache.begin_or_attach("req_1");
    REQUIRE(std::holds_alternative<RequestIdCache::OwnerStarted>(res));
    auto& started = std::get<RequestIdCache::OwnerStarted>(res);
    CHECK(cache.in_flight_count() == 1U);

    CaptureSummary summary = make_test_summary("cap_r1", 100, 64);
    summary.request_id = "req_1";
    summary.deduplicated = false;
    started.guard.complete_success(summary);

    CHECK(cache.in_flight_count() == 0U);
    CHECK(cache.completed_count() == 1U);

    auto hit = cache.begin_or_attach("req_1");
    REQUIRE(std::holds_alternative<RequestIdCache::CachedHit>(hit));
    const auto& cached = std::get<RequestIdCache::CachedHit>(hit).summary;
    CHECK(cached.capture_id == "cap_r1");
    CHECK(cached.deduplicated);
  }

  // 2. Concurrent in-flight deduplication across threads (TSan stress).
  {
    auto owner_res = cache.begin_or_attach("req_concurrent");
    REQUIRE(std::holds_alternative<RequestIdCache::OwnerStarted>(owner_res));
    auto owner =
        std::move(std::get<RequestIdCache::OwnerStarted>(owner_res).guard);

    constexpr int kWaiters = 8;
    std::atomic<int> attached{0};
    std::vector<std::thread> threads;
    threads.reserve(kWaiters);
    std::vector<CaptureResult> results(kWaiters);

    for (int i = 0; i < kWaiters; ++i) {
      threads.emplace_back([&, i]() {
        auto r = cache.begin_or_attach("req_concurrent");
        // Catch2 assertions are not thread-safe; a missed attach leaves this
        // result default-constructed, which the checks after join() reject.
        const auto* attach = std::get_if<RequestIdCache::AttachInFlight>(&r);
        attached.fetch_add(1, std::memory_order_release);
        if (attach != nullptr) {
          results[static_cast<std::size_t>(i)] = attach->future.get();
        }
      });
    }

    while (attached.load(std::memory_order_acquire) < kWaiters) {
      std::this_thread::yield();
    }

    CaptureSummary summary = make_test_summary("cap_concurrent", 200, 64);
    summary.request_id = "req_concurrent";
    summary.deduplicated = false;
    owner.complete_success(summary);

    for (auto& t : threads) {
      t.join();
    }
    for (const auto& r : results) {
      REQUIRE(r.has_value());
      CHECK(r->capture_id == "cap_concurrent");
      CHECK(r->deduplicated);
    }
  }

  // 3. Failed capture is delivered to waiters (preserving upstream domain/code)
  //    and NEVER cached.
  {
    auto owner_res = cache.begin_or_attach("req_fail");
    REQUIRE(std::holds_alternative<RequestIdCache::OwnerStarted>(owner_res));
    auto owner =
        std::move(std::get<RequestIdCache::OwnerStarted>(owner_res).guard);

    auto attach_res = cache.begin_or_attach("req_fail");
    REQUIRE(std::holds_alternative<RequestIdCache::AttachInFlight>(attach_res));
    auto waiter_fut =
        std::get<RequestIdCache::AttachInFlight>(attach_res).future;

    owner.complete_failure(CaptureError{
        .error = ws::make_error(AcquisitionErrorCode::CaptureNotFound,
                                std::string("manual lock held"),
                                std::string("acquisition")),
        .upstream_domain = std::string("hardware"),
        .upstream_code = std::string("ManualLockActive"),
    });

    auto waited = waiter_fut.get();
    REQUIRE(!waited.has_value());
    CHECK(waited.error().wire_domain() == "hardware");
    CHECK(waited.error().wire_code() == "ManualLockActive");

    // Subsequent retry MUST start freshly (not cached).
    auto retry_res = cache.begin_or_attach("req_fail");
    REQUIRE(std::holds_alternative<RequestIdCache::OwnerStarted>(retry_res));
    std::get<RequestIdCache::OwnerStarted>(retry_res).guard.complete_failure(
        CaptureError::from_acquisition(ws::make_error(
            AcquisitionErrorCode::NoFreeSlab, std::string("cleanup"),
            std::string("acquisition"))));
  }

  // 4. RAII OwnerGuard abandonment unblocks waiters cleanly without deadlock.
  {
    std::shared_future<CaptureResult> waiter_fut;
    {
      auto owner_res = cache.begin_or_attach("req_abandon");
      REQUIRE(std::holds_alternative<RequestIdCache::OwnerStarted>(owner_res));
      auto attach_res = cache.begin_or_attach("req_abandon");
      REQUIRE(
          std::holds_alternative<RequestIdCache::AttachInFlight>(attach_res));
      waiter_fut = std::get<RequestIdCache::AttachInFlight>(attach_res).future;
      // Leave scope without calling complete_success / complete_failure.
    }
    auto waited = waiter_fut.get();
    REQUIRE(!waited.has_value());
    CHECK(cache.in_flight_count() == 0U);
  }

  // 5. Bounded LRU eviction (max_entries = 3) never evicts active in-flight.
  {
    cache.clear_completed();
    auto inflight_res = cache.begin_or_attach("req_active_inflight");
    REQUIRE(std::holds_alternative<RequestIdCache::OwnerStarted>(inflight_res));
    auto inflight_guard =
        std::move(std::get<RequestIdCache::OwnerStarted>(inflight_res).guard);

    auto complete_id = [&](std::string_view req, std::string cap) {
      auto r = cache.begin_or_attach(req);
      REQUIRE(std::holds_alternative<RequestIdCache::OwnerStarted>(r));
      cache.complete_success(req, make_test_summary(std::move(cap), 300, 64));
    };

    complete_id("lru_1", "cap_lru_1");
    complete_id("lru_2", "cap_lru_2");
    complete_id("lru_3", "cap_lru_3");
    CHECK(cache.completed_count() == 3U);

    // Touch lru_1 so lru_2 becomes least-recently-used.
    REQUIRE(std::holds_alternative<RequestIdCache::CachedHit>(
        cache.begin_or_attach("lru_1")));

    // Insert lru_4 -> evicts lru_2; keeps lru_1, lru_3, lru_4 and active
    // in-flight entry untouched.
    complete_id("lru_4", "cap_lru_4");
    CHECK(cache.completed_count() == 3U);
    CHECK(cache.in_flight_count() == 1U);

    CHECK(std::holds_alternative<RequestIdCache::CachedHit>(
        cache.begin_or_attach("lru_1")));
    CHECK(std::holds_alternative<RequestIdCache::CachedHit>(
        cache.begin_or_attach("lru_3")));
    CHECK(std::holds_alternative<RequestIdCache::CachedHit>(
        cache.begin_or_attach("lru_4")));
    CHECK(std::holds_alternative<RequestIdCache::AttachInFlight>(
        cache.begin_or_attach("req_active_inflight")));

    // lru_2 was evicted so it starts fresh as OwnerStarted.
    auto lru2_again = cache.begin_or_attach("lru_2");
    REQUIRE(std::holds_alternative<RequestIdCache::OwnerStarted>(lru2_again));

    inflight_guard.complete_failure(CaptureError::from_acquisition(
        ws::make_error(AcquisitionErrorCode::QueueFull, std::string("done"),
                       std::string("acquisition"))));
  }

  // 6. Injectable-clock TTL expiry & hot set_ttl_s().
  {
    cache.clear_completed();
    elapsed_s.store(100, std::memory_order_release);
    cache.set_ttl_s(60);

    auto r = cache.begin_or_attach("req_ttl");
    REQUIRE(std::holds_alternative<RequestIdCache::OwnerStarted>(r));
    std::get<RequestIdCache::OwnerStarted>(r).guard.complete_success(
        make_test_summary("cap_ttl", 400, 64));

    elapsed_s.store(159, std::memory_order_release);
    CHECK(std::holds_alternative<RequestIdCache::CachedHit>(
        cache.begin_or_attach("req_ttl")));

    // Hot-shorten TTL to 30s -> 159 - 100 = 59s >= 30s -> immediately expired!
    cache.set_ttl_s(30);
    CHECK(cache.ttl_s() == 30U);
    auto expired = cache.begin_or_attach("req_ttl");
    REQUIRE(std::holds_alternative<RequestIdCache::OwnerStarted>(expired));
    std::get<RequestIdCache::OwnerStarted>(expired).guard.complete_success(
        make_test_summary("cap_ttl_v2", 401, 64));

    // Advance by 30s from t=159 to t=189 -> expires again.
    elapsed_s.store(189, std::memory_order_release);
    CHECK(cache.completed_count() == 0U);
    auto expired2 = cache.begin_or_attach("req_ttl");
    REQUIRE(std::holds_alternative<RequestIdCache::OwnerStarted>(expired2));
  }

  // 7. cancel_all unblocks all in-flight waiters cleanly on shutdown.
  {
    auto o1 = cache.begin_or_attach("req_shutdown_1");
    auto o2 = cache.begin_or_attach("req_shutdown_2");
    REQUIRE(std::holds_alternative<RequestIdCache::OwnerStarted>(o1));
    REQUIRE(std::holds_alternative<RequestIdCache::OwnerStarted>(o2));

    auto a1 = cache.begin_or_attach("req_shutdown_1");
    auto a2 = cache.begin_or_attach("req_shutdown_2");
    REQUIRE(std::holds_alternative<RequestIdCache::AttachInFlight>(a1));
    REQUIRE(std::holds_alternative<RequestIdCache::AttachInFlight>(a2));

    auto f1 = std::get<RequestIdCache::AttachInFlight>(a1).future;
    auto f2 = std::get<RequestIdCache::AttachInFlight>(a2).future;

    std::thread canceller([&]() {
      cache.cancel_all(CaptureError::from_acquisition(ws::make_error(
          AcquisitionErrorCode::QueueFull, std::string("system stopping"),
          std::string("acquisition"))));
    });

    auto r1 = f1.get();
    auto r2 = f2.get();
    canceller.join();

    REQUIRE(!r1.has_value());
    REQUIRE(!r2.has_value());
    CHECK(r1.error().error.code == AcquisitionErrorCode::QueueFull);
    CHECK(r2.error().error.code == AcquisitionErrorCode::QueueFull);
    CHECK(cache.in_flight_count() == 0U);
  }
}

TEST_CASE(
    "CaptureStore evict_oldest_unpinned_ram_entry skips pinned slabs and "
    "persist_pending lookups never fail with transient CaptureNotFound",
    "[acquisition][capture_store][reclamation]") {
  ScopedTempDir tmp;
  const auto data_dir = tmp.path() / "captures";

  // 1. evict_oldest_unpinned_ram_entry skips pinned slabs and preserves them.
  {
    auto pool_res = SlabPool::create(SlabPoolConfig{
        .max_samples_per_capture = 256,
        .preview_slab_count = 2,
        .capture_ring_slabs = 2,
    });
    REQUIRE(pool_res.has_value());
    auto pool = std::move(*pool_res);

    CaptureStore store(CaptureStoreConfig{
        .data_dir = data_dir / "unpinned",
        .max_ram_entries = 2,
        .persist_captures = false,
        .scan_existing_on_start = false,
    });

    auto s1 = pool->acquire_capture();
    auto s2 = pool->acquire_capture();
    REQUIRE(s1.has_value());
    REQUIRE(s2.has_value());
    fill_deterministic_slab(*s1, 64, 1);
    fill_deterministic_slab(*s2, 64, 2);

    REQUIRE(
        store.store_capture(std::move(*s1), make_test_summary("cap_p1", 10, 64))
            .has_value());
    REQUIRE(
        store.store_capture(std::move(*s2), make_test_summary("cap_p2", 20, 64))
            .has_value());
    REQUIRE(pool->free_capture_slabs() == 0U);

    // Pin BOTH cap_p1 and cap_p2 -> evict_oldest_unpinned_ram_entry must NOT
    // destroy either entry.
    {
      auto v1 = store.get_capture_view("cap_p1");
      auto v2 = store.get_capture_view("cap_p2");
      REQUIRE(v1.has_value());
      REQUIRE(v2.has_value());

      CHECK(!store.evict_oldest_unpinned_ram_entry());
      CHECK(store.ram_entry_count() == 2U);
      CHECK(store.get_metadata("cap_p1").has_value());
      CHECK(store.get_metadata("cap_p2").has_value());

      // Unpin cap_p2 while keeping cap_p1 pinned -> evicts cap_p2 and frees its
      // slab while keeping cap_p1 intact and in RAM.
      *v2 = CaptureViewRef{};
      CHECK(store.evict_oldest_unpinned_ram_entry());
      CHECK(pool->free_capture_slabs() == 1U);
      CHECK(store.ram_entry_count() == 1U);
      auto meta1 = store.get_metadata("cap_p1");
      REQUIRE(meta1.has_value());
      CHECK(meta1->in_ram);
      CHECK(!store.get_metadata("cap_p2").has_value());
    }

    store.stop();
    store.release_ram_slabs();
  }

  // 2. Standalone CaptureStore with max_ram_entries < capture_ring_slabs:
  //    evicting a capture from RAM while persist_pending == true must wait
  //    cleanly in get_capture_view() and open_raw_stream() instead of
  //    returning transient CaptureNotFound.
  {
    auto pool_res = SlabPool::create(SlabPoolConfig{
        .max_samples_per_capture = 4096,
        .preview_slab_count = 2,
        .capture_ring_slabs = 4,
    });
    REQUIRE(pool_res.has_value());
    auto pool = std::move(*pool_res);

    CaptureStore store(CaptureStoreConfig{
        .data_dir = data_dir / "pending",
        .max_ram_entries = 1,
        .persist_captures = true,
        .scan_existing_on_start = false,
    });

    for (int i = 0; i < 4; ++i) {
      auto s_first = pool->acquire_capture();
      auto s_second = pool->acquire_capture();
      REQUIRE(s_first.has_value());
      REQUIRE(s_second.has_value());
      fill_deterministic_slab(*s_first, 2048,
                              static_cast<std::int16_t>(100 + i));
      fill_deterministic_slab(*s_second, 2048,
                              static_cast<std::int16_t>(200 + i));

      const std::string id_a = "cap_pend_a_" + std::to_string(i);
      const std::string id_b = "cap_pend_b_" + std::to_string(i);
      REQUIRE(store
                  .store_capture(std::move(*s_first),
                                 make_test_summary(id_a, 1000 + i, 2048))
                  .has_value());
      // Immediately evicts id_a from RAM while its persistence job is queued or
      // actively running.
      REQUIRE(store
                  .store_capture(std::move(*s_second),
                                 make_test_summary(id_b, 2000 + i, 2048))
                  .has_value());

      // Lookups on id_a immediately after RAM eviction MUST succeed cleanly!
      auto view_a = store.get_capture_view(id_a);
      REQUIRE(view_a.has_value());
      CHECK(view_a->metadata().num_samples == 2048U);

      auto stream_a = store.open_raw_stream(id_a, RawCapturePart::Bin);
      REQUIRE(stream_a.has_value());
      auto hdr = stream_a->read_chunk(0U, 8U);
      REQUIRE(hdr.has_value());
      CHECK(std::string_view(reinterpret_cast<const char*>(hdr->data.data()),
                             hdr->data.size()) == "SCOPBIN1");

      REQUIRE(store.flush_persistence(std::chrono::seconds(5)));
    }

    store.stop();
    store.release_ram_slabs();
  }
}

TEST_CASE(
    "CaptureStore O_EXCL refuses pre-existing stale .tmp files without "
    "truncation",
    "[acquisition][capture_store][persistence][o_excl]") {
  ScopedTempDir root;
  const std::filesystem::path data_dir = root.path() / "captures";
  std::filesystem::create_directories(data_dir);

  auto pool_res = SlabPool::create(SlabPoolConfig{
      .max_samples_per_capture = 128,
      .preview_slab_count = 2,
      .capture_ring_slabs = 4,
  });
  REQUIRE(pool_res.has_value());
  auto& pool = *pool_res;

  struct PersistOutcome {
    CaptureId id;
    bool success = false;
    std::uint64_t bytes = 0;
    std::optional<AcquisitionError> error;
  };
  std::mutex cb_mutex;
  std::vector<PersistOutcome> outcomes;

  CaptureStore store(
      CaptureStoreConfig{
          .data_dir = data_dir,
          .max_ram_entries = 4,
          .persist_captures = true,
          .scan_existing_on_start = false,
      },
      [&](const CaptureId& id, bool success, std::uint64_t bytes_written,
          std::optional<AcquisitionError> error) {
        std::scoped_lock lock(cb_mutex);
        outcomes.push_back(PersistOutcome{
            .id = id,
            .success = success,
            .bytes = bytes_written,
            .error = std::move(error),
        });
      });

  // 1. Stale .bin.tmp sentinel must NOT be truncated or removed.
  const std::string bin_sentinel = "STALE_BIN_TMP_SENTINEL_DO_NOT_TRUNCATE";
  const std::filesystem::path stale_bin_tmp =
      data_dir / "cap_stale_bin.bin.tmp";
  {
    std::ofstream out(stale_bin_tmp, std::ios::binary | std::ios::trunc);
    REQUIRE(out.is_open());
    out << bin_sentinel;
  }

  {
    auto slab = pool->acquire_capture();
    REQUIRE(slab.has_value());
    fill_deterministic_slab(*slab, 64, 11);
    auto stored = store.store_capture(
        std::move(*slab), make_test_summary("cap_stale_bin", 1000, 64));
    REQUIRE(stored.has_value());
    REQUIRE(store.flush_persistence(std::chrono::seconds(5)));
  }

  {
    std::scoped_lock lock(cb_mutex);
    REQUIRE(outcomes.size() == 1U);
    CHECK(outcomes[0].id == "cap_stale_bin");
    CHECK(!outcomes[0].success);
    CHECK(outcomes[0].bytes == 0U);
    const auto& err = outcomes[0].error;
    REQUIRE(err.has_value());
    if (err.has_value()) {
      CHECK(err->code == AcquisitionErrorCode::PersistenceFailed);
    }
  }
  REQUIRE(std::filesystem::exists(stale_bin_tmp));
  const std::vector<std::uint8_t> bin_tmp_bytes =
      read_file_bytes(stale_bin_tmp);
  CHECK(std::string(bin_tmp_bytes.begin(), bin_tmp_bytes.end()) ==
        bin_sentinel);
  CHECK(!std::filesystem::exists(data_dir / "cap_stale_bin.bin"));
  CHECK(!std::filesystem::exists(data_dir / "cap_stale_bin.json"));

  auto meta_bin = store.get_metadata("cap_stale_bin");
  REQUIRE(meta_bin.has_value());
  CHECK(meta_bin->in_ram);
  CHECK(!meta_bin->persisted);

  // 2. Stale .json.tmp sentinel must NOT be truncated or removed.
  const std::string json_sentinel = "STALE_JSON_TMP_SENTINEL_DO_NOT_TRUNCATE";
  const std::filesystem::path stale_json_tmp =
      data_dir / "cap_stale_json.json.tmp";
  {
    std::ofstream out(stale_json_tmp, std::ios::binary | std::ios::trunc);
    REQUIRE(out.is_open());
    out << json_sentinel;
  }

  {
    auto slab = pool->acquire_capture();
    REQUIRE(slab.has_value());
    fill_deterministic_slab(*slab, 64, 22);
    auto stored = store.store_capture(
        std::move(*slab), make_test_summary("cap_stale_json", 2000, 64));
    REQUIRE(stored.has_value());
    REQUIRE(store.flush_persistence(std::chrono::seconds(5)));
  }

  {
    std::scoped_lock lock(cb_mutex);
    REQUIRE(outcomes.size() == 2U);
    CHECK(outcomes[1].id == "cap_stale_json");
    CHECK(!outcomes[1].success);
    CHECK(outcomes[1].bytes == 0U);
    const auto& err = outcomes[1].error;
    REQUIRE(err.has_value());
    if (err.has_value()) {
      CHECK(err->code == AcquisitionErrorCode::PersistenceFailed);
    }
  }
  REQUIRE(std::filesystem::exists(stale_json_tmp));
  const std::vector<std::uint8_t> json_tmp_bytes =
      read_file_bytes(stale_json_tmp);
  CHECK(std::string(json_tmp_bytes.begin(), json_tmp_bytes.end()) ==
        json_sentinel);
  CHECK(!std::filesystem::exists(data_dir / "cap_stale_json.json"));

  auto meta_json = store.get_metadata("cap_stale_json");
  REQUIRE(meta_json.has_value());
  CHECK(meta_json->in_ram);
  CHECK(!meta_json->persisted);

  // 3. Removing stale .tmp files allows clean persistence with zero leftovers.
  REQUIRE(std::filesystem::remove(stale_bin_tmp));
  REQUIRE(std::filesystem::remove(stale_json_tmp));

  {
    auto slab = pool->acquire_capture();
    REQUIRE(slab.has_value());
    fill_deterministic_slab(*slab, 64, 33);
    auto stored = store.store_capture(
        std::move(*slab), make_test_summary("cap_stale_bin", 3000, 64));
    REQUIRE(stored.has_value());
    REQUIRE(store.flush_persistence(std::chrono::seconds(5)));
  }

  {
    std::scoped_lock lock(cb_mutex);
    REQUIRE(outcomes.size() == 3U);
    CHECK(outcomes[2].id == "cap_stale_bin");
    CHECK(outcomes[2].success);
    CHECK(outcomes[2].bytes > kSoaBinHeaderSize);
    CHECK(!outcomes[2].error.has_value());
  }
  CHECK(std::filesystem::exists(data_dir / "cap_stale_bin.bin"));
  CHECK(std::filesystem::exists(data_dir / "cap_stale_bin.json"));
  CHECK(!std::filesystem::exists(stale_bin_tmp));
  CHECK(!std::filesystem::exists(data_dir / "cap_stale_bin.json.tmp"));

  store.stop();
  store.release_ram_slabs();
}

TEST_CASE("CaptureStore deletes the oldest captures beyond the disk limit",
          "[acquisition][capture_store][retention]") {
  constexpr std::size_t kSamples = 4096;
  const ScopedTempDir tmp;
  auto pool = SlabPool::create({.max_samples_per_capture = kSamples,
                                .preview_slab_count = 2,
                                .capture_ring_slabs = 4});
  REQUIRE(pool.has_value());
  {
    std::ofstream(tmp.path() / "notes.json") << "{}";
    std::ofstream(tmp.path() / "keep.txt") << "mine";
  }

  std::atomic<std::uint64_t> capture_bytes{0};
  const auto on_persisted = [&](const CaptureId&, bool ok, std::uint64_t bytes,
                                const std::optional<AcquisitionError>&) {
    capture_bytes.store(ok ? bytes : 0U);
  };
  const auto store_one = [&](CaptureStore& store, int n) {
    auto slab = (*pool)->acquire_capture();
    REQUIRE(slab.has_value());
    fill_deterministic_slab(*slab, kSamples, static_cast<std::int16_t>(n));
    REQUIRE(store
                .store_capture(std::move(*slab),
                               make_test_summary("cap-" + std::to_string(n),
                                                 1000U + n, kSamples))
                .has_value());
    REQUIRE(store.flush_persistence());
  };
  const auto files_of = [&](int n) {
    const std::string base = "cap-" + std::to_string(n);
    return static_cast<int>(
               std::filesystem::exists(tmp.path() / (base + ".bin"))) +
           static_cast<int>(
               std::filesystem::exists(tmp.path() / (base + ".json")));
  };
  const auto wait_until_gone = [&](int n) {
    for (int i = 0; i < 400 && files_of(n) != 0; ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds{5});
    }
    return files_of(n) == 0;
  };

  {
    CaptureStore store({.data_dir = tmp.path(), .max_ram_entries = 2},
                       on_persisted);
    store_one(store, 1);
    store_one(store, 2);
    store_one(store, 3);  // Evicts cap-1 from RAM.
    REQUIRE(capture_bytes.load() > 0U);
    CHECK(files_of(1) == 2);

    // Readers that opened cap-1 before its deletion keep working.
    auto stream = store.open_raw_stream("cap-1", RawCapturePart::Bin);
    auto view = store.get_capture_view("cap-1");
    REQUIRE(stream.has_value());
    REQUIRE(view.has_value());

    // Room for two and a half: cap-1 and cap-2 go once cap-4 arrives.
    store.set_max_disk_bytes(capture_bytes.load() * 5U / 2U);
    CHECK(wait_until_gone(1));
    CHECK(files_of(2) == 2);
    store_one(store, 4);
    CHECK(files_of(2) == 0);
    CHECK(files_of(3) == 2);
    CHECK(files_of(4) == 2);

    CHECK(read_all_from_stream(*stream, 1000).size() == stream->total_bytes);
    CHECK(view->analog_span(kChannelA).size() == kSamples);
    const auto gone = store.get_metadata("cap-1");
    REQUIRE_FALSE(gone.has_value());
    CHECK(gone.error().code == AcquisitionErrorCode::CaptureNotFound);
    CHECK(store.list_captures().captures.size() == 2U);

    // Below one capture: the newest stays, and cap-3 is still served from RAM.
    store.set_max_disk_bytes(1U);
    CHECK(wait_until_gone(3));
    CHECK(files_of(4) == 2);
    const auto in_ram = store.get_metadata("cap-3");
    REQUIRE(in_ram.has_value());
    CHECK_FALSE(in_ram->persisted);
    CHECK(in_ram->temporary);
    CHECK(in_ram->save_failed);  // Its files are gone.
    CHECK(store.list_captures().captures.back().save_failed);
    CHECK(store.get_capture_view("cap-3").has_value());

    store.set_max_disk_bytes(0U);
    store_one(store, 5);
    CHECK(files_of(4) + files_of(5) == 4);
  }

  // Captures found at startup count too; other files are never touched.
  const CaptureStore restarted({.data_dir = tmp.path(), .max_disk_bytes = 1U});
  CHECK(wait_until_gone(4));
  CHECK(files_of(5) == 2);
  CHECK(std::filesystem::exists(tmp.path() / "notes.json"));
  CHECK(std::filesystem::exists(tmp.path() / "keep.txt"));
}

TEST_CASE("CaptureStore lookups never bring a deleted capture back",
          "[acquisition][capture_store][retention][concurrency]") {
  constexpr std::size_t kSamples = 256;
  constexpr int kCaptures = 60;
  const ScopedTempDir tmp;
  auto pool = SlabPool::create({.max_samples_per_capture = kSamples,
                                .preview_slab_count = 2,
                                .capture_ring_slabs = 6});
  REQUIRE(pool.has_value());
  CaptureStore store(
      {.data_dir = tmp.path(), .max_ram_entries = 1, .max_disk_bytes = 1U});

  std::atomic<bool> done{false};
  std::atomic<int> newest{0};
  std::vector<std::thread> readers;
  readers.reserve(3U);
  for (int t = 0; t < 3; ++t) {
    readers.emplace_back([&, t]() {
      while (!done.load()) {
        for (int back = 0; back < 4; ++back) {
          const std::string id =
              "cap-" + std::to_string(std::max(0, newest.load() - back));
          if (t == 0) {
            (void)store.get_metadata(id).has_value();
          } else {
            (void)store.get_capture_view(id).has_value();
          }
        }
      }
    });
  }
  bool stored_all = true;
  for (int n = 0; n < kCaptures; ++n) {
    auto slab = (*pool)->acquire_capture();
    for (int i = 0; i < 1000 && !slab.has_value(); ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds{1});
      slab = (*pool)->acquire_capture();
    }
    if (!slab.has_value()) {
      stored_all = false;
      break;
    }
    fill_deterministic_slab(*slab, kSamples, static_cast<std::int16_t>(n));
    stored_all =
        store
            .store_capture(std::move(*slab),
                           make_test_summary("cap-" + std::to_string(n),
                                             1000U + n, kSamples))
            .has_value() &&
        stored_all;
    newest.store(n);
  }
  const bool flushed = store.flush_persistence();
  done.store(true);
  for (auto& reader : readers) {
    reader.join();
  }
  REQUIRE(stored_all);
  REQUIRE(flushed);
  const auto listed = store.list_captures().captures;
  REQUIRE(listed.size() == 1U);
  CHECK(listed.front().capture_id == "cap-" + std::to_string(kCaptures - 1));
}

TEST_CASE("CaptureStore hides captures as soon as their deletion starts",
          "[acquisition][capture_store][retention][concurrency]") {
  constexpr std::size_t kSamples = 256;
  constexpr int kCaptures = 200;
  const ScopedTempDir tmp;
  auto pool = SlabPool::create({.max_samples_per_capture = kSamples,
                                .preview_slab_count = 2,
                                .capture_ring_slabs = 6});
  REQUIRE(pool.has_value());
  CaptureStore store({.data_dir = tmp.path(), .max_ram_entries = 1});
  for (int n = 0; n < kCaptures; ++n) {
    auto slab = (*pool)->acquire_capture();
    REQUIRE(slab.has_value());
    fill_deterministic_slab(*slab, kSamples, static_cast<std::int16_t>(n));
    REQUIRE(store
                .store_capture(std::move(*slab),
                               make_test_summary("cap-" + std::to_string(n),
                                                 1000U + n, kSamples))
                .has_value());
    REQUIRE(store.flush_persistence());
  }

  // Only the newest survives. The files of the others are deleted one by one
  // while the store keeps answering.
  store.set_max_disk_bytes(1U);
  const std::string last_victim = "cap-" + std::to_string(kCaptures - 2);
  int ghosts_listed = 0;
  int ghosts_found = 0;
  int ghosts_opened = 0;
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds{10};
  std::size_t left = kCaptures;
  while (left > 1U && std::chrono::steady_clock::now() < deadline) {
    const auto listed = store.list_captures().captures;
    ghosts_listed +=
        static_cast<int>(std::ranges::count_if(listed, [](const auto& item) {
          return !item.in_ram && !item.persisted;
        }));
    // Once the deletion has started, no lookup may still find the capture.
    left = store.total_entry_count();
    if (left < static_cast<std::size_t>(kCaptures) || ghosts_listed > 0) {
      ghosts_found += store.get_metadata(last_victim).has_value() ? 1 : 0;
      ghosts_opened +=
          store.open_raw_stream(last_victim, RawCapturePart::Json).has_value()
              ? 1
              : 0;
    }
  }
  CHECK(left == 1U);
  CHECK(ghosts_listed == 0);
  CHECK(ghosts_found == 0);
  CHECK(ghosts_opened == 0);
}

TEST_CASE("CaptureStore keeps the request source and marks temporary captures",
          "[acquisition][capture_store][source]") {
  constexpr std::size_t kSamples = 64;
  const ScopedTempDir tmp;
  auto pool = SlabPool::create({.max_samples_per_capture = kSamples,
                                .preview_slab_count = 2,
                                .capture_ring_slabs = 4});
  REQUIRE(pool.has_value());

  const auto store_one = [&](CaptureStore& store, const std::string& id,
                             std::optional<ws::RequestSource> source,
                             std::optional<bool> persist =
                                 std::nullopt) -> CaptureSummary {
    auto slab = (*pool)->acquire_capture();
    REQUIRE(slab.has_value());
    fill_deterministic_slab(*slab, kSamples, 1);
    CaptureSummary summary = make_test_summary(id, 1000, kSamples);
    summary.source = source;
    auto stored = store.store_capture(std::move(*slab), summary, persist);
    REQUIRE(stored.has_value());
    return *stored;
  };
  const auto listed = [](CaptureStore& store, std::string_view id) {
    const auto list = store.list_captures();
    const auto it =
        std::ranges::find(list.captures, id, &CaptureListItem::capture_id);
    REQUIRE(it != list.captures.end());
    return *it;
  };

  {
    // The writer is held back after its first file, so "queued" stays queued.
    std::promise<void> release;
    auto released = release.get_future().share();
    CaptureStore store({.data_dir = tmp.path()},
                       [released](const CaptureId&, bool, std::uint64_t,
                                  const std::optional<AcquisitionError>&) {
                         released.wait();
                       });
    const auto first = store_one(store, "cap-ui", ws::RequestSource::Ui);
    const auto queued = store_one(store, "cap-agent", ws::RequestSource::Agent);
    CHECK_FALSE(queued.temporary);
    CHECK_FALSE(listed(store, "cap-agent").persisted);
    CHECK_FALSE(listed(store, "cap-agent").temporary);
    CHECK(listed(store, "cap-agent").source == ws::RequestSource::Agent);

    const auto unsaved = store_one(store, "cap-ram", std::nullopt, false);
    CHECK(unsaved.temporary);
    CHECK(listed(store, "cap-ram").temporary);
    CHECK_FALSE(listed(store, "cap-ram").save_failed);  // Nobody tried.
    CHECK_FALSE(listed(store, "cap-agent").save_failed);
    CHECK_FALSE(listed(store, "cap-ram").source.has_value());

    release.set_value();
    REQUIRE(store.flush_persistence());
    CHECK_FALSE(listed(store, "cap-ui").temporary);
    CHECK(first.source == ws::RequestSource::Ui);
  }

  // A restart reads the label back from the sidecar.
  CaptureStore restarted({.data_dir = tmp.path(), .persist_captures = false});
  CHECK(listed(restarted, "cap-ui").source == ws::RequestSource::Ui);
  CHECK(listed(restarted, "cap-agent").source == ws::RequestSource::Agent);
  CHECK_FALSE(listed(restarted, "cap-agent").temporary);

  // Persistence switched off in the settings; a request can still ask for it.
  CHECK(store_one(restarted, "cap-off", std::nullopt).temporary);
  CHECK_FALSE(store_one(restarted, "cap-on", std::nullopt, true).temporary);
}

TEST_CASE("Sidecars without a known source still load, without a mark",
          "[acquisition][capture_store][source]") {
  const CaptureSummary summary = make_test_summary("cap-old", 1000, 64);
  auto sidecar = nlohmann::json::parse(serialize_capture_sidecar_json(summary));
  CHECK_FALSE(sidecar.contains("source"));

  for (const char* source : {"", "robot"}) {
    if (*source != '\0') {
      sidecar["source"] = source;
    }
    const auto parsed = parse_capture_sidecar_json(sidecar.dump());
    REQUIRE(parsed.has_value());
    CHECK_FALSE(parsed->source.has_value());
    CHECK_FALSE(parsed->temporary);
  }
}
