#include <user_types.h>
// Include hardware_system.h AFTER user_types.h to verify include-guard
// coexistence and public header isolation from src/details/.
#include <systems/hardware/hardware_system.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <new>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

#include "details/systems/hardware/device_profile.h"
#include "details/systems/hardware/ioscilloscope.h"
#include "details/systems/hardware/mock_driver.h"
#include "details/systems/hardware/mock_motion.h"

#ifdef __has_feature
#define SCOPED_TEST_HAS_ASAN __has_feature(address_sanitizer)
#define SCOPED_TEST_HAS_TSAN __has_feature(thread_sanitizer)
#else
#define SCOPED_TEST_HAS_ASAN 0
#define SCOPED_TEST_HAS_TSAN 0
#endif

#if defined(__SANITIZE_ADDRESS__) || SCOPED_TEST_HAS_ASAN || \
    defined(__SANITIZE_THREAD__) || SCOPED_TEST_HAS_TSAN
#define SCOPED_TEST_ALLOC_COUNTER 0
#else
#define SCOPED_TEST_ALLOC_COUNTER 1
#endif

#if SCOPED_TEST_ALLOC_COUNTER
namespace {

// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
thread_local bool g_track_allocs = false;
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
thread_local std::size_t g_alloc_count = 0;

void record_alloc() noexcept {
  if (g_track_allocs) {
    ++g_alloc_count;
  }
}

void* checked_malloc(std::size_t size) {
  record_alloc();
  const std::size_t alloc_size = (size == 0U) ? 1U : size;
  // NOLINTNEXTLINE(cppcoreguidelines-no-malloc)
  void* ptr = std::malloc(alloc_size);
  if (ptr == nullptr) {
    throw std::bad_alloc();
  }
  return ptr;
}

void* checked_aligned_alloc(std::size_t size, std::size_t alignment) {
  record_alloc();
  const std::size_t align = std::max(alignment, alignof(void*));
  const std::size_t alloc_size = (size == 0U) ? align : size;
  const std::size_t rounded = ((alloc_size + align - 1U) / align) * align;
  void* ptr = nullptr;
  if (::posix_memalign(&ptr, align, rounded) != 0 || ptr == nullptr) {
    throw std::bad_alloc();
  }
  return ptr;
}

}  // namespace

void* operator new(std::size_t size) { return checked_malloc(size); }

void* operator new[](std::size_t size) { return checked_malloc(size); }

void* operator new(std::size_t size, std::align_val_t alignment) {
  return checked_aligned_alloc(size, static_cast<std::size_t>(alignment));
}

void* operator new[](std::size_t size, std::align_val_t alignment) {
  return checked_aligned_alloc(size, static_cast<std::size_t>(alignment));
}

void operator delete(void* ptr) noexcept {
  // NOLINTNEXTLINE(cppcoreguidelines-no-malloc)
  std::free(ptr);
}

void operator delete[](void* ptr) noexcept {
  // NOLINTNEXTLINE(cppcoreguidelines-no-malloc)
  std::free(ptr);
}

void operator delete(void* ptr, std::size_t /*size*/) noexcept {
  // NOLINTNEXTLINE(cppcoreguidelines-no-malloc)
  std::free(ptr);
}

void operator delete[](void* ptr, std::size_t /*size*/) noexcept {
  // NOLINTNEXTLINE(cppcoreguidelines-no-malloc)
  std::free(ptr);
}

void operator delete(void* ptr, std::align_val_t /*alignment*/) noexcept {
  // NOLINTNEXTLINE(cppcoreguidelines-no-malloc)
  std::free(ptr);
}

void operator delete[](void* ptr, std::align_val_t /*alignment*/) noexcept {
  // NOLINTNEXTLINE(cppcoreguidelines-no-malloc)
  std::free(ptr);
}

void operator delete(void* ptr, std::size_t /*size*/,
                     std::align_val_t /*alignment*/) noexcept {
  // NOLINTNEXTLINE(cppcoreguidelines-no-malloc)
  std::free(ptr);
}

void operator delete[](void* ptr, std::size_t /*size*/,
                       std::align_val_t /*alignment*/) noexcept {
  // NOLINTNEXTLINE(cppcoreguidelines-no-malloc)
  std::free(ptr);
}
#endif

namespace {

using namespace ws::systems::hardware;
using namespace ws::systems::hardware::detail;

class ScopedAllocGuard {
 public:
  ScopedAllocGuard() noexcept {
#if SCOPED_TEST_ALLOC_COUNTER
    g_alloc_count = 0;
    g_track_allocs = true;
#endif
  }

  ~ScopedAllocGuard() {
#if SCOPED_TEST_ALLOC_COUNTER
    g_track_allocs = false;
#endif
  }

  ScopedAllocGuard(const ScopedAllocGuard&) = delete;
  ScopedAllocGuard& operator=(const ScopedAllocGuard&) = delete;

