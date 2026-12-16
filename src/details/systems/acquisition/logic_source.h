#ifndef SCOPE_LAB_DETAILS_SYSTEMS_ACQUISITION_LOGIC_SOURCE_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_ACQUISITION_LOGIC_SOURCE_H_

#include <systems/acquisition/acquisition_types.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>

namespace ws::systems::acquisition::detail {

struct LogicEdge {
  std::size_t sample_index = 0;
  std::int64_t timestamp_ns = 0;
  bool rising = false;

  [[nodiscard]] bool operator==(const LogicEdge&) const = default;
};

// Zero-copy, zero-allocation logic level & edge adapter supporting:
//   1. Hardware MSO digital pins D0..D15 (D0..D7 from PORT0, D8..D15 from
//      PORT1) directly over std::span<const std::int16_t>.
//   2. Software Schmitt-triggered analog int16_t channels with precomputed
//      exact integer thresholds (pure integer comparisons in hot loops).
//   3. Software Schmitt-triggered analog/math float channels with (v_low,
//      v_high) hysteresis.
class LogicSource final {
 public:
  LogicSource() noexcept = default;

  // Adapts a single digital port span for pin D0..D15 (uses bit = pin % 8).
  [[nodiscard]] static AcquisitionResult<LogicSource> from_digital_port(
      std::span<const std::int16_t> port_samples, std::uint8_t pin,
      std::int64_t t_start_ns = 0, double sample_interval_ns = 1.0);

  // Adapts PORT0 (D0..D7) and PORT1 (D8..D15) spans, selecting the owning port
  // automatically from pin (0..15).
  [[nodiscard]] static AcquisitionResult<LogicSource> from_digital_ports(
      std::span<const std::int16_t> port0_samples,
      std::span<const std::int16_t> port1_samples, std::uint8_t pin,
      std::int64_t t_start_ns = 0, double sample_interval_ns = 1.0);

  // Adapts raw int16_t analog samples + ChannelScale with software Schmitt
  // hysteresis (v_low < v_high). Precomputes exact int32_t count thresholds at
  // construction so inner loops perform zero floating-point math.
  [[nodiscard]] static AcquisitionResult<LogicSource> from_analog_raw(
      std::span<const std::int16_t> analog_samples, const ChannelScale& scale,
      double v_low, double v_high, std::int64_t t_start_ns = 0,
      double sample_interval_ns = 1.0);

  // Adapts float voltage samples (e.g., math channel output) with software
  // Schmitt hysteresis (v_low < v_high).
  [[nodiscard]] static AcquisitionResult<LogicSource> from_analog_float(
      std::span<const float> analog_samples, double v_low, double v_high,
      std::int64_t t_start_ns = 0, double sample_interval_ns = 1.0);

  // Unified factory resolving a LogicSourceSpec directly against a
  // CaptureViewRef (RAM SlabHandle or mmap-backed capture).
  [[nodiscard]] static AcquisitionResult<LogicSource> from_capture_view(
      const CaptureViewRef& view, const LogicSourceSpec& spec);

  [[nodiscard]] std::size_t sample_count() const noexcept {
    return mode_ == Mode::AnalogFloatSchmitt ? float_samples_.size()
                                             : i16_samples_.size();
  }

  [[nodiscard]] bool empty() const noexcept { return sample_count() == 0U; }

  [[nodiscard]] LogicSourceKind kind() const noexcept {
    return mode_ == Mode::DigitalPin ? LogicSourceKind::DigitalPin
                                     : LogicSourceKind::AnalogSchmitt;
  }

  [[nodiscard]] bool initial_level() const noexcept { return initial_level_; }

  [[nodiscard]] std::int64_t timestamp_at(std::size_t index) const noexcept {
    const double delta = static_cast<double>(index) * sample_interval_ns_;
    return t_start_ns_ + static_cast<std::int64_t>(std::llround(delta));
  }

  // O(1) direct bit read for DigitalPin; O(1) amortized forward causal
  // evaluation for Schmitt-triggered analog sources. Returns false if index >=
  // sample_count().
  [[nodiscard]] bool level_at(std::size_t index) const noexcept;

  // Resets pull-based next_edge() cursor back to the beginning of the stream.
  void reset_cursor() noexcept;

  // Pulls the next rising or falling edge with zero heap allocations. Returns
  // false once no further edges remain.
  [[nodiscard]] bool next_edge(LogicEdge& out) noexcept;

  // Precomputed integer count thresholds (valid when constructed via
  // from_analog_raw).
  [[nodiscard]] std::int32_t raw_low_threshold() const noexcept {
    return low_count_;
  }

  [[nodiscard]] std::int32_t raw_high_threshold() const noexcept {
    return high_count_;
  }

  [[nodiscard]] bool is_scale_inverted() const noexcept {
    return inverted_scale_;
  }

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

}  // namespace ws::systems::acquisition::detail

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_ACQUISITION_LOGIC_SOURCE_H_
