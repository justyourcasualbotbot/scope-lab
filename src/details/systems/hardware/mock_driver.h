#ifndef SCOPE_LAB_DETAILS_SYSTEMS_HARDWARE_MOCK_DRIVER_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_HARDWARE_MOCK_DRIVER_H_

#include <systems/hardware/hardware_types.h>

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>

#include "details/systems/hardware/ioscilloscope.h"
#include "details/systems/hardware/mock_motion.h"
#include "details/systems/hardware/mock_trigger.h"

namespace ws::systems::hardware::detail {

struct MockDriverConfig {
  std::string variant{"5444DMSO"};
  std::filesystem::path profiles_dir;
  std::uint64_t seed = 0x5444'D001ULL;
  // 0 uses the system clock; tests may set a fixed base (ns) for determinism.
  std::uint64_t base_timestamp_ns = 0ULL;
  // Changes a little from one acquisition to the next (see mock_motion.h).
  // Off, every acquisition is identical.
  bool motion = false;
  std::array<MockChannelSignal, kAnalogChannelCount> channel_signals{
      MockChannelSignal{
          .kind = MockSignalKind::Sine,
          .frequency_hz = 10'000.0,
          .amplitude_ratio = 0.6,
          .duty_cycle = 0.5,
          .dc_offset_ratio = 0.0,
          .phase_rad = 0.0,
      },
      MockChannelSignal{
          .kind = MockSignalKind::Square,
          .frequency_hz = 5'000.0,
          .amplitude_ratio = 0.5,
          .duty_cycle = 0.5,
          .dc_offset_ratio = 0.0,
          .phase_rad = 0.0,
      },
      MockChannelSignal{
          .kind = MockSignalKind::Pwm,
          .frequency_hz = 20'000.0,
          .amplitude_ratio = 0.5,
          .duty_cycle = 0.25,
          .dc_offset_ratio = 0.0,
          .phase_rad = 0.0,
      },
      MockChannelSignal{
          .kind = MockSignalKind::Sine,
          .frequency_hz = 2'500.0,
          .amplitude_ratio = 0.4,
          .duty_cycle = 0.5,
          .dc_offset_ratio = 0.0,
          .phase_rad = 0.0,
      },
  };
};

// Deterministic offline mixed-signal oscilloscope driver implementing
// IOscilloscope with thread-safe fault injection and zero-allocation capture.
class MockDriver final : public IOscilloscope {
 public:
  MockDriver();
  explicit MockDriver(MockDriverConfig config);
  ~MockDriver() override = default;

  MockDriver(const MockDriver&) = delete;
  MockDriver& operator=(const MockDriver&) = delete;
  MockDriver(MockDriver&&) = delete;
  MockDriver& operator=(MockDriver&&) = delete;

  // Builds the synthetic "live SDK" DeviceCapabilities reported by MockDriver
  // prior to static DeviceProfile intersection.
  [[nodiscard]] static DeviceCapabilities build_live_capabilities(
      std::string_view variant);

  // IOscilloscope implementation
  HardwareResult<void> open() override;
  HardwareResult<void> close() override;
  [[nodiscard]] bool is_open() const noexcept override;

  [[nodiscard]] HardwareResult<DeviceCapabilities> query_capabilities()
      const override;
  [[nodiscard]] HardwareResult<AcquisitionConfig> validate_config(
      const AcquisitionConfig& config) const override;
  HardwareResult<AcquisitionConfig> apply_config(
      const AcquisitionConfig& config) override;

  HardwareResult<CapturedBlockMetadata> arm_and_capture_into(
      const CaptureBufferTarget& target, std::uint32_t timeout_ms,
      std::stop_token stop_token) override;

  void abort_capture() noexcept override;

  // Thread-safe fault-injection controls (for unit, watchdog, and HIL tests).
  void set_inject_timeout(bool enabled) noexcept;
  [[nodiscard]] bool inject_timeout() const noexcept;

  void set_simulated_delay_ms(std::uint32_t delay_ms) noexcept;
  [[nodiscard]] std::uint32_t simulated_delay_ms() const noexcept;

