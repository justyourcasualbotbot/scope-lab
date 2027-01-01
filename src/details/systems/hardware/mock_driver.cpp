#include "details/systems/hardware/mock_driver.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "details/systems/hardware/device_profile.h"
#include "details/systems/hardware/mock_capabilities.h"

namespace ws::systems::hardware::detail {
namespace {

constexpr std::string_view kMockSource = "hardware.mock_driver";
// How often a waiting trigger looks at the changing signal again.
constexpr std::chrono::milliseconds kMotionTick{10};

[[nodiscard]] HardwareError make_mock_error(HardwareErrorCode code,
                                            std::string message) {
  return ws::make_error(code, std::move(message), std::string(kMockSource));
}

[[nodiscard]] bool iequals_ascii(std::string_view a,
                                 std::string_view b) noexcept {
  if (a.size() != b.size()) {
    return false;
  }
  for (std::size_t i = 0; i < a.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(a[i])) !=
        std::tolower(static_cast<unsigned char>(b[i]))) {
      return false;
    }
  }
  return true;
}

[[nodiscard]] std::uint64_t current_wall_time_ns() noexcept {
  const auto now = std::chrono::system_clock::now().time_since_epoch();
  const auto ns =
      std::chrono::duration_cast<std::chrono::nanoseconds>(now).count();
  return ns > 0 ? static_cast<std::uint64_t>(ns) : 0ULL;
}

}  // namespace

MockDriver::MockDriver() : MockDriver(MockDriverConfig{}) {}

MockDriver::MockDriver(MockDriverConfig config)
    : config_(std::move(config)),
      capabilities_(build_live_capabilities(config_.variant)),
      active_config_(default_acquisition_config()) {
  rebuild_capture_plan(active_config_);
}

DeviceCapabilities MockDriver::build_live_capabilities(
    std::string_view variant) {
  return iequals_ascii(variant, "5444DMSO")
             ? make_ps5444d_live_capabilities()
             : make_unknown_mock_capabilities(variant);
}

HardwareResult<void> MockDriver::open() {
  if (inject_open_busy_.load(std::memory_order_acquire)) {
    return std::unexpected(make_mock_error(
        HardwareErrorCode::DeviceBusy,
        "Mock oscilloscope handle is currently claimed by another process"));
  }
  if (inject_disconnect_.load(std::memory_order_acquire)) {
    return std::unexpected(make_mock_error(
        HardwareErrorCode::DeviceNotFound,
        "No matching mock oscilloscope detected (disconnect fault active)"));
  }

  profile_load_error_.reset();
  const DeviceCapabilities live = build_live_capabilities(config_.variant);
  if (!config_.profiles_dir.empty()) {
    auto found =
        find_device_profile_for_variant(config_.profiles_dir, config_.variant);
    if (found.has_value()) {
      capabilities_ = intersect_capabilities(live, *found);
    } else {
      profile_load_error_ = found.error();
      capabilities_ = intersect_capabilities(live, std::nullopt);
    }
  } else {
    capabilities_ = intersect_capabilities(live, std::nullopt);
  }

  active_config_ = default_acquisition_config();
  rebuild_capture_plan(active_config_);
  open_.store(true, std::memory_order_release);
  return {};
}

HardwareResult<void> MockDriver::close() {
  open_.store(false, std::memory_order_release);
  abort_capture();
  return {};
}

bool MockDriver::is_open() const noexcept {
  return open_.load(std::memory_order_acquire);
}

HardwareResult<DeviceCapabilities> MockDriver::query_capabilities() const {
  if (!is_open()) {
    return std::unexpected(make_mock_error(HardwareErrorCode::DeviceNotFound,
                                           "Mock oscilloscope is not open"));
  }
  if (inject_disconnect_.load(std::memory_order_acquire)) {
    return std::unexpected(
        make_mock_error(HardwareErrorCode::DeviceNotFound,
                        "Mock oscilloscope disconnected during query"));
  }
  return capabilities_;
}

HardwareResult<AcquisitionConfig> MockDriver::validate_config(
    const AcquisitionConfig& config) const {
  if (!is_open()) {
    return std::unexpected(make_mock_error(HardwareErrorCode::DeviceNotFound,
                                           "Mock oscilloscope is not open"));
  }
  if (inject_disconnect_.load(std::memory_order_acquire)) {
    return std::unexpected(
        make_mock_error(HardwareErrorCode::DeviceNotFound,
                        "Mock oscilloscope disconnected during validation"));
  }
  return validate_config_against_capabilities(config, capabilities_);
}

