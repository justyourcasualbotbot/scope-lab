#ifndef SCOPE_LAB_SYSTEM_SYSTEMS_ANALYSIS_PLUGIN_INTERFACES_H_
#define SCOPE_LAB_SYSTEM_SYSTEMS_ANALYSIS_PLUGIN_INTERFACES_H_

#include <systems/acquisition/acquisition_types.h>
#include <systems/analysis/analysis_types.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <type_traits>
#include <vector>

namespace ws::systems::analysis {

namespace detail {
class FloatScratchArena;
}  // namespace detail

struct LogicEdge {
  std::size_t sample_index = 0;
  std::int64_t timestamp_ns = 0;
  bool rising = false;

  [[nodiscard]] bool operator==(const LogicEdge&) const = default;
};

// Zero-copy, zero-allocation logic level & edge adapter for plugins supporting:
//   1. Hardware MSO digital pins D0..D15 (D0..D7 from PORT0, D8..D15 from
//      PORT1) directly over std::span<const std::int16_t>.
//   2. Software Schmitt-triggered analog int16_t channels with precomputed
//      exact integer count thresholds (pure integer comparisons in hot loops).
//   3. Software Schmitt-triggered float channels (e.g., diff_channel math
//      outputs) with (v_low, v_high) hysteresis.
class PluginLogicSource final {
 public:
  PluginLogicSource() noexcept = default;

  [[nodiscard]] static AnalysisResult<PluginLogicSource> from_digital_port(
      std::span<const std::int16_t> port_samples, std::uint8_t pin,
      std::int64_t t_start_ns = 0, double sample_interval_ns = 1.0);

  [[nodiscard]] static AnalysisResult<PluginLogicSource> from_analog_raw(
      std::span<const std::int16_t> analog_samples,
      const ws::systems::acquisition::ChannelScale& scale, double v_low,
      double v_high, std::int64_t t_start_ns = 0,
      double sample_interval_ns = 1.0);

  [[nodiscard]] static AnalysisResult<PluginLogicSource> from_analog_float(
      std::span<const float> analog_samples, double v_low, double v_high,
      std::int64_t t_start_ns = 0, double sample_interval_ns = 1.0);

  [[nodiscard]] std::size_t sample_count() const noexcept {
    return mode_ == Mode::AnalogFloatSchmitt ? float_samples_.size()
                                             : i16_samples_.size();
  }

  [[nodiscard]] bool empty() const noexcept { return sample_count() == 0U; }

  [[nodiscard]] ws::systems::acquisition::LogicSourceKind kind()
      const noexcept {
    return mode_ == Mode::DigitalPin
               ? ws::systems::acquisition::LogicSourceKind::DigitalPin
               : ws::systems::acquisition::LogicSourceKind::AnalogSchmitt;
  }

  [[nodiscard]] bool initial_level() const noexcept { return initial_level_; }

  [[nodiscard]] std::int64_t timestamp_at(std::size_t index) const noexcept {
    const double delta = static_cast<double>(index) * sample_interval_ns_;
    return t_start_ns_ + static_cast<std::int64_t>(std::llround(delta));
  }

  [[nodiscard]] bool level_at(std::size_t index) const noexcept;

  void reset_cursor() noexcept;

  [[nodiscard]] bool next_edge(LogicEdge& out) noexcept;

  // Stateless zero-alloc push iteration over all edges from sample 0.
  // Callback may return void or bool (returning false stops iteration early).
  template <typename Callback>
  void for_each_edge(Callback&& callback) const {
    if (sample_count() <= 1U) {
      return;
    }
    switch (mode_) {
      case Mode::DigitalPin:
        for_each_digital_edge(callback);
        return;
      case Mode::AnalogInt16Schmitt:
        for_each_analog_raw_edge(callback);
        return;
      case Mode::AnalogFloatSchmitt:
        for_each_analog_float_edge(callback);
        return;
    }
  }

 private:
  enum class Mode : std::uint8_t {
    DigitalPin,
    AnalogInt16Schmitt,
    AnalogFloatSchmitt,
  };

  template <typename Callback>
  [[nodiscard]] bool emit_edge(Callback& callback, std::size_t idx,
                               bool rising) const {
    const LogicEdge edge{
        .sample_index = idx,
        .timestamp_ns = timestamp_at(idx),
        .rising = rising,
    };
    if constexpr (std::is_same_v<std::invoke_result_t<Callback&, LogicEdge>,
                                 bool>) {
      return callback(edge);
    } else {
      callback(edge);
      return true;
    }
  }

