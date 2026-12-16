#include "details/systems/acquisition/logic_source.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>

namespace ws::systems::acquisition::detail {

namespace {

constexpr std::int32_t kInt16Min = std::numeric_limits<std::int16_t>::min();
constexpr std::int32_t kInt16Max = std::numeric_limits<std::int16_t>::max();
constexpr std::int32_t kBelowInt16Min = kInt16Min - 1;
constexpr std::int32_t kAboveInt16Max = kInt16Max + 1;

[[nodiscard]] AcquisitionError make_logic_error(AcquisitionErrorCode code,
                                                const char* message) {
  return ws::make_error(code, std::string(message), std::string("acquisition"));
}

[[nodiscard]] bool is_valid_interval(double sample_interval_ns) noexcept {
  return std::isfinite(sample_interval_ns) && sample_interval_ns > 0.0;
}

[[nodiscard]] bool is_valid_hysteresis(double v_low, double v_high) noexcept {
  return std::isfinite(v_low) && std::isfinite(v_high) && v_low < v_high;
}

[[nodiscard]] std::int32_t clamp_double_to_i32(double value, std::int32_t lo,
                                               std::int32_t hi) noexcept {
  if (std::isnan(value)) {
    return lo;
  }
  if (value <= static_cast<double>(lo)) {
    return lo;
  }
  if (value >= static_cast<double>(hi)) {
    return hi;
  }
  return static_cast<std::int32_t>(value);
}

void compute_positive_scale_thresholds(const ChannelScale& scale, double v_low,
                                       double v_high,
                                       std::int32_t& out_low_count,
                                       std::int32_t& out_high_count) noexcept {
  const double s = scale.volts_per_count;
  const double b = scale.offset_volts;

  // s > 0: V(raw) >= v_high <=> raw >= high_count
  std::int32_t high_c = clamp_double_to_i32(std::ceil((v_high - b) / s),
                                            kInt16Min, kAboveInt16Max);
  while (high_c > kInt16Min &&
         scale.raw_to_volts(static_cast<std::int16_t>(high_c - 1)) >= v_high) {
    --high_c;
  }
  while (high_c <= kInt16Max &&
         scale.raw_to_volts(static_cast<std::int16_t>(high_c)) < v_high) {
    ++high_c;
  }

  // s > 0: V(raw) <= v_low <=> raw <= low_count
  std::int32_t low_c = clamp_double_to_i32(std::floor((v_low - b) / s),
                                           kBelowInt16Min, kInt16Max);
  while (low_c < kInt16Max &&
         scale.raw_to_volts(static_cast<std::int16_t>(low_c + 1)) <= v_low) {
    ++low_c;
  }
  while (low_c >= kInt16Min &&
         scale.raw_to_volts(static_cast<std::int16_t>(low_c)) > v_low) {
    --low_c;
  }

  out_low_count = low_c;
  out_high_count = high_c;
}

void compute_negative_scale_thresholds(const ChannelScale& scale, double v_low,
                                       double v_high,
                                       std::int32_t& out_low_count,
                                       std::int32_t& out_high_count) noexcept {
  const double s = scale.volts_per_count;
  const double b = scale.offset_volts;

  // s < 0: V(raw) >= v_high <=> raw <= high_count
  std::int32_t high_c = clamp_double_to_i32(std::floor((v_high - b) / s),
                                            kBelowInt16Min, kInt16Max);
  while (high_c < kInt16Max &&
         scale.raw_to_volts(static_cast<std::int16_t>(high_c + 1)) >= v_high) {
    ++high_c;
  }
  while (high_c >= kInt16Min &&
         scale.raw_to_volts(static_cast<std::int16_t>(high_c)) < v_high) {
    --high_c;
  }

  // s < 0: V(raw) <= v_low <=> raw >= low_count
  std::int32_t low_c = clamp_double_to_i32(std::ceil((v_low - b) / s),
                                           kInt16Min, kAboveInt16Max);
  while (low_c > kInt16Min &&
         scale.raw_to_volts(static_cast<std::int16_t>(low_c - 1)) <= v_low) {
    --low_c;
  }
  while (low_c <= kInt16Max &&
         scale.raw_to_volts(static_cast<std::int16_t>(low_c)) > v_low) {
    ++low_c;
  }

  out_low_count = low_c;
  out_high_count = high_c;
}

}  // namespace

AcquisitionResult<LogicSource> LogicSource::from_digital_port(
    std::span<const std::int16_t> port_samples, std::uint8_t pin,
    std::int64_t t_start_ns, double sample_interval_ns) {
  if (pin >= kDigitalChannelCount) {
    return std::unexpected(make_logic_error(
        AcquisitionErrorCode::InvalidChannel, "digital pin must be in 0..15"));
  }
  if (!is_valid_interval(sample_interval_ns)) {
    return std::unexpected(
        make_logic_error(AcquisitionErrorCode::InvalidViewport,
                         "sample_interval_ns must be finite and > 0"));
  }

  LogicSource src;
  src.mode_ = Mode::DigitalPin;
  src.i16_samples_ = port_samples;
  src.pin_mask_ = static_cast<std::uint16_t>(1U << (pin % kDigitalPinsPerPort));
  src.t_start_ns_ = t_start_ns;
  src.sample_interval_ns_ = sample_interval_ns;
  if (!port_samples.empty()) {
    src.initial_level_ =
        (static_cast<std::uint16_t>(port_samples[0]) & src.pin_mask_) != 0U;
  }
  src.reset_cursor();
  src.level_cursor_index_ = 0;
  src.level_cursor_state_ = src.initial_level_;
  return src;
}

AcquisitionResult<LogicSource> LogicSource::from_digital_ports(
    std::span<const std::int16_t> port0_samples,
    std::span<const std::int16_t> port1_samples, std::uint8_t pin,
    std::int64_t t_start_ns, double sample_interval_ns) {
  if (pin >= kDigitalChannelCount) {
    return std::unexpected(make_logic_error(
        AcquisitionErrorCode::InvalidChannel, "digital pin must be in 0..15"));
  }
  const auto port_samples =
      (pin < kDigitalPinsPerPort) ? port0_samples : port1_samples;
  return from_digital_port(port_samples, pin, t_start_ns, sample_interval_ns);
}

AcquisitionResult<LogicSource> LogicSource::from_analog_raw(
    std::span<const std::int16_t> analog_samples, const ChannelScale& scale,
    double v_low, double v_high, std::int64_t t_start_ns,
    double sample_interval_ns) {
  if (scale.channel >= kAnalogChannelCount) {
    return std::unexpected(
        make_logic_error(AcquisitionErrorCode::InvalidChannel,
                         "analog channel must be in 0..3"));
  }
  if (!std::isfinite(scale.volts_per_count) || scale.volts_per_count == 0.0 ||
      !std::isfinite(scale.offset_volts)) {
    return std::unexpected(
        make_logic_error(AcquisitionErrorCode::InvalidChannel,
                         "ChannelScale must have finite non-zero gain"));
  }
  if (!is_valid_hysteresis(v_low, v_high)) {
    return std::unexpected(
        make_logic_error(AcquisitionErrorCode::InvalidViewport,
                         "Schmitt thresholds require finite v_low < v_high"));
  }
  if (!is_valid_interval(sample_interval_ns)) {
    return std::unexpected(
        make_logic_error(AcquisitionErrorCode::InvalidViewport,
                         "sample_interval_ns must be finite and > 0"));
  }

  LogicSource src;
  src.mode_ = Mode::AnalogInt16Schmitt;
  src.i16_samples_ = analog_samples;
  src.t_start_ns_ = t_start_ns;
  src.sample_interval_ns_ = sample_interval_ns;
  src.inverted_scale_ = (scale.volts_per_count < 0.0);
  if (!src.inverted_scale_) {
    compute_positive_scale_thresholds(scale, v_low, v_high, src.low_count_,
                                      src.high_count_);
  } else {
    compute_negative_scale_thresholds(scale, v_low, v_high, src.low_count_,
                                      src.high_count_);
  }

  if (!analog_samples.empty()) {
    const double v_mid = 0.5 * (v_low + v_high);
    src.initial_level_ = scale.raw_to_volts(analog_samples[0]) >= v_mid;
  }
  src.reset_cursor();
  src.level_cursor_index_ = 0;
  src.level_cursor_state_ = src.initial_level_;
  return src;
}

AcquisitionResult<LogicSource> LogicSource::from_analog_float(
    std::span<const float> analog_samples, double v_low, double v_high,
    std::int64_t t_start_ns, double sample_interval_ns) {
  if (!is_valid_hysteresis(v_low, v_high)) {
    return std::unexpected(
        make_logic_error(AcquisitionErrorCode::InvalidViewport,
                         "Schmitt thresholds require finite v_low < v_high"));
  }
  if (!is_valid_interval(sample_interval_ns)) {
    return std::unexpected(
        make_logic_error(AcquisitionErrorCode::InvalidViewport,
                         "sample_interval_ns must be finite and > 0"));
  }

  LogicSource src;
  src.mode_ = Mode::AnalogFloatSchmitt;
  src.float_samples_ = analog_samples;
  src.v_low_f_ = static_cast<float>(v_low);
  src.v_high_f_ = static_cast<float>(v_high);
  if (src.v_low_f_ == src.v_high_f_ && std::isfinite(src.v_high_f_)) {
    src.v_high_f_ =
        std::nextafter(src.v_low_f_, std::numeric_limits<float>::infinity());
  }
  src.t_start_ns_ = t_start_ns;
  src.sample_interval_ns_ = sample_interval_ns;

  if (!analog_samples.empty()) {
    const auto v_mid = static_cast<float>(0.5 * (v_low + v_high));
    src.initial_level_ = analog_samples[0] >= v_mid;
  }
  src.reset_cursor();
  src.level_cursor_index_ = 0;
  src.level_cursor_state_ = src.initial_level_;
  return src;
}

AcquisitionResult<LogicSource> LogicSource::from_capture_view(
    const CaptureViewRef& view, const LogicSourceSpec& spec) {
  if (!view.valid()) {
    return std::unexpected(make_logic_error(
        AcquisitionErrorCode::CaptureNotFound, "capture view is empty"));
  }
  const auto& meta = view.metadata();

  if (spec.kind == LogicSourceKind::DigitalPin) {
    if (spec.digital_pin >= kDigitalChannelCount) {
      return std::unexpected(
          make_logic_error(AcquisitionErrorCode::InvalidChannel,
                           "digital pin must be in 0..15"));
    }
    const auto port =
        static_cast<std::uint8_t>(spec.digital_pin / kDigitalPinsPerPort);
    if (!meta.has_digital_port(port)) {
      return std::unexpected(
          make_logic_error(AcquisitionErrorCode::InvalidChannel,
                           "requested digital port is not enabled in capture"));
    }
    return from_digital_port(view.digital_span(port), spec.digital_pin,
                             meta.t_start_ns, meta.sample_interval_ns);
  }

  if (spec.analog_channel >= kAnalogChannelCount) {
    return std::unexpected(make_logic_error(
        AcquisitionErrorCode::InvalidChannel, "analog channel must be 0..3"));
  }
  const ChannelScale* scale = meta.find_analog_scale(spec.analog_channel);
  if (scale == nullptr) {
    return std::unexpected(
        make_logic_error(AcquisitionErrorCode::InvalidChannel,
                         "requested analog channel is not enabled in capture"));
  }
  return from_analog_raw(view.analog_span(spec.analog_channel), *scale,
                         spec.v_low, spec.v_high, meta.t_start_ns,
                         meta.sample_interval_ns);
}

bool LogicSource::level_at(std::size_t index) const noexcept {
  const std::size_t count = sample_count();
  if (index >= count) {
    return false;
  }
  if (mode_ == Mode::DigitalPin) {
    return (static_cast<std::uint16_t>(i16_samples_[index]) & pin_mask_) != 0U;
  }
  if (index == 0U) {
    return initial_level_;
  }
  if (index < level_cursor_index_) {
    level_cursor_index_ = 0U;
    level_cursor_state_ = initial_level_;
  }
  if (mode_ == Mode::AnalogInt16Schmitt) {
    for (std::size_t i = level_cursor_index_ + 1U; i <= index; ++i) {
      level_cursor_state_ =
          step_analog_raw(level_cursor_state_, i16_samples_[i]);
    }
  } else {
    for (std::size_t i = level_cursor_index_ + 1U; i <= index; ++i) {
      level_cursor_state_ =
          step_analog_float(level_cursor_state_, float_samples_[i]);
    }
  }
  level_cursor_index_ = index;
  return level_cursor_state_;
}

void LogicSource::reset_cursor() noexcept {
  edge_cursor_index_ = 1U;
  edge_cursor_state_ = initial_level_;
}

bool LogicSource::next_edge(LogicEdge& out) noexcept {
  if (edge_cursor_index_ >= sample_count()) {
    return false;
  }
  switch (mode_) {
    case Mode::DigitalPin:
      return next_digital_edge(out);
    case Mode::AnalogInt16Schmitt:
      return next_analog_raw_edge(out);
    case Mode::AnalogFloatSchmitt:
      return next_analog_float_edge(out);
  }
  return false;
}

bool LogicSource::next_digital_edge(LogicEdge& out) noexcept {
  const std::size_t count = i16_samples_.size();
  const std::uint16_t mask = pin_mask_;
  const std::int16_t* data = i16_samples_.data();
  for (std::size_t i = edge_cursor_index_; i < count; ++i) {
    const bool level = (static_cast<std::uint16_t>(data[i]) & mask) != 0U;
    if (level != edge_cursor_state_) {
      edge_cursor_state_ = level;
      edge_cursor_index_ = i + 1U;
      out = LogicEdge{
          .sample_index = i,
          .timestamp_ns = timestamp_at(i),
          .rising = level,
      };
      return true;
    }
  }
  edge_cursor_index_ = count;
  return false;
}

bool LogicSource::next_analog_raw_edge(LogicEdge& out) noexcept {
  const std::size_t count = i16_samples_.size();
  const std::int16_t* data = i16_samples_.data();
  for (std::size_t i = edge_cursor_index_; i < count; ++i) {
    const bool next_state = step_analog_raw(edge_cursor_state_, data[i]);
    if (next_state != edge_cursor_state_) {
      edge_cursor_state_ = next_state;
      edge_cursor_index_ = i + 1U;
      out = LogicEdge{
          .sample_index = i,
          .timestamp_ns = timestamp_at(i),
          .rising = next_state,
      };
      return true;
    }
  }
  edge_cursor_index_ = count;
  return false;
}

bool LogicSource::next_analog_float_edge(LogicEdge& out) noexcept {
  const std::size_t count = float_samples_.size();
  const float* data = float_samples_.data();
  for (std::size_t i = edge_cursor_index_; i < count; ++i) {
    const bool next_state = step_analog_float(edge_cursor_state_, data[i]);
    if (next_state != edge_cursor_state_) {
      edge_cursor_state_ = next_state;
      edge_cursor_index_ = i + 1U;
      out = LogicEdge{
          .sample_index = i,
          .timestamp_ns = timestamp_at(i),
          .rising = next_state,
      };
      return true;
    }
  }
  edge_cursor_index_ = count;
  return false;
}

}  // namespace ws::systems::acquisition::detail