HardwareResult<AcquisitionConfig> MockDriver::apply_config(
    const AcquisitionConfig& config) {
  auto validated = validate_config(config);
  if (!validated.has_value()) {
    return std::unexpected(validated.error());
  }
  active_config_ = *validated;
  rebuild_capture_plan(active_config_);
  return active_config_;
}

void MockDriver::rebuild_capture_plan(const AcquisitionConfig& config) {
  PreparedCapturePlan plan;
  plan.sample_rate_hz = config.sample_rate_hz;
  plan.sample_interval_ns = 1.0e9 / config.sample_rate_hz;
  plan.num_samples = config.num_samples;

  const auto raw_trigger = static_cast<std::int64_t>(std::llround(
      static_cast<double>(config.num_samples) * config.pre_trigger_ratio));
  const auto max_idx = config.num_samples > 0
                           ? static_cast<std::int64_t>(config.num_samples - 1)
                           : 0;
  plan.trigger_index = static_cast<std::uint64_t>(
      std::clamp<std::int64_t>(raw_trigger, 0, max_idx));
  plan.t_start_ns = -static_cast<std::int64_t>(std::llround(
      static_cast<double>(plan.trigger_index) * plan.sample_interval_ns));
  plan.t_end_ns = static_cast<std::int64_t>(std::llround(
      static_cast<double>(plan.num_samples - 1 - plan.trigger_index) *
      plan.sample_interval_ns));
  plan.resolution_bits = config.resolution_bits;
  plan.trigger = config.trigger;

  if (const auto* mode =
          capabilities_.find_resolution_mode(config.resolution_bits);
      mode != nullptr) {
    plan.adc_count_min = mode->adc_count_min;
    plan.adc_count_max = mode->adc_count_max;
  }

  std::array<const ChannelConfig*, kAnalogChannelCount> ordered_analog{};
  for (const auto& ch : config.channels) {
    const std::size_t idx = analog_channel_index(ch.channel);
    if (idx < kAnalogChannelCount && ch.enabled) {
      ordered_analog[idx] = &ch;
    }
  }
  for (std::size_t idx = 0; idx < kAnalogChannelCount; ++idx) {
    if (ordered_analog[idx] == nullptr) {
      continue;
    }
    const auto& ch = *ordered_analog[idx];
    const auto atten = static_cast<double>(to_factor(ch.probe_attenuation));
    const double full_scale_v =
        (static_cast<double>(ch.range_mv) * 1.0e-3) * atten;
    const double vpc = full_scale_v / static_cast<double>(plan.adc_count_max);

    plan.analog_enabled[idx] = true;
    plan.analog_scales[plan.analog_scale_count] = HardwareChannelScale{
        .channel = ch.channel,
        .volts_per_count = vpc,
        .offset_volts = ch.offset_v * atten,
        .range_mv = ch.range_mv,
        .probe_attenuation = ch.probe_attenuation,
        .coupling = ch.coupling,
        .clip_low = plan.adc_count_min,
        .clip_high = plan.adc_count_max,
    };
    ++plan.analog_scale_count;
  }

  std::array<bool, kDigitalPortCount> ordered_digital{};
  for (const auto& dp : config.digital_ports) {
    const std::size_t idx = digital_port_index(dp.port);
    if (idx < kDigitalPortCount && dp.enabled) {
      ordered_digital[idx] = true;
    }
  }
  for (std::size_t idx = 0; idx < kDigitalPortCount; ++idx) {
    if (!ordered_digital[idx]) {
      continue;
    }
    plan.digital_enabled[idx] = true;
    plan.enabled_digital_ports[plan.enabled_digital_port_count] =
        (idx == 0) ? DigitalPortId::Port0 : DigitalPortId::Port1;
    ++plan.enabled_digital_port_count;
  }

  capture_plan_ = plan;
}

HardwareResult<void> MockDriver::wait_until(
    std::chrono::steady_clock::time_point deadline,
    const std::stop_token& stop_token, std::uint64_t start_abort_epoch) {
  std::unique_lock lock(wait_mutex_);
  const bool interrupted = wait_cv_.wait_until(lock, deadline, [&]() {
    return stop_token.stop_requested() ||
           abort_epoch_.load(std::memory_order_acquire) != start_abort_epoch ||
           inject_disconnect_.load(std::memory_order_acquire);
  });

  if (inject_disconnect_.load(std::memory_order_acquire)) {
    return std::unexpected(
        make_mock_error(HardwareErrorCode::DeviceNotFound,
                        "Mock oscilloscope disconnected during capture"));
  }
  if (interrupted) {
    return std::unexpected(
        make_mock_error(HardwareErrorCode::CaptureAborted,
                        "Mock capture aborted before completion"));
  }
  return {};
}