  template <typename Callback>
  void for_each_digital_edge(Callback& callback) const {
    const std::size_t count = i16_samples_.size();
    const std::uint16_t mask = pin_mask_;
    const std::int16_t* data = i16_samples_.data();
    bool state = initial_level_;
    for (std::size_t i = 1; i < count; ++i) {
      const bool level = (static_cast<std::uint16_t>(data[i]) & mask) != 0U;
      if (level != state) {
        state = level;
        if (!emit_edge(callback, i, state)) {
          return;
        }
      }
    }
  }

  template <typename Callback>
  void for_each_analog_raw_edge(Callback& callback) const {
    const std::size_t count = i16_samples_.size();
    const std::int16_t* data = i16_samples_.data();
    bool state = initial_level_;
    for (std::size_t i = 1; i < count; ++i) {
      const bool next_state = step_analog_raw(state, data[i]);
      if (next_state != state) {
        state = next_state;
        if (!emit_edge(callback, i, state)) {
          return;
        }
      }
    }
  }

  template <typename Callback>
  void for_each_analog_float_edge(Callback& callback) const {
    const std::size_t count = float_samples_.size();
    const float* data = float_samples_.data();
    bool state = initial_level_;
    for (std::size_t i = 1; i < count; ++i) {
      const bool next_state = step_analog_float(state, data[i]);
      if (next_state != state) {
        state = next_state;
        if (!emit_edge(callback, i, state)) {
          return;
        }
      }
    }
  }

  [[nodiscard]] bool next_digital_edge(LogicEdge& out) noexcept;
  [[nodiscard]] bool next_analog_raw_edge(LogicEdge& out) noexcept;
  [[nodiscard]] bool next_analog_float_edge(LogicEdge& out) noexcept;

  [[nodiscard]] bool step_analog_raw(bool current,
                                     std::int16_t raw) const noexcept {
    const auto sample = static_cast<std::int32_t>(raw);
    if (!inverted_scale_) {
      return current ? (sample > low_count_) : (sample >= high_count_);
    }
    return current ? (sample < low_count_) : (sample <= high_count_);
  }

  [[nodiscard]] bool step_analog_float(bool current,
                                       float voltage) const noexcept {
    return current ? !(voltage <= v_low_f_) : (voltage >= v_high_f_);
  }

  std::int64_t t_start_ns_ = 0;
  double sample_interval_ns_ = 1.0;
  std::size_t edge_cursor_index_ = 1;
  mutable std::size_t level_cursor_index_ = 0;

  std::span<const std::int16_t> i16_samples_;
  std::span<const float> float_samples_;

  std::int32_t low_count_ = 0;
  std::int32_t high_count_ = 0;
  float v_low_f_ = 0.0F;
  float v_high_f_ = 0.0F;

  std::uint16_t pin_mask_ = 1U;
  Mode mode_ = Mode::DigitalPin;
  bool inverted_scale_ = false;
  bool initial_level_ = false;
  bool edge_cursor_state_ = false;
  mutable bool level_cursor_state_ = false;
};

// Read-only execution context passed to stateless analysis plugins. Exposes the
// sliced CaptureViewRef, on-demand float materialization backed by a reusable
// FloatScratchArena, raw digital port spans, and zero-alloc PluginLogicSource
// construction.
class PluginExecutionContext final {
 public:
  // Constructs a context bound to an external reusable FloatScratchArena (used
  // by AnalysisSystem on its worker thread) or a lazily allocated internal
  // arena when external_arena is nullptr (e.g. standalone plugin unit tests).
  PluginExecutionContext(const ws::systems::acquisition::CaptureViewRef& view,
                         std::size_t slice_start_index,
                         std::size_t slice_sample_count,
                         std::int64_t slice_t_start_ns,
                         std::int64_t slice_t_end_ns, double sample_interval_ns,
                         std::size_t max_decoded_frames_per_call,
                         detail::FloatScratchArena* external_arena = nullptr);

  // Convenience factory wrapping the entire CaptureViewRef.
  [[nodiscard]] static PluginExecutionContext for_full_capture(
      const ws::systems::acquisition::CaptureViewRef& view,
      std::size_t max_decoded_frames_per_call = 10000);

  ~PluginExecutionContext();

  PluginExecutionContext(const PluginExecutionContext&) = delete;
  PluginExecutionContext& operator=(const PluginExecutionContext&) = delete;
  PluginExecutionContext(PluginExecutionContext&&) noexcept;
  PluginExecutionContext& operator=(PluginExecutionContext&&) noexcept;

  [[nodiscard]] const ws::systems::acquisition::SampleMetadata& metadata()
      const noexcept {
    return view_->metadata();
  }

  [[nodiscard]] const ws::systems::acquisition::CaptureViewRef& capture_view()
      const noexcept {
    return *view_;
  }

  [[nodiscard]] std::size_t slice_start_index() const noexcept {
    return slice_start_index_;
  }

