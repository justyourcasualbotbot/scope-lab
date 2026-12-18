#include <systems/analysis/plugin_interfaces.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <utility>

#include "details/systems/analysis/float_scratch.h"

namespace ws::systems::analysis {

namespace {

constexpr std::int32_t kInt16Min = std::numeric_limits<std::int16_t>::min();
constexpr std::int32_t kInt16Max = std::numeric_limits<std::int16_t>::max();
constexpr std::int32_t kBelowInt16Min = kInt16Min - 1;
constexpr std::int32_t kAboveInt16Max = kInt16Max + 1;

[[nodiscard]] AnalysisError make_context_error(AnalysisErrorCode code,
                                               std::string message) {
  return ws::make_error(code, std::move(message), std::string("analysis"));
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

void compute_positive_scale_thresholds(
    const ws::systems::acquisition::ChannelScale& scale, double v_low,
    double v_high, std::int32_t& out_low_count,
    std::int32_t& out_high_count) noexcept {
  const double s = scale.volts_per_count;
  const double b = scale.offset_volts;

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

void compute_negative_scale_thresholds(
    const ws::systems::acquisition::ChannelScale& scale, double v_low,
    double v_high, std::int32_t& out_low_count,
    std::int32_t& out_high_count) noexcept {
  const double s = scale.volts_per_count;
  const double b = scale.offset_volts;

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

[[nodiscard]] double resolve_interval_ns(
    const ws::systems::acquisition::SampleMetadata& meta) noexcept {
  if (std::isfinite(meta.sample_interval_ns) && meta.sample_interval_ns > 0.0) {
    return meta.sample_interval_ns;
  }
  if (std::isfinite(meta.sample_rate_hz) && meta.sample_rate_hz > 0.0) {
    return 1.0e9 / meta.sample_rate_hz;
  }
  return 1.0;
}

}  // namespace

// ---------------------------------------------------------------------------
// PluginLogicSource
// ---------------------------------------------------------------------------

AnalysisResult<PluginLogicSource> PluginLogicSource::from_digital_port(
    std::span<const std::int16_t> port_samples, std::uint8_t pin,
    std::int64_t t_start_ns, double sample_interval_ns) {
  if (pin >= ws::systems::acquisition::kDigitalChannelCount) {
    return std::unexpected(
        make_context_error(AnalysisErrorCode::InvalidPluginParams,
                           "digital pin must be in 0..15"));
  }
  if (!is_valid_interval(sample_interval_ns)) {
    return std::unexpected(
        make_context_error(AnalysisErrorCode::InvalidPluginParams,
                           "sample_interval_ns must be finite and > 0"));
  }

  PluginLogicSource src;
  src.mode_ = Mode::DigitalPin;
  src.i16_samples_ = port_samples;
  src.pin_mask_ = static_cast<std::uint16_t>(
      1U << (pin % ws::systems::acquisition::kDigitalPinsPerPort));
  src.t_start_ns_ = t_start_ns;
  src.sample_interval_ns_ = sample_interval_ns;
  if (!port_samples.empty()) {
    src.initial_level_ =
        (static_cast<std::uint16_t>(port_samples[0]) & src.pin_mask_) != 0U;
  }
  src.reset_cursor();
  src.level_cursor_index_ = 0U;
  src.level_cursor_state_ = src.initial_level_;
  return src;
}

AnalysisResult<PluginLogicSource> PluginLogicSource::from_analog_raw(
    std::span<const std::int16_t> analog_samples,
    const ws::systems::acquisition::ChannelScale& scale, double v_low,
    double v_high, std::int64_t t_start_ns, double sample_interval_ns) {
  if (scale.channel >= ws::systems::acquisition::kAnalogChannelCount) {
    return std::unexpected(
        make_context_error(AnalysisErrorCode::InvalidPluginParams,
                           "analog channel must be in 0..3"));
  }
  if (!std::isfinite(scale.volts_per_count) || scale.volts_per_count == 0.0 ||
      !std::isfinite(scale.offset_volts)) {
    return std::unexpected(
        make_context_error(AnalysisErrorCode::InvalidPluginParams,
                           "ChannelScale must have finite non-zero gain"));
  }
  if (!is_valid_hysteresis(v_low, v_high)) {
    return std::unexpected(
        make_context_error(AnalysisErrorCode::InvalidPluginParams,
                           "Schmitt thresholds require finite v_low < v_high"));
  }
  if (!is_valid_interval(sample_interval_ns)) {
    return std::unexpected(
        make_context_error(AnalysisErrorCode::InvalidPluginParams,
                           "sample_interval_ns must be finite and > 0"));
  }

  PluginLogicSource src;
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
  src.level_cursor_index_ = 0U;
  src.level_cursor_state_ = src.initial_level_;
  return src;
}

AnalysisResult<PluginLogicSource> PluginLogicSource::from_analog_float(
    std::span<const float> analog_samples, double v_low, double v_high,
    std::int64_t t_start_ns, double sample_interval_ns) {
  if (!is_valid_hysteresis(v_low, v_high)) {
    return std::unexpected(
        make_context_error(AnalysisErrorCode::InvalidPluginParams,
                           "Schmitt thresholds require finite v_low < v_high"));
  }
  if (!is_valid_interval(sample_interval_ns)) {
    return std::unexpected(
        make_context_error(AnalysisErrorCode::InvalidPluginParams,
                           "sample_interval_ns must be finite and > 0"));
  }

  PluginLogicSource src;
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
  src.level_cursor_index_ = 0U;
  src.level_cursor_state_ = src.initial_level_;
  return src;
}

bool PluginLogicSource::level_at(std::size_t index) const noexcept {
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

void PluginLogicSource::reset_cursor() noexcept {
  edge_cursor_index_ = 1U;
  edge_cursor_state_ = initial_level_;
}

bool PluginLogicSource::next_edge(LogicEdge& out) noexcept {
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

bool PluginLogicSource::next_digital_edge(LogicEdge& out) noexcept {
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

bool PluginLogicSource::next_analog_raw_edge(LogicEdge& out) noexcept {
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

bool PluginLogicSource::next_analog_float_edge(LogicEdge& out) noexcept {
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

// ---------------------------------------------------------------------------
// PluginExecutionContext
// ---------------------------------------------------------------------------

PluginExecutionContext::PluginExecutionContext(
    const ws::systems::acquisition::CaptureViewRef& view,
    std::size_t slice_start_index, std::size_t slice_sample_count,
    std::int64_t slice_t_start_ns, std::int64_t slice_t_end_ns,
    double sample_interval_ns, std::size_t max_decoded_frames_per_call,
    detail::FloatScratchArena* external_arena)
    : view_(&view),
      slice_start_index_(slice_start_index),
      slice_sample_count_(slice_sample_count),
      slice_t_start_ns_(slice_t_start_ns),
      slice_t_end_ns_(slice_t_end_ns),
      sample_interval_ns_(sample_interval_ns),
      max_decoded_frames_per_call_(max_decoded_frames_per_call),
      external_arena_(external_arena) {}

PluginExecutionContext PluginExecutionContext::for_full_capture(
    const ws::systems::acquisition::CaptureViewRef& view,
    std::size_t max_decoded_frames_per_call) {
  const auto& meta = view.metadata();
  return {view,
          0U,
          static_cast<std::size_t>(meta.num_samples),
          meta.t_start_ns,
          meta.t_end_ns,
          resolve_interval_ns(meta),
          max_decoded_frames_per_call,
          nullptr};
}

PluginExecutionContext::~PluginExecutionContext() = default;

PluginExecutionContext::PluginExecutionContext(
    PluginExecutionContext&&) noexcept = default;

PluginExecutionContext& PluginExecutionContext::operator=(
    PluginExecutionContext&&) noexcept = default;

bool PluginExecutionContext::has_analog_channel(
    std::uint8_t channel_index) const noexcept {
  if (view_ == nullptr ||
      channel_index >= ws::systems::acquisition::kAnalogChannelCount) {
    return false;
  }
  const auto& meta = view_->metadata();
  if (meta.find_analog_scale(channel_index) == nullptr) {
    return false;
  }
  const auto span = view_->analog_span(channel_index);
  return slice_start_index_ <= span.size() &&
         slice_sample_count_ <= (span.size() - slice_start_index_);
}

const ws::systems::acquisition::ChannelScale*
PluginExecutionContext::analog_scale(
    std::uint8_t channel_index) const noexcept {
  if (view_ == nullptr ||
      channel_index >= ws::systems::acquisition::kAnalogChannelCount) {
    return nullptr;
  }
  return view_->metadata().find_analog_scale(channel_index);
}

AnalysisResult<std::span<const std::int16_t>>
PluginExecutionContext::raw_analog_span(std::uint8_t channel_index) const {
  if (channel_index >= ws::systems::acquisition::kAnalogChannelCount) {
    return std::unexpected(
        make_context_error(AnalysisErrorCode::InvalidPluginParams,
                           "Analog channel index must be in 0..3"));
  }
  if (!has_analog_channel(channel_index)) {
    return std::unexpected(make_context_error(
        AnalysisErrorCode::MissingInputChannel,
        "Analog channel '" +
            std::string(
                ws::systems::acquisition::analog_channel_name(channel_index)) +
            "' is not present in capture"));
  }
  return view_->analog_span(channel_index)
      .subspan(slice_start_index_, slice_sample_count_);
}

AnalysisResult<std::span<const float>>
PluginExecutionContext::materialize_analog_channel(std::uint8_t channel_index) {
  auto raw_res = raw_analog_span(channel_index);
  if (!raw_res.has_value()) {
    return std::unexpected(std::move(raw_res.error()));
  }
  const auto* scale = analog_scale(channel_index);
  if (scale == nullptr) {
    return std::unexpected(
        make_context_error(AnalysisErrorCode::MissingInputChannel,
                           "Missing ChannelScale for requested channel"));
  }
  detail::FloatScratchArena& arena = active_arena();
  if (arena.is_materialized(channel_index)) {
    return arena.slot_span(channel_index);
  }
  return arena.materialize(channel_index, *raw_res, *scale);
}

bool PluginExecutionContext::has_digital_port(
    std::uint8_t port_index) const noexcept {
  if (view_ == nullptr ||
      port_index >= ws::systems::acquisition::kDigitalPortCount) {
    return false;
  }
  const auto& meta = view_->metadata();
  if (!meta.has_digital_port(port_index)) {
    return false;
  }
  const auto span = view_->digital_span(port_index);
  return slice_start_index_ <= span.size() &&
         slice_sample_count_ <= (span.size() - slice_start_index_);
}

AnalysisResult<std::span<const std::int16_t>>
PluginExecutionContext::digital_port_span(std::uint8_t port_index) const {
  if (port_index >= ws::systems::acquisition::kDigitalPortCount) {
    return std::unexpected(
        make_context_error(AnalysisErrorCode::InvalidPluginParams,
                           "Digital port index must be 0 or 1"));
  }
  if (!has_digital_port(port_index)) {
    return std::unexpected(make_context_error(
        AnalysisErrorCode::MissingInputChannel,
        "Digital port '" +
            std::string(
                ws::systems::acquisition::digital_port_name(port_index)) +
            "' is not present in capture"));
  }
  return view_->digital_span(port_index)
      .subspan(slice_start_index_, slice_sample_count_);
}

AnalysisResult<PluginLogicSource> PluginExecutionContext::make_logic_source(
    const ws::systems::acquisition::LogicSourceSpec& spec) const {
  using ws::systems::acquisition::kDigitalChannelCount;
  using ws::systems::acquisition::kDigitalPinsPerPort;
  using ws::systems::acquisition::LogicSourceKind;

  if (spec.kind == LogicSourceKind::DigitalPin) {
    if (spec.digital_pin >= kDigitalChannelCount) {
      return std::unexpected(
          make_context_error(AnalysisErrorCode::InvalidPluginParams,
                             "digital pin must be in 0..15"));
    }
    const auto port =
        static_cast<std::uint8_t>(spec.digital_pin / kDigitalPinsPerPort);
    auto port_res = digital_port_span(port);
    if (!port_res.has_value()) {
      return std::unexpected(std::move(port_res.error()));
    }
    return PluginLogicSource::from_digital_port(
        *port_res, spec.digital_pin, slice_t_start_ns_, sample_interval_ns_);
  }

  auto raw_res = raw_analog_span(spec.analog_channel);
  if (!raw_res.has_value()) {
    return std::unexpected(std::move(raw_res.error()));
  }
  const auto* scale = analog_scale(spec.analog_channel);
  if (scale == nullptr) {
    return std::unexpected(
        make_context_error(AnalysisErrorCode::MissingInputChannel,
                           "Missing ChannelScale for analog logic source"));
  }
  return PluginLogicSource::from_analog_raw(*raw_res, *scale, spec.v_low,
                                            spec.v_high, slice_t_start_ns_,
                                            sample_interval_ns_);
}

AnalysisResult<PluginLogicSource> PluginExecutionContext::make_logic_source(
    std::span<const float> float_samples, double v_low, double v_high) const {
  return PluginLogicSource::from_analog_float(
      float_samples, v_low, v_high, slice_t_start_ns_, sample_interval_ns_);
}

detail::FloatScratchArena& PluginExecutionContext::active_arena() {
  if (external_arena_ != nullptr) {
    return *external_arena_;
  }
  if (!owned_arena_) {
    owned_arena_ = std::make_unique<detail::FloatScratchArena>();
  }
  return *owned_arena_;
}

}  // namespace ws::systems::analysis