MockChannelSignal MockDriver::signal_for(
    std::size_t channel, const MockMotion& motion) const noexcept {
  MockChannelSignal signal = config_.channel_signals[channel];
  signal.amplitude_ratio *= motion.gain[channel];
  signal.duty_cycle += motion.duty_shift[channel];
  return signal;
}

std::optional<MockTriggerShift> MockDriver::find_trigger(
    const MockMotion& motion) const noexcept {
  const PreparedCapturePlan& plan = capture_plan_;
  MockTriggerInput input{
      .scales = {plan.analog_scales.data(), plan.analog_scale_count},
      .clip_injected_mask = inject_clip_mask_.load(std::memory_order_acquire),
      .adc_count_min = plan.adc_count_min,
      .adc_count_max = plan.adc_count_max,
      .trigger_index = plan.trigger_index,
      .seed = config_.seed,
  };
  for (std::size_t i = 0; i < kAnalogChannelCount; ++i) {
    input.signals[i] = signal_for(i, motion);
  }
  return mock_find_trigger(plan.trigger, input);
}

MockDriver::Acquisition MockDriver::next_acquisition() noexcept {
  Acquisition out;
  out.sequence = capture_sequence_.fetch_add(1ULL, std::memory_order_relaxed);
  if (config_.motion) {
    out.motion = mock_motion_at(config_.seed, out.sequence);
  }
  return out;
}

HardwareResult<MockDriver::Acquisition> MockDriver::wait_for_trigger(
    std::uint32_t timeout_ms, const std::stop_token& stop_token,
    std::uint64_t start_abort_epoch) {
  using std::chrono::milliseconds;
  using std::chrono::steady_clock;

  std::stop_callback stop_cb(stop_token, [this]() {
    {
      std::scoped_lock lock(wait_mutex_);
    }
    wait_cv_.notify_all();
  });
  const auto timed_out = []() {
    return std::unexpected(
        make_mock_error(HardwareErrorCode::CaptureTimeout,
                        "Mock capture timed out waiting for trigger"));
  };

  const auto start = steady_clock::now();
  const auto timeout_at = start + milliseconds(timeout_ms);
  const bool force_timeout = inject_timeout_.load(std::memory_order_acquire);
  const std::uint32_t delay_ms =
      simulated_delay_ms_.load(std::memory_order_acquire);
  const auto armed_at =
      force_timeout ? timeout_at
                    : std::min(start + milliseconds(delay_ms), timeout_at);
  if (const auto waited = wait_until(armed_at, stop_token, start_abort_epoch);
      !waited.has_value()) {
    return std::unexpected(waited.error());
  }
  if (force_timeout || (delay_ms > 0 && delay_ms >= timeout_ms)) {
    return timed_out();
  }

  const PreparedCapturePlan& plan = capture_plan_;
  const auto untriggered = [this](Acquisition acquisition) {
    if (config_.motion) {
      acquisition.shift = mock_free_run(config_.seed, acquisition.sequence);
    }
    return acquisition;
  };
  if (plan.trigger.mode == TriggerMode::None) {
    return untriggered(next_acquisition());
  }
  auto auto_at = steady_clock::time_point::max();
  if (plan.trigger.mode == TriggerMode::Auto &&
      plan.trigger.auto_trigger_ms > 0) {
    auto_at = armed_at + milliseconds(plan.trigger.auto_trigger_ms);
  }

  for (;;) {
    Acquisition acquisition = next_acquisition();
    if (const auto found = find_trigger(acquisition.motion);
        found.has_value()) {
      acquisition.shift = *found;
      acquisition.triggered = true;
      return acquisition;
    }
    const auto now = steady_clock::now();
    if (auto_at < timeout_at && now >= auto_at) {
      return untriggered(acquisition);
    }
    if (now >= timeout_at) {
      return timed_out();
    }
    auto wake_at = std::min(timeout_at, auto_at);
    if (config_.motion) {
      // The signal changes while we wait, so it may reach the level later.
      wake_at = std::min(wake_at, now + kMotionTick);
    }
    if (const auto waited = wait_until(wake_at, stop_token, start_abort_epoch);
        !waited.has_value()) {
      return std::unexpected(waited.error());
    }
  }
}