  [[nodiscard]] std::size_t count() const noexcept {
#if SCOPED_TEST_ALLOC_COUNTER
    return g_alloc_count;
#else
    return 0;
#endif
  }
};

class TempDir {
 public:
  TempDir() {
    const std::string tmpl =
        (std::filesystem::temp_directory_path() / "scope_lab_hw_test_XXXXXX")
            .string();
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    char* created = ::mkdtemp(buf.data());
    REQUIRE(created != nullptr);
    path_ = std::filesystem::path(created);
  }

  ~TempDir() {
    std::error_code ec;
    std::filesystem::remove_all(path_, ec);
  }

  TempDir(const TempDir&) = delete;
  TempDir& operator=(const TempDir&) = delete;

  [[nodiscard]] const std::filesystem::path& path() const noexcept {
    return path_;
  }

  [[nodiscard]] std::filesystem::path write_file(
      const std::filesystem::path& rel_path, std::string_view content) const {
    const auto full = path_ / rel_path;
    std::filesystem::create_directories(full.parent_path());
    std::ofstream out(full, std::ios::out | std::ios::binary | std::ios::trunc);
    REQUIRE(out.is_open());
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    out.flush();
    REQUIRE(out.good());
    return full;
  }

 private:
  std::filesystem::path path_;
};

[[nodiscard]] std::filesystem::path locate_profiles_dir() {
  std::filesystem::path dir = std::filesystem::current_path();
  for (int depth = 0; depth < 6; ++depth) {
    const auto candidate = dir / "config" / "profiles";
    if (std::filesystem::exists(candidate / "ps5444d_mso.json")) {
      return candidate;
    }
    if (!dir.has_parent_path() || dir == dir.parent_path()) {
      break;
    }
    dir = dir.parent_path();
  }
  return {"config/profiles"};
}

struct OwnedCaptureBuffers {
  explicit OwnedCaptureBuffers(std::size_t samples) {
    for (auto& buf : analog) {
      buf.assign(samples, 0);
    }
    for (auto& buf : digital) {
      buf.assign(samples, 0);
    }
  }

  [[nodiscard]] CaptureBufferTarget target() noexcept {
    CaptureBufferTarget out;
    for (std::size_t i = 0; i < kAnalogChannelCount; ++i) {
      out.analog[i] = std::span<std::int16_t>(analog[i]);
    }
    for (std::size_t i = 0; i < kDigitalPortCount; ++i) {
      out.digital[i] = std::span<std::int16_t>(digital[i]);
    }
    return out;
  }

  std::array<std::vector<std::int16_t>, kAnalogChannelCount> analog;
  std::array<std::vector<std::int16_t>, kDigitalPortCount> digital;
};

}  // namespace