  [[nodiscard]] std::size_t slice_sample_count() const noexcept {
    return slice_sample_count_;
  }

  [[nodiscard]] std::int64_t slice_t_start_ns() const noexcept {
    return slice_t_start_ns_;
  }

  [[nodiscard]] std::int64_t slice_t_end_ns() const noexcept {
    return slice_t_end_ns_;
  }

  [[nodiscard]] double sample_interval_ns() const noexcept {
    return sample_interval_ns_;
  }

  [[nodiscard]] std::size_t max_decoded_frames_per_call() const noexcept {
    return max_decoded_frames_per_call_;
  }

  [[nodiscard]] bool has_analog_channel(
      std::uint8_t channel_index) const noexcept;

  [[nodiscard]] const ws::systems::acquisition::ChannelScale* analog_scale(
      std::uint8_t channel_index) const noexcept;

  // Returns the sliced raw int16_t ADC samples for channel_index (0..3), or
  // MissingInputChannel if the channel is not present in the capture.
  [[nodiscard]] AnalysisResult<std::span<const std::int16_t>> raw_analog_span(
      std::uint8_t channel_index) const;

  // Materializes raw int16_t samples for channel_index (0..3) into the reusable
  // FloatScratchArena using ChannelScale. Subsequent calls for the same channel
  // within one plugin invocation return the cached span in O(1). Returns
  // MissingInputChannel if the channel is absent in the capture.
  [[nodiscard]] AnalysisResult<std::span<const float>>
  materialize_analog_channel(std::uint8_t channel_index);

  [[nodiscard]] bool has_digital_port(std::uint8_t port_index) const noexcept;

  // Returns the sliced raw int16_t digital port span for port_index (0..1), or
  // MissingInputChannel if the port is not enabled in the capture.
  [[nodiscard]] AnalysisResult<std::span<const std::int16_t>> digital_port_span(
      std::uint8_t port_index) const;

  // Constructs a zero-allocation PluginLogicSource over either a hardware
  // digital pin (D0..D15) or a Schmitt-triggered analog channel within the
  // active slice.
  [[nodiscard]] AnalysisResult<PluginLogicSource> make_logic_source(
      const ws::systems::acquisition::LogicSourceSpec& spec) const;

  // Constructs a zero-allocation PluginLogicSource over a float voltage span
  // (e.g., diff_channel math output) aligned to the active slice timing.
  [[nodiscard]] AnalysisResult<PluginLogicSource> make_logic_source(
      std::span<const float> float_samples, double v_low, double v_high) const;

 private:
  [[nodiscard]] detail::FloatScratchArena& active_arena();

  const ws::systems::acquisition::CaptureViewRef* view_ = nullptr;
  std::size_t slice_start_index_ = 0;
  std::size_t slice_sample_count_ = 0;
  std::int64_t slice_t_start_ns_ = 0;
  std::int64_t slice_t_end_ns_ = 0;
  double sample_interval_ns_ = 1.0;
  std::size_t max_decoded_frames_per_call_ = 10000;
  detail::FloatScratchArena* external_arena_ = nullptr;
  std::unique_ptr<detail::FloatScratchArena> owned_arena_;
};

// ---------------------------------------------------------------------------
// Pure-function stateless plugin interfaces
// ---------------------------------------------------------------------------

class IAnalysisPlugin {
 public:
  IAnalysisPlugin() = default;
  virtual ~IAnalysisPlugin() = default;

  IAnalysisPlugin(const IAnalysisPlugin&) = delete;
  IAnalysisPlugin& operator=(const IAnalysisPlugin&) = delete;
  IAnalysisPlugin(IAnalysisPlugin&&) = delete;
  IAnalysisPlugin& operator=(IAnalysisPlugin&&) = delete;

  [[nodiscard]] virtual PluginDescriptor descriptor() const = 0;
};

class IMeasurementPlugin : public IAnalysisPlugin {
 public:
  [[nodiscard]] virtual AnalysisResult<MeasurementResult> execute(
      PluginExecutionContext& ctx, std::string_view params_json) const = 0;
};

class IMathPlugin : public IAnalysisPlugin {
 public:
  [[nodiscard]] virtual AnalysisResult<MathChannelOutput> execute(
      PluginExecutionContext& ctx, std::string_view params_json) const = 0;
};

class IDecoderPlugin : public IAnalysisPlugin {
 public:
  [[nodiscard]] virtual AnalysisResult<std::vector<DecodedPacket>> execute(
      PluginExecutionContext& ctx, std::string_view params_json) const = 0;
};

}  // namespace ws::systems::analysis

#endif  // SCOPE_LAB_SYSTEM_SYSTEMS_ANALYSIS_PLUGIN_INTERFACES_H_