  void set_inject_clip_mask(std::uint8_t channel_mask) noexcept;
  [[nodiscard]] std::uint8_t inject_clip_mask() const noexcept;

  void set_inject_disconnect(bool enabled) noexcept;
  [[nodiscard]] bool inject_disconnect() const noexcept;

  void set_inject_open_busy(bool enabled) noexcept;
  [[nodiscard]] bool inject_open_busy() const noexcept;

  void clear_faults() noexcept;

  // Returns any non-fatal ProfileLoadFailed diagnostic recorded during open()
  // when falling back to conservative live capabilities
  // (profile_matched=false).
  [[nodiscard]] const std::optional<HardwareError>& profile_load_error()
      const noexcept;

 private:
  struct PreparedCapturePlan {
    double sample_rate_hz = 10'000'000.0;
    double sample_interval_ns = 100.0;
    std::uint64_t num_samples = 4096;
    std::uint64_t trigger_index = 1024;
    std::int64_t t_start_ns = -102'400;
    std::int64_t t_end_ns = 307'100;
    FlexResBits resolution_bits = FlexResBits::Bits12;
    TriggerConfig trigger{};
    std::int16_t adc_count_min = -32512;
    std::int16_t adc_count_max = 32512;
    std::array<bool, kAnalogChannelCount> analog_enabled{};
    std::array<HardwareChannelScale, kAnalogChannelCount> analog_scales{};
    std::uint8_t analog_scale_count = 0;
    std::array<bool, kDigitalPortCount> digital_enabled{};
    std::array<DigitalPortId, kDigitalPortCount> enabled_digital_ports{};
    std::uint8_t enabled_digital_port_count = 0;
  };

  void rebuild_capture_plan(const AcquisitionConfig& config);
  [[nodiscard]] HardwareResult<void> validate_capture_buffers(
      const CaptureBufferTarget& target) const;
  [[nodiscard]] std::uint8_t fill_analog_buffers(
      const CaptureBufferTarget& target, const MockMotion& motion,
      std::uint64_t sequence, double time_shift_s) const noexcept;
  void fill_digital_buffers(const CaptureBufferTarget& target,
                            std::uint64_t sample_shift) const noexcept;
  // One acquisition of the signals, and where it starts on them.
  struct Acquisition {
    std::uint64_t sequence = 0;
    MockMotion motion;
    MockTriggerShift shift;
    bool triggered = false;
  };
  [[nodiscard]] MockChannelSignal signal_for(
      std::size_t channel, const MockMotion& motion) const noexcept;
  [[nodiscard]] std::optional<MockTriggerShift> find_trigger(
      const MockMotion& motion) const noexcept;
  [[nodiscard]] Acquisition next_acquisition() noexcept;
  // Waits out the simulated delay, then for a trigger as the trigger mode
  // says. Ends at once on abort, stop and disconnect.
  [[nodiscard]] HardwareResult<Acquisition> wait_for_trigger(
      std::uint32_t timeout_ms, const std::stop_token& stop_token,
      std::uint64_t start_abort_epoch);
  [[nodiscard]] HardwareResult<void> wait_until(
      std::chrono::steady_clock::time_point deadline,
      const std::stop_token& stop_token, std::uint64_t start_abort_epoch);

  MockDriverConfig config_;
  std::atomic<bool> open_{false};
  std::atomic<bool> inject_timeout_{false};
  std::atomic<std::uint32_t> simulated_delay_ms_{0};
  std::atomic<std::uint8_t> inject_clip_mask_{0};
  std::atomic<bool> inject_disconnect_{false};
  std::atomic<bool> inject_open_busy_{false};

  mutable std::mutex wait_mutex_;
  std::condition_variable wait_cv_;
  std::atomic<std::uint64_t> abort_epoch_{0};
  std::atomic<std::uint64_t> capture_sequence_{0};

  DeviceCapabilities capabilities_;
  AcquisitionConfig active_config_;
  PreparedCapturePlan capture_plan_;
  std::optional<HardwareError> profile_load_error_;
};

}  // namespace ws::systems::hardware::detail

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_HARDWARE_MOCK_DRIVER_H_