TEST_CASE("user_types.h exposes hardware types and all 12 HardwareErrorCodes",
          "[hardware][types]") {
  const std::array<std::pair<HardwareErrorCode, std::string_view>, 12> kCodes{{
      {HardwareErrorCode::DeviceNotFound, "DeviceNotFound"},
      {HardwareErrorCode::DeviceBusy, "DeviceBusy"},
      {HardwareErrorCode::HardwareReleased, "HardwareReleased"},
      {HardwareErrorCode::DriverError, "DriverError"},
      {HardwareErrorCode::ManualLockActive, "ManualLockActive"},
      {HardwareErrorCode::LeaseNotOwned, "LeaseNotOwned"},
      {HardwareErrorCode::ConfigInvalid, "ConfigInvalid"},
      {HardwareErrorCode::ConfigRevisionMismatch, "ConfigRevisionMismatch"},
      {HardwareErrorCode::CaptureTimeout, "CaptureTimeout"},
      {HardwareErrorCode::CaptureAborted, "CaptureAborted"},
      {HardwareErrorCode::ProfileLoadFailed, "ProfileLoadFailed"},
      {HardwareErrorCode::QueueFull, "QueueFull"},
  }};

  for (const auto& [code, expected] : kCodes) {
    REQUIRE(to_string(code) == expected);
  }

  const auto err = ws::make_error(HardwareErrorCode::ManualLockActive,
                                  "browser holds lock", "hardware");
  REQUIRE(format_hardware_error(err) ==
          "ManualLockActive: browser holds lock [hardware]");

  REQUIRE(to_string(HardwareState::Disconnected) == "disconnected");
  REQUIRE(to_string(HardwareState::Released) == "released");
  REQUIRE(to_string(HardwareState::Idle) == "idle");
  REQUIRE(to_string(HardwareState::Previewing) == "previewing");
  REQUIRE(to_string(HardwareState::Capturing) == "capturing");
  REQUIRE(to_string(HardwareState::Error) == "error");

  REQUIRE(to_string(ControlMode::Observe) == "observe");
  REQUIRE(to_string(ControlMode::Manual) == "manual");
  REQUIRE(to_string(DriverKind::Mock) == "mock");
  REQUIRE(to_string(DriverKind::Pico) == "pico");

  REQUIRE(analog_channel_index(AnalogChannelId::A) == 0U);
  REQUIRE(analog_channel_index(AnalogChannelId::D) == 3U);
  REQUIRE(analog_channel_from_index(2U) == AnalogChannelId::C);
  REQUIRE_FALSE(analog_channel_from_index(4U).has_value());
  REQUIRE(to_string(AnalogChannelId::B) == "B");

  REQUIRE(digital_port_index(DigitalPortId::Port0) == 0U);
  REQUIRE(digital_port_index(DigitalPortId::Port1) == 1U);
  REQUIRE(digital_port_from_index(1U) == DigitalPortId::Port1);
  REQUIRE_FALSE(digital_port_from_index(2U).has_value());
  REQUIRE(to_string(DigitalPortId::Port0) == "PORT0");
  REQUIRE(to_string(DigitalPortId::Port1) == "PORT1");

  REQUIRE(to_string(Coupling::Dc) == "DC");
  REQUIRE(to_string(Coupling::Ac) == "AC");
  REQUIRE(to_factor(ProbeAttenuation::X1) == 1U);
  REQUIRE(to_factor(ProbeAttenuation::X10) == 10U);
  REQUIRE(to_factor(ProbeAttenuation::X100) == 100U);
  REQUIRE(to_bits(FlexResBits::Bits16) == 16U);
  REQUIRE(to_string(FlexResBits::Bits12) == "12");
  REQUIRE(to_string(TriggerSource::Ext) == "EXT");
  REQUIRE(to_string(TriggerMode::Single) == "single");
  REQUIRE(to_string(TriggerDirection::Either) == "either");

  // Verify default config & HardwareSystemOptions compile cleanly.
  const AcquisitionConfig def = default_acquisition_config();
  REQUIRE(def.channels.size() == kAnalogChannelCount);
  REQUIRE(def.digital_ports.size() == kDigitalPortCount);
  REQUIRE(def.channels[0].enabled);

  HardwareSystemOptions opts;
  REQUIRE_FALSE(static_cast<bool>(opts.clock_now));
  REQUIRE_FALSE(static_cast<bool>(opts.driver_factory));
}