HardwareResult<void> MockDriver::validate_capture_buffers(
    const CaptureBufferTarget& target) const {
  const PreparedCapturePlan& plan = capture_plan_;
  for (std::size_t idx = 0; idx < kAnalogChannelCount; ++idx) {
    if (plan.analog_enabled[idx] &&
        target.analog[idx].size() < plan.num_samples) {
      return std::unexpected(make_mock_error(
          HardwareErrorCode::ConfigInvalid,
          "Caller-provided analog capture buffer is smaller than num_samples"));
    }
  }
  for (std::size_t idx = 0; idx < kDigitalPortCount; ++idx) {
    if (plan.digital_enabled[idx] &&
        target.digital[idx].size() < plan.num_samples) {
      return std::unexpected(make_mock_error(
          HardwareErrorCode::ConfigInvalid,
          "Caller-provided digital capture buffer is smaller than "
          "num_samples"));
    }
  }
  return {};
}

std::uint8_t MockDriver::fill_analog_buffers(
    const CaptureBufferTarget& target, const MockMotion& motion,
    std::uint64_t sequence, double time_shift_s) const noexcept {
  const PreparedCapturePlan& plan = capture_plan_;
  const std::uint8_t clip_mask =
      inject_clip_mask_.load(std::memory_order_acquire);
  std::uint8_t clipped_mask = 0;

  const double inv_rate = 1.0 / plan.sample_rate_hz;
  const auto trig_idx_d = static_cast<double>(plan.trigger_index);
  const auto adc_max_d = static_cast<double>(plan.adc_count_max);

  for (std::size_t idx = 0; idx < kAnalogChannelCount; ++idx) {
    if (!plan.analog_enabled[idx]) {
      continue;
    }
    const bool clip_injected = (clip_mask & (1U << idx)) != 0U;
    const MockChannelSignal signal = signal_for(idx, motion);
    const auto out = target.analog[idx];
    bool channel_clipped = false;

    for (std::uint64_t i = 0; i < plan.num_samples; ++i) {
      const double t_sec =
          ((static_cast<double>(i) - trig_idx_d) * inv_rate) + time_shift_s;
      const double norm = mock_signal_at(signal, t_sec, clip_injected);
      const auto raw_i64 = std::llround(norm * adc_max_d);
      const auto clamped = static_cast<std::int16_t>(std::clamp<std::int64_t>(
          raw_i64, plan.adc_count_min, plan.adc_count_max));
      if (clamped <= plan.adc_count_min || clamped >= plan.adc_count_max) {
        channel_clipped = true;
      }
      out[static_cast<std::size_t>(i)] = clamped;
    }
    if (config_.motion) {
      add_mock_noise(out.first(static_cast<std::size_t>(plan.num_samples)),
                     config_.seed, sequence, idx, plan.adc_count_min,
                     plan.adc_count_max);
    }
    if (channel_clipped) {
      clipped_mask = static_cast<std::uint8_t>(clipped_mask | (1U << idx));
    }
  }
  return clipped_mask;
}

void MockDriver::fill_digital_buffers(
    const CaptureBufferTarget& target,
    std::uint64_t sample_shift) const noexcept {
  const PreparedCapturePlan& plan = capture_plan_;
  for (std::size_t port_idx = 0; port_idx < kDigitalPortCount; ++port_idx) {
    if (!plan.digital_enabled[port_idx]) {
      continue;
    }
    const auto out = target.digital[port_idx];
    for (std::uint64_t i = 0; i < plan.num_samples; ++i) {
      out[static_cast<std::size_t>(i)] =
          mock_digital_sample(port_idx, i + sample_shift, config_.seed);
    }
  }
}

HardwareResult<CapturedBlockMetadata> MockDriver::arm_and_capture_into(
    const CaptureBufferTarget& target, std::uint32_t timeout_ms,
    std::stop_token stop_token) {
  if (!is_open()) {
    return std::unexpected(make_mock_error(HardwareErrorCode::DeviceNotFound,
                                           "Mock oscilloscope is not open"));
  }
  if (inject_disconnect_.load(std::memory_order_acquire)) {
    return std::unexpected(
        make_mock_error(HardwareErrorCode::DeviceNotFound,
                        "Mock oscilloscope disconnected before capture"));
  }
  if (const auto buf_res = validate_capture_buffers(target);
      !buf_res.has_value()) {
    return std::unexpected(buf_res.error());
  }

  const std::uint64_t start_abort_epoch =
      abort_epoch_.load(std::memory_order_acquire);
  const auto acquired =
      wait_for_trigger(timeout_ms, stop_token, start_abort_epoch);
  if (!acquired.has_value()) {
    return std::unexpected(acquired.error());
  }

  if (inject_disconnect_.load(std::memory_order_acquire)) {
    return std::unexpected(
        make_mock_error(HardwareErrorCode::DeviceNotFound,
                        "Mock oscilloscope disconnected during capture"));
  }

  const std::uint64_t seq = acquired->sequence;
  const std::uint8_t clipped_mask = fill_analog_buffers(
      target, acquired->motion, seq, acquired->shift.time_s);
  fill_digital_buffers(target, acquired->shift.digital_samples);

  const PreparedCapturePlan& plan = capture_plan_;
  const std::uint64_t captured_at_ns =
      (config_.base_timestamp_ns > 0ULL)
          ? (config_.base_timestamp_ns + (seq * 1'000'000ULL))
          : current_wall_time_ns();

  CapturedBlockMetadata metadata;
  metadata.captured_at_ns = captured_at_ns;
  metadata.sample_rate_hz = plan.sample_rate_hz;
  metadata.sample_interval_ns = plan.sample_interval_ns;
  metadata.num_samples = plan.num_samples;
  metadata.trigger_index = plan.trigger_index;
  metadata.t_start_ns = plan.t_start_ns;
  metadata.t_end_ns = plan.t_end_ns;
  metadata.resolution_bits = plan.resolution_bits;
  metadata.trigger_fired = acquired->triggered;
  metadata.analog_scales = plan.analog_scales;
  metadata.analog_scale_count = plan.analog_scale_count;
  metadata.enabled_digital_ports = plan.enabled_digital_ports;
  metadata.enabled_digital_port_count = plan.enabled_digital_port_count;
  metadata.clipped_channels_mask = clipped_mask;
  return metadata;
}

void MockDriver::abort_capture() noexcept {
  {
    std::scoped_lock lock(wait_mutex_);
    abort_epoch_.fetch_add(1ULL, std::memory_order_release);
  }
  wait_cv_.notify_all();
}

void MockDriver::set_inject_timeout(bool enabled) noexcept {
  inject_timeout_.store(enabled, std::memory_order_release);
}

bool MockDriver::inject_timeout() const noexcept {
  return inject_timeout_.load(std::memory_order_acquire);
}

void MockDriver::set_simulated_delay_ms(std::uint32_t delay_ms) noexcept {
  simulated_delay_ms_.store(delay_ms, std::memory_order_release);
}

std::uint32_t MockDriver::simulated_delay_ms() const noexcept {
  return simulated_delay_ms_.load(std::memory_order_acquire);
}

void MockDriver::set_inject_clip_mask(std::uint8_t channel_mask) noexcept {
  inject_clip_mask_.store(channel_mask, std::memory_order_release);
}

std::uint8_t MockDriver::inject_clip_mask() const noexcept {
  return inject_clip_mask_.load(std::memory_order_acquire);
}

void MockDriver::set_inject_disconnect(bool enabled) noexcept {
  {
    std::scoped_lock lock(wait_mutex_);
    inject_disconnect_.store(enabled, std::memory_order_release);
  }
  if (enabled) {
    wait_cv_.notify_all();
  }
}

bool MockDriver::inject_disconnect() const noexcept {
  return inject_disconnect_.load(std::memory_order_acquire);
}

void MockDriver::set_inject_open_busy(bool enabled) noexcept {
  inject_open_busy_.store(enabled, std::memory_order_release);
}

bool MockDriver::inject_open_busy() const noexcept {
  return inject_open_busy_.load(std::memory_order_acquire);
}

void MockDriver::clear_faults() noexcept {
  inject_timeout_.store(false, std::memory_order_release);
  simulated_delay_ms_.store(0, std::memory_order_release);
  inject_clip_mask_.store(0, std::memory_order_release);
  inject_disconnect_.store(false, std::memory_order_release);
  inject_open_busy_.store(false, std::memory_order_release);
}

const std::optional<HardwareError>& MockDriver::profile_load_error()
    const noexcept {
  return profile_load_error_;
}

}  // namespace ws::systems::hardware::detail