TEST_CASE("DeviceProfile loads ps5444d_mso.json and intersects capabilities",
          "[hardware][profile]") {
  const auto profiles_dir = locate_profiles_dir();
  const auto profile_path = profiles_dir / "ps5444d_mso.json";
  REQUIRE(std::filesystem::exists(profile_path));

  const auto loaded = load_device_profile_file(profile_path);
  REQUIRE(loaded.has_value());
  REQUIRE(loaded->profile_id == "ps5444d_mso");
  REQUIRE(loaded->variant == "5444DMSO");
  REQUIRE(loaded->display_name == "PicoScope 5444D MSO");
  REQUIRE(loaded->driver_family == "ps5000a");
  REQUIRE(loaded->bandwidth_mhz == Catch::Approx(200.0));
  REQUIRE(loaded->analog_channel_count == 4U);
  REQUIRE(loaded->voltage_ranges_mv.size() == 11U);
  REQUIRE(loaded->resolution_modes.size() == 5U);
  REQUIRE(loaded->digital_mso_supported);
  REQUIRE(loaded->digital_channel_count == 16U);
  REQUIRE(loaded->digital_ports.size() == 2U);
  REQUIRE(loaded->awg_present);

  // Intersect with live MockDriver capabilities (with one deliberately wider
  // live capability to confirm true intersection).
  DeviceCapabilities live = MockDriver::build_live_capabilities("5444DMSO");
  live.voltage_ranges_mv.push_back(50000);  // Not in profile -> must drop.
  live.bandwidth_mhz = 500.0;               // Clamped down to profile 200 MHz.
  live.resolution_modes[0].max_sample_rate_hz_by_channels[0] = 2'000'000'000.0;

  const DeviceCapabilities merged = intersect_capabilities(live, *loaded);
  REQUIRE(merged.profile_matched);
  REQUIRE(merged.profile_id == "ps5444d_mso");
  REQUIRE(merged.bandwidth_mhz == Catch::Approx(200.0));
  REQUIRE(merged.voltage_ranges_mv.size() == 11U);
  REQUIRE(merged.voltage_ranges_mv.back() == 20000U);

  const auto* mode8 = merged.find_resolution_mode(FlexResBits::Bits8);
  REQUIRE(mode8 != nullptr);
  REQUIRE(mode8->max_sample_rate_for_channels(1) ==
          Catch::Approx(1'000'000'000.0));
  REQUIRE(mode8->max_buffer_samples == 536'870'912ULL);

  const auto* mode16 = merged.find_resolution_mode(FlexResBits::Bits16);
  REQUIRE(mode16 != nullptr);
  REQUIRE(mode16->max_analog_channels == 1U);
  REQUIRE_FALSE(mode16->digital_ports_allowed);
  REQUIRE(mode16->adc_count_min == -32767);
  REQUIRE(mode16->adc_count_max == 32767);

  // Unknown variant fallback preserves conservative live capabilities cleanly.
  const auto unknown_lookup =
      find_device_profile_for_variant(profiles_dir, "9999UNKNOWN");
  REQUIRE(unknown_lookup.has_value());
  REQUIRE_FALSE(unknown_lookup->has_value());

  const DeviceCapabilities unknown_live =
      MockDriver::build_live_capabilities("9999UNKNOWN");
  const DeviceCapabilities unknown_merged =
      intersect_capabilities(unknown_live, *unknown_lookup);
  REQUIRE_FALSE(unknown_merged.profile_matched);
  REQUIRE(unknown_merged.variant == "9999UNKNOWN");
  REQUIRE(unknown_merged.analog_channel_count == 4U);
  REQUIRE(unknown_merged.find_resolution_mode(FlexResBits::Bits12) != nullptr);
}

TEST_CASE("DeviceProfile fails cleanly with ProfileLoadFailed on bad inputs",
          "[hardware][profile]") {
  TempDir tmp;

  const auto missing = load_device_profile_file(tmp.path() / "missing.json");
  REQUIRE_FALSE(missing.has_value());
  REQUIRE(missing.error().code == HardwareErrorCode::ProfileLoadFailed);

  const auto broken_path = tmp.write_file("broken.json", "{ not valid json");
  const auto broken = load_device_profile_file(broken_path);
  REQUIRE_FALSE(broken.has_value());
  REQUIRE(broken.error().code == HardwareErrorCode::ProfileLoadFailed);

  const auto incomplete_path =
      tmp.write_file("incomplete.json", R"({"schema_version":"0.1.0"})");
  const auto incomplete = load_device_profile_file(incomplete_path);
  REQUIRE_FALSE(incomplete.has_value());
  REQUIRE(incomplete.error().code == HardwareErrorCode::ProfileLoadFailed);

  const auto missing_dir = load_device_profiles_dir(tmp.path() / "no_such_dir");
  REQUIRE_FALSE(missing_dir.has_value());
  REQUIRE(missing_dir.error().code == HardwareErrorCode::ProfileLoadFailed);

  // MockDriver degrades gracefully (profile_matched == false) if profiles_dir
  // contains malformed JSON rather than crashing startup.
  MockDriver driver(MockDriverConfig{
      .variant = "5444DMSO",
      .profiles_dir = tmp.path(),
  });
  REQUIRE(driver.open().has_value());
  const auto caps = driver.query_capabilities();
  REQUIRE(caps.has_value());
  REQUIRE_FALSE(caps->profile_matched);
  const auto& prof_err = driver.profile_load_error();
  REQUIRE(prof_err.has_value());
  if (prof_err.has_value()) {
    REQUIRE(prof_err->code == HardwareErrorCode::ProfileLoadFailed);
  }
}

TEST_CASE("FlexRes and hardware config validation rejects invalid configs",
          "[hardware][validation]") {
  MockDriver driver(MockDriverConfig{
      .variant = "5444DMSO",
      .profiles_dir = locate_profiles_dir(),
  });
  REQUIRE(driver.open().has_value());
  const auto caps = driver.query_capabilities();
  REQUIRE(caps.has_value());
  REQUIRE(caps->profile_matched);

  // Valid baseline config.
  AcquisitionConfig valid = default_acquisition_config();
  REQUIRE(driver.validate_config(valid).has_value());

  SECTION("16-bit FlexRes allows 1 analog channel, rejects 2 channels") {
    AcquisitionConfig cfg = default_acquisition_config();
    cfg.resolution_bits = FlexResBits::Bits16;
    cfg.sample_rate_hz = 62'500'000.0;
    REQUIRE(driver.validate_config(cfg).has_value());

    cfg.channels[1].enabled = true;
    const auto res = driver.validate_config(cfg);
    REQUIRE_FALSE(res.has_value());
    REQUIRE(res.error().code == HardwareErrorCode::ConfigInvalid);
  }

  SECTION("16-bit FlexRes rejects enabled digital MSO port") {
    AcquisitionConfig cfg = default_acquisition_config();
    cfg.resolution_bits = FlexResBits::Bits16;
    cfg.sample_rate_hz = 50'000'000.0;
    cfg.digital_ports[0].enabled = true;
    const auto res = driver.validate_config(cfg);
    REQUIRE_FALSE(res.has_value());
    REQUIRE(res.error().code == HardwareErrorCode::ConfigInvalid);
  }

  SECTION("15-bit FlexRes allows 2 analog channels, rejects 3 channels") {
    AcquisitionConfig cfg = default_acquisition_config();
    cfg.resolution_bits = FlexResBits::Bits15;
    cfg.sample_rate_hz = 125'000'000.0;
    cfg.channels[1].enabled = true;
    REQUIRE(driver.validate_config(cfg).has_value());

    cfg.channels[2].enabled = true;
    const auto res = driver.validate_config(cfg);
    REQUIRE_FALSE(res.has_value());
    REQUIRE(res.error().code == HardwareErrorCode::ConfigInvalid);
  }

  SECTION("Out-of-range sample rate, voltage range, and digital threshold") {
    AcquisitionConfig over_rate = default_acquisition_config();
    over_rate.resolution_bits = FlexResBits::Bits12;
    over_rate.channels[1].enabled = true;
    over_rate.channels[2].enabled = true;
    over_rate.channels[3].enabled = true;
    over_rate.sample_rate_hz = 250'000'000.0;  // 12-bit 4-ch max is 125 MS/s.
    auto res = driver.validate_config(over_rate);
    REQUIRE_FALSE(res.has_value());
    REQUIRE(res.error().code == HardwareErrorCode::ConfigInvalid);

    AcquisitionConfig bad_range = default_acquisition_config();
    bad_range.channels[0].range_mv = 1234;
    res = driver.validate_config(bad_range);
    REQUIRE_FALSE(res.has_value());
    REQUIRE(res.error().code == HardwareErrorCode::ConfigInvalid);

    AcquisitionConfig bad_thresh = default_acquisition_config();
    bad_thresh.digital_ports[0].enabled = true;
    bad_thresh.digital_ports[0].threshold_v = 6.5;
    res = driver.validate_config(bad_thresh);
    REQUIRE_FALSE(res.has_value());
    REQUIRE(res.error().code == HardwareErrorCode::ConfigInvalid);

    AcquisitionConfig bad_pre = default_acquisition_config();
    bad_pre.pre_trigger_ratio = 1.25;
    res = driver.validate_config(bad_pre);
    REQUIRE_FALSE(res.has_value());
    REQUIRE(res.error().code == HardwareErrorCode::ConfigInvalid);

    AcquisitionConfig none_enabled = default_acquisition_config();
    none_enabled.channels[0].enabled = false;
    none_enabled.trigger.mode = TriggerMode::None;
    res = driver.validate_config(none_enabled);
    REQUIRE_FALSE(res.has_value());
    REQUIRE(res.error().code == HardwareErrorCode::ConfigInvalid);

    AcquisitionConfig bad_trig_ch = default_acquisition_config();
    bad_trig_ch.trigger.source = TriggerSource::B;  // Channel B disabled.
    res = driver.validate_config(bad_trig_ch);
    REQUIRE_FALSE(res.has_value());
    REQUIRE(res.error().code == HardwareErrorCode::ConfigInvalid);

    AcquisitionConfig bad_dig_pin = default_acquisition_config();
    bad_dig_pin.digital_ports[0].enabled = true;
    bad_dig_pin.trigger.source = TriggerSource::Port0;
    bad_dig_pin.trigger.digital_pin = 12;  // Must be in [0, 7] for PORT0.
    res = driver.validate_config(bad_dig_pin);
    REQUIRE_FALSE(res.has_value());
    REQUIRE(res.error().code == HardwareErrorCode::ConfigInvalid);
  }
}

TEST_CASE(
    "MockDriver synthesizes deterministic mixed-signal data with accurate "
    "probe scaling and zero hot-path heap allocations",
    "[hardware][mock][zero-alloc]") {
  MockDriverConfig mock_cfg;
  mock_cfg.variant = "5444DMSO";
  mock_cfg.profiles_dir = locate_profiles_dir();
  mock_cfg.seed = 0xCAFE'BABEULL;
  mock_cfg.channel_signals[3].kind = MockSignalKind::ClippedRail;

  MockDriver driver(mock_cfg);
  REQUIRE(driver.open().has_value());

  AcquisitionConfig acq = default_acquisition_config();
  acq.resolution_bits = FlexResBits::Bits12;
  acq.sample_rate_hz = 1'000'000.0;
  acq.num_samples = 1024;
  acq.pre_trigger_ratio = 0.25;
  acq.channels[0].enabled = true;
  acq.channels[0].range_mv = 1000;
  acq.channels[0].probe_attenuation = ProbeAttenuation::X1;
  acq.channels[0].offset_v = 0.1;
  acq.channels[1].enabled = true;
  acq.channels[1].range_mv = 1000;
  acq.channels[1].probe_attenuation = ProbeAttenuation::X10;
  acq.channels[1].offset_v = 0.1;
  acq.channels[2].enabled = true;
  acq.channels[2].range_mv = 1000;
  acq.channels[2].probe_attenuation = ProbeAttenuation::X100;
  acq.channels[3].enabled = true;
  acq.channels[3].range_mv = 2000;
  acq.digital_ports[0].enabled = true;
  acq.digital_ports[1].enabled = true;

  REQUIRE(driver.apply_config(acq).has_value());

  OwnedCaptureBuffers first_bufs(acq.num_samples);
  OwnedCaptureBuffers second_bufs(acq.num_samples);
  const CaptureBufferTarget first_target = first_bufs.target();
  const CaptureBufferTarget second_target = second_bufs.target();

#if SCOPED_TEST_ALLOC_COUNTER
  // Sanity-check that ScopedAllocGuard detects an actual heap allocation.
  {
    ScopedAllocGuard probe;
    std::vector<int> dummy;
    dummy.reserve(64);
    dummy.push_back(1);
    REQUIRE(probe.count() > 0U);
  }
#endif

  std::stop_source stop_src;
  HardwareResult<CapturedBlockMetadata> first_res =
      ws::unexpected_error(HardwareErrorCode::DriverError);
  {
    ScopedAllocGuard no_allocs;
    first_res =
        driver.arm_and_capture_into(first_target, 1000, stop_src.get_token());
    REQUIRE(no_allocs.count() == 0U);
  }

  REQUIRE(first_res.has_value());
  const CapturedBlockMetadata& meta = *first_res;
  // Captures are dated by the system clock unless a test fixes the base.
  const auto now_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
      std::chrono::system_clock::now().time_since_epoch());
  REQUIRE(std::chrono::nanoseconds(meta.captured_at_ns) <= now_ns);
  REQUIRE(std::chrono::nanoseconds(meta.captured_at_ns) >
          now_ns - std::chrono::minutes(1));
  REQUIRE(meta.num_samples == 1024ULL);
  REQUIRE(meta.sample_rate_hz == Catch::Approx(1'000'000.0));
  REQUIRE(meta.sample_interval_ns == Catch::Approx(1000.0));
  REQUIRE(meta.trigger_index == 256ULL);
  REQUIRE(meta.t_start_ns == -256'000);
  REQUIRE(meta.t_end_ns == 767'000);
  REQUIRE(meta.resolution_bits == FlexResBits::Bits12);
  REQUIRE(meta.trigger_fired);
  REQUIRE(meta.analog_scale_count == 4U);
  REQUIRE(meta.enabled_digital_port_count == 2U);
  REQUIRE(meta.active_digital_ports()[0] == DigitalPortId::Port0);
  REQUIRE(meta.active_digital_ports()[1] == DigitalPortId::Port1);

  // Verify probe attenuation scaling (1x vs 10x vs 100x).
  const auto scales = meta.active_analog_scales();
  REQUIRE(scales[0].volts_per_count == Catch::Approx(1.0 / 32512.0));
  REQUIRE(scales[0].offset_volts == Catch::Approx(0.1));
  REQUIRE(scales[1].volts_per_count == Catch::Approx(10.0 / 32512.0));
  REQUIRE(scales[1].offset_volts == Catch::Approx(1.0));
  REQUIRE(scales[2].volts_per_count == Catch::Approx(100.0 / 32512.0));

  // Channel D uses MockSignalKind::ClippedRail -> bit 3 must be set.
  REQUIRE((meta.clipped_channels_mask & (1U << 3U)) != 0U);
  REQUIRE((meta.clipped_channels_mask & 0x07U) == 0U);

  // Verify non-trivial analog and digital waveforms were synthesized.
  bool ch_a_varies = false;
  bool port0_varies = false;
  bool port1_varies = false;
  for (std::size_t i = 1; i < acq.num_samples; ++i) {
    if (first_bufs.analog[0][i] != first_bufs.analog[0][0]) {
      ch_a_varies = true;
    }
    if (first_bufs.digital[0][i] != first_bufs.digital[0][0]) {
      port0_varies = true;
    }
    if (first_bufs.digital[1][i] != first_bufs.digital[1][0]) {
      port1_varies = true;
    }
  }
  REQUIRE(ch_a_varies);
  REQUIRE(port0_varies);
  REQUIRE(port1_varies);

  // Repeatability: second capture produces bit-identical analog & digital data.
  const auto second_res =
      driver.arm_and_capture_into(second_target, 1000, stop_src.get_token());
  REQUIRE(second_res.has_value());
  for (std::size_t ch = 0; ch < kAnalogChannelCount; ++ch) {
    REQUIRE(first_bufs.analog[ch] == second_bufs.analog[ch]);
  }
  for (std::size_t dp = 0; dp < kDigitalPortCount; ++dp) {
    REQUIRE(first_bufs.digital[dp] == second_bufs.digital[dp]);
  }

  // Undersized caller buffer must fail with ConfigInvalid.
  OwnedCaptureBuffers too_small(64);
  const auto bad_buf = driver.arm_and_capture_into(too_small.target(), 1000,
                                                   stop_src.get_token());
  REQUIRE_FALSE(bad_buf.has_value());
  REQUIRE(bad_buf.error().code == HardwareErrorCode::ConfigInvalid);
}

TEST_CASE(
    "MockDriver fault injection covers busy, timeout, abort, clip, and "
    "disconnect",
    "[hardware][mock][faults]") {
  MockDriver driver(MockDriverConfig{
      .variant = "5444DMSO",
      .profiles_dir = locate_profiles_dir(),
  });

  // DeviceBusy on open.
  driver.set_inject_open_busy(true);
  auto open_res = driver.open();
  REQUIRE_FALSE(open_res.has_value());
  REQUIRE(open_res.error().code == HardwareErrorCode::DeviceBusy);
  REQUIRE_FALSE(driver.is_open());

  driver.set_inject_open_busy(false);
  REQUIRE(driver.open().has_value());
  REQUIRE(driver.is_open());

  AcquisitionConfig acq = default_acquisition_config();
  acq.num_samples = 256;
  acq.channels[1].enabled = true;
  REQUIRE(driver.apply_config(acq).has_value());

  OwnedCaptureBuffers bufs(acq.num_samples);
  const CaptureBufferTarget target = bufs.target();

  SECTION("inject_timeout returns CaptureTimeout") {
    driver.set_inject_timeout(true);
    std::stop_source stop_src;
    const auto res =
        driver.arm_and_capture_into(target, 15, stop_src.get_token());
    REQUIRE_FALSE(res.has_value());
    REQUIRE(res.error().code == HardwareErrorCode::CaptureTimeout);
  }

  SECTION("simulated_delay_ms exceeding timeout_ms returns CaptureTimeout") {
    driver.set_simulated_delay_ms(80);
    std::stop_source stop_src;
    const auto res =
        driver.arm_and_capture_into(target, 15, stop_src.get_token());
    REQUIRE_FALSE(res.has_value());
    REQUIRE(res.error().code == HardwareErrorCode::CaptureTimeout);
  }

  SECTION("stop_token aborts in-flight capture promptly with CaptureAborted") {
    driver.set_simulated_delay_ms(500);
    std::stop_source stop_src;
    std::thread stopper([&stop_src]() {
      std::this_thread::sleep_for(std::chrono::milliseconds(15));
      stop_src.request_stop();
    });

    const auto start = std::chrono::steady_clock::now();
    const auto res =
        driver.arm_and_capture_into(target, 1000, stop_src.get_token());
    const auto elapsed_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - start)
            .count();
    stopper.join();

    REQUIRE_FALSE(res.has_value());
    REQUIRE(res.error().code == HardwareErrorCode::CaptureAborted);
    REQUIRE(elapsed_ms < 350);
  }

  SECTION("abort_capture() aborts in-flight capture cleanly and allows retry") {
    driver.set_simulated_delay_ms(500);
    std::thread aborter([&driver]() {
      std::this_thread::sleep_for(std::chrono::milliseconds(15));
      driver.abort_capture();
    });

    std::stop_source stop_src;
    const auto res =
        driver.arm_and_capture_into(target, 1000, stop_src.get_token());
    aborter.join();

    REQUIRE_FALSE(res.has_value());
    REQUIRE(res.error().code == HardwareErrorCode::CaptureAborted);

    driver.set_simulated_delay_ms(0);
    const auto retry =
        driver.arm_and_capture_into(target, 1000, stop_src.get_token());
    REQUIRE(retry.has_value());
  }

  SECTION("inject_clip_mask drives selected channels to ADC clip rails") {
    driver.set_inject_clip_mask(0b0010U);  // Channel B only.
    std::stop_source stop_src;
    const auto res =
        driver.arm_and_capture_into(target, 500, stop_src.get_token());
    REQUIRE(res.has_value());
    REQUIRE(res->clipped_channels_mask == 0b0010U);

    bool hit_rail = false;
    for (const std::int16_t sample : bufs.analog[1]) {
      if (sample == -32512 || sample == 32512) {
        hit_rail = true;
        break;
      }
    }
    REQUIRE(hit_rail);
  }

  SECTION(
      "inject_disconnect fails subsequent HAL operations with "
      "DeviceNotFound") {
    driver.set_inject_disconnect(true);
    const auto cap_res = driver.query_capabilities();
    REQUIRE_FALSE(cap_res.has_value());
    REQUIRE(cap_res.error().code == HardwareErrorCode::DeviceNotFound);

    const auto apply_res = driver.apply_config(acq);
    REQUIRE_FALSE(apply_res.has_value());
    REQUIRE(apply_res.error().code == HardwareErrorCode::DeviceNotFound);

    std::stop_source stop_src;
    const auto capture_res =
        driver.arm_and_capture_into(target, 500, stop_src.get_token());
    REQUIRE_FALSE(capture_res.has_value());
    REQUIRE(capture_res.error().code == HardwareErrorCode::DeviceNotFound);

    REQUIRE(driver.close().has_value());
    const auto reopen_res = driver.open();
    REQUIRE_FALSE(reopen_res.has_value());
    REQUIRE(reopen_res.error().code == HardwareErrorCode::DeviceNotFound);
  }
}

TEST_CASE("MockDriver motion changes the picture and keeps the trigger",
          "[hardware][mock][motion]") {
  AcquisitionConfig acq = default_acquisition_config();
  acq.sample_rate_hz = 1'000'000.0;
  acq.num_samples = 4096;
  acq.pre_trigger_ratio = 0.25;
  for (auto& channel : acq.channels) {
    channel.enabled = true;
  }
  for (auto& port : acq.digital_ports) {
    port.enabled = true;
  }

  struct Shot {
    OwnedCaptureBuffers data{4096};
    CapturedBlockMetadata meta;
  };
  // Acquisitions 0..count-1 of a fresh driver.
  const auto record = [&acq](bool motion, std::size_t count) {
    MockDriverConfig cfg;
    cfg.profiles_dir = locate_profiles_dir();
    cfg.base_timestamp_ns = 1'000'000ULL;
    cfg.motion = motion;
    MockDriver driver(cfg);
    REQUIRE(driver.open().has_value());
    REQUIRE(driver.apply_config(acq).has_value());
    std::vector<Shot> shots(count);
    std::stop_source stop;
    for (auto& shot : shots) {
      const CaptureBufferTarget target = shot.data.target();
      HardwareResult<CapturedBlockMetadata> res =
          ws::unexpected_error(HardwareErrorCode::DriverError);
      {
        ScopedAllocGuard no_allocs;
        res = driver.arm_and_capture_into(target, 1000, stop.get_token());
        REQUIRE(no_allocs.count() == 0U);
      }
      REQUIRE(res.has_value());
      shot.meta = *res;
    }
    return shots;
  };
  const auto peak = [](const std::vector<std::int16_t>& samples) {
    return static_cast<double>(std::ranges::max(samples));
  };

  const auto still = record(false, 2);
  const auto moving = record(true, 40);
  const auto again = record(true, 40);
  CHECK(still[0].data.analog == still[1].data.analog);
  CHECK(still[0].data.digital == still[1].data.digital);

  for (std::size_t ch = 0; ch < kAnalogChannelCount; ++ch) {
    CAPTURE(ch);
    CHECK(moving[0].data.analog[ch] != moving[1].data.analog[ch]);
    for (const auto& shot : moving) {
      // Within a few percent of the still picture, and far from the rails.
      const double ratio =
          peak(shot.data.analog[ch]) / peak(still[0].data.analog[ch]);
      CHECK(std::abs(ratio - 1.0) < 0.05);
      // The signal still crosses its middle at the trigger sample.
      const std::size_t trigger = shot.meta.trigger_index;
      CHECK(shot.data.analog[ch][trigger - 3U] <
            shot.data.analog[ch][trigger + 3U]);
    }
  }
  for (std::size_t port = 0; port < kDigitalPortCount; ++port) {
    CAPTURE(port);
    CHECK(moving[0].data.digital[port] != moving[20].data.digital[port]);
    for (const auto& shot : moving) {
      CHECK(shot.data.digital[port][shot.meta.trigger_index] ==
            still[0].data.digital[port][shot.meta.trigger_index]);
    }
  }
  for (std::size_t i = 0; i < moving.size(); ++i) {
    CHECK(moving[i].meta.trigger_index == still[0].meta.trigger_index);
    CHECK(moving[i].meta.t_start_ns == still[0].meta.t_start_ns);
    CHECK(moving[i].meta.clipped_channels_mask == 0U);
    CHECK(moving[i].data.analog == again[i].data.analog);
    CHECK(moving[i].data.digital == again[i].data.digital);
  }
}

TEST_CASE("Mock noise neither adds nor removes clipping",
          "[hardware][mock][motion]") {
  constexpr std::int16_t kMin = -32512;
  constexpr std::int16_t kMax = 32512;
  // Long enough that every noise value from -31 to 31 occurs near both rails.
  std::vector<std::int16_t> samples;
  for (std::size_t i = 0; i < 4096U; ++i) {
    samples.insert(samples.end(), {kMin, static_cast<std::int16_t>(kMin + 1),
                                   static_cast<std::int16_t>(kMax - 1), kMax});
  }
  add_mock_noise(samples, 1U, 0U, 0U, kMin, kMax);
  bool moved = false;
  for (std::size_t i = 0; i < samples.size(); i += 4U) {
    REQUIRE(samples[i] == kMin);
    REQUIRE(samples[i + 1U] > kMin);
    REQUIRE(samples[i + 2U] < kMax);
    REQUIRE(samples[i + 3U] == kMax);
    moved = moved || samples[i + 1U] != kMin + 1;
  }
  CHECK(moved);
}
