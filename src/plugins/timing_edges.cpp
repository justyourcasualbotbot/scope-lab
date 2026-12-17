#include <systems/acquisition/acquisition_types.h>
#include <systems/analysis/analysis_types.h>
#include <systems/analysis/plugin_interfaces.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ws::systems::analysis::plugins {

namespace {

constexpr std::string_view kPluginId = "timing_edges";
constexpr std::string_view kPluginVersion = "0.1.0";
constexpr double kDefaultLowPct = 10.0;
constexpr double kDefaultHighPct = 90.0;
constexpr double kDefaultHysteresisFraction = 0.05;
constexpr std::string_view kParamsSchemaJson =
    R"({"type":"object","additionalProperties":false,"properties":{"channel":{"type":"string","enum":["A","B","C","D"],"default":"A","description":"Primary analog channel to measure."},"reference_channel":{"type":"string","enum":["A","B","C","D"],"description":"Optional reference analog channel for two-channel delta_t_ns and phase_deg."},"threshold_v":{"type":"number","description":"Edge crossing threshold in volts (defaults to channel mid-level)."},"hysteresis_v":{"type":"number","minimum":0,"description":"Total symmetric hysteresis band in volts (defaults to 5% of v_pp when v_pp > 0, else 0)."},"low_pct":{"type":"number","exclusiveMinimum":0,"exclusiveMaximum":100,"default":10,"description":"Lower amplitude percentage for rise/fall time measurement."},"high_pct":{"type":"number","exclusiveMinimum":0,"exclusiveMaximum":100,"default":90,"description":"Upper amplitude percentage for rise/fall time measurement."},"ref_threshold_v":{"type":"number","description":"Edge crossing threshold in volts for reference_channel (defaults to reference mid-level)."}}})";

[[nodiscard]] AnalysisError make_plugin_error(AnalysisErrorCode code,
                                              std::string message) {
  return ws::make_error(code, std::move(message), std::string("analysis"));
}

[[nodiscard]] std::string_view trim_ascii(std::string_view sv) noexcept {
  while (!sv.empty() &&
         std::isspace(static_cast<unsigned char>(sv.front())) != 0) {
    sv.remove_prefix(1);
  }
  while (!sv.empty() &&
         std::isspace(static_cast<unsigned char>(sv.back())) != 0) {
    sv.remove_suffix(1);
  }
  return sv;
}

struct TimingEdgesParams {
  std::uint8_t channel = ws::systems::acquisition::kChannelA;
  std::optional<std::uint8_t> reference_channel;
  std::optional<double> threshold_v;
  std::optional<double> hysteresis_v;
  double low_pct = kDefaultLowPct;
  double high_pct = kDefaultHighPct;
  std::optional<double> ref_threshold_v;
};

[[nodiscard]] AnalysisResult<std::uint8_t> parse_channel_param(
    const nlohmann::json& value, std::string_view param_name) {
  if (!value.is_string()) {
    return std::unexpected(make_plugin_error(
        AnalysisErrorCode::InvalidPluginParams,
        "Parameter '" + std::string(param_name) + "' must be a string (A..D)"));
  }
  const auto& ch_str = value.get_ref<const std::string&>();
  const auto parsed_ch = ws::systems::acquisition::parse_analog_channel(ch_str);
  if (!parsed_ch.has_value()) {
    return std::unexpected(make_plugin_error(
        AnalysisErrorCode::InvalidPluginParams,
        "Parameter '" + std::string(param_name) +
            "' must be one of A, B, C, D; got '" + ch_str + "'"));
  }
  return *parsed_ch;
}

[[nodiscard]] AnalysisResult<double> parse_finite_number(
    const nlohmann::json& value, std::string_view param_name) {
  if (!value.is_number()) {
    return std::unexpected(make_plugin_error(
        AnalysisErrorCode::InvalidPluginParams,
        "Parameter '" + std::string(param_name) + "' must be a finite number"));
  }
  const double v = value.get<double>();
  if (!std::isfinite(v)) {
    return std::unexpected(make_plugin_error(
        AnalysisErrorCode::InvalidPluginParams,
        "Parameter '" + std::string(param_name) + "' must be finite"));
  }
  return v;
}

[[nodiscard]] AnalysisResult<void> apply_param_field(
    std::string_view key, const nlohmann::json& value, TimingEdgesParams& out) {
  if (key == "channel") {
    auto ch = parse_channel_param(value, key);
    if (!ch.has_value()) {
      return std::unexpected(std::move(ch.error()));
    }
    out.channel = *ch;
    return {};
  }
  if (key == "reference_channel") {
    auto ch = parse_channel_param(value, key);
    if (!ch.has_value()) {
      return std::unexpected(std::move(ch.error()));
    }
    out.reference_channel = *ch;
    return {};
  }
  if (key == "threshold_v" || key == "hysteresis_v" || key == "low_pct" ||
      key == "high_pct" || key == "ref_threshold_v") {
    auto num = parse_finite_number(value, key);
    if (!num.has_value()) {
      return std::unexpected(std::move(num.error()));
    }
    if (key == "threshold_v") {
      out.threshold_v = *num;
    } else if (key == "hysteresis_v") {
      if (*num < 0.0) {
        return std::unexpected(
            make_plugin_error(AnalysisErrorCode::InvalidPluginParams,
                              "Parameter 'hysteresis_v' must be >= 0"));
      }
      out.hysteresis_v = *num;
    } else if (key == "low_pct") {
      out.low_pct = *num;
    } else if (key == "high_pct") {
      out.high_pct = *num;
    } else {
      out.ref_threshold_v = *num;
    }
    return {};
  }
  return std::unexpected(
      make_plugin_error(AnalysisErrorCode::InvalidPluginParams,
                        "Unknown parameter '" + std::string(key) + "'"));
}

[[nodiscard]] AnalysisResult<TimingEdgesParams> parse_params(
    std::string_view params_json) {
  const std::string_view trimmed = trim_ascii(params_json);
  if (trimmed.empty()) {
    return TimingEdgesParams{};
  }

  const nlohmann::json parsed =
      nlohmann::json::parse(trimmed.begin(), trimmed.end(), nullptr, false);
  if (parsed.is_discarded() || !parsed.is_object()) {
    return std::unexpected(
        make_plugin_error(AnalysisErrorCode::InvalidPluginParams,
                          "timing_edges params must be a valid JSON object"));
  }

  TimingEdgesParams out;
  for (const auto& [key, value] : parsed.items()) {
    if (auto r = apply_param_field(key, value, out); !r.has_value()) {
      return std::unexpected(std::move(r.error()));
    }
  }

  if (out.low_pct <= 0.0 || out.low_pct >= out.high_pct ||
      out.high_pct >= 100.0) {
    return std::unexpected(make_plugin_error(
        AnalysisErrorCode::InvalidPluginParams,
        "Parameters must satisfy 0 < low_pct < high_pct < 100"));
  }
  return out;
}

struct MinMaxVolts {
  double v_min = 0.0;
  double v_max = 0.0;
  double v_pp = 0.0;
};

[[nodiscard]] MinMaxVolts compute_minmax(
    std::span<const float> samples) noexcept {
  auto v_min = static_cast<double>(samples[0]);
  double v_max = v_min;
  for (const float s : samples) {
    const auto v = static_cast<double>(s);
    v_min = std::min(v_min, v);
    v_max = std::max(v_max, v);
  }
  return MinMaxVolts{.v_min = v_min, .v_max = v_max, .v_pp = v_max - v_min};
}

struct DetectedEdge {
  std::size_t cross_index = 0;  // upper sample index k of crossing [k-1, k]
  double t_ns = 0.0;
  bool rising = false;
};

[[nodiscard]] double interpolate_crossing_ns(std::size_t k, double v0,
                                             double v1, double level,
                                             double t_start_ns,
                                             double dt_ns) noexcept {
  const double denom = v1 - v0;
  double frac = 0.0;
  if (std::abs(denom) > 0.0) {
    frac = std::clamp((level - v0) / denom, 0.0, 1.0);
  }
  return t_start_ns + ((static_cast<double>(k - 1U) + frac) * dt_ns);
}

[[nodiscard]] std::size_t find_rising_crossing_index(
    std::span<const float> samples, std::size_t confirm_idx,
    std::size_t min_idx, double threshold) noexcept {
  for (std::size_t k = confirm_idx; k > min_idx; --k) {
    if (static_cast<double>(samples[k - 1U]) < threshold &&
        static_cast<double>(samples[k]) >= threshold) {
      return k;
    }
  }
  return confirm_idx;
}

[[nodiscard]] std::size_t find_falling_crossing_index(
    std::span<const float> samples, std::size_t confirm_idx,
    std::size_t min_idx, double threshold) noexcept {
  for (std::size_t k = confirm_idx; k > min_idx; --k) {
    if (static_cast<double>(samples[k - 1U]) >= threshold &&
        static_cast<double>(samples[k]) < threshold) {
      return k;
    }
    if (static_cast<double>(samples[k - 1U]) > threshold &&
        static_cast<double>(samples[k]) <= threshold) {
      return k;
    }
  }
  return confirm_idx;
}

[[nodiscard]] bool determine_initial_state(std::span<const float> samples,
                                           double threshold, double v_lo_arm,
                                           double v_hi_arm) noexcept {
  for (const float s : samples) {
    const auto v = static_cast<double>(s);
    if (v >= v_hi_arm) {
      return true;
    }
    if (v <= v_lo_arm) {
      return false;
    }
  }
  return static_cast<double>(samples[0]) >= threshold;
}

[[nodiscard]] std::vector<DetectedEdge> detect_edges(
    std::span<const float> samples, double threshold, double hysteresis,
    double t_start_ns, double dt_ns) {
  std::vector<DetectedEdge> edges;
  if (samples.size() < 2U) {
    return edges;
  }

  const double half_hyst = 0.5 * hysteresis;
  const double v_lo_arm = threshold - half_hyst;
  const double v_hi_arm = threshold + half_hyst;
  bool state = determine_initial_state(samples, threshold, v_lo_arm, v_hi_arm);
  std::size_t last_confirm_idx = 0U;

  for (std::size_t i = 1U; i < samples.size(); ++i) {
    const auto v = static_cast<double>(samples[i]);
    if (!state) {
      const bool triggered =
          (hysteresis > 0.0) ? (v >= v_hi_arm) : (v >= threshold);
      if (triggered) {
        const std::size_t k =
            find_rising_crossing_index(samples, i, last_confirm_idx, threshold);
        const double t_ns = interpolate_crossing_ns(
            k, static_cast<double>(samples[k - 1U]),
            static_cast<double>(samples[k]), threshold, t_start_ns, dt_ns);
        edges.push_back(
            DetectedEdge{.cross_index = k, .t_ns = t_ns, .rising = true});
        state = true;
        last_confirm_idx = i;
      }
    } else {
      const bool triggered =
          (hysteresis > 0.0) ? (v <= v_lo_arm) : (v < threshold);
      if (triggered) {
        const std::size_t k = find_falling_crossing_index(
            samples, i, last_confirm_idx, threshold);
        const double t_ns = interpolate_crossing_ns(
            k, static_cast<double>(samples[k - 1U]),
            static_cast<double>(samples[k]), threshold, t_start_ns, dt_ns);
        edges.push_back(
            DetectedEdge{.cross_index = k, .t_ns = t_ns, .rising = false});
        state = false;
        last_confirm_idx = i;
      }
    }
  }
  return edges;
}

struct PeriodDutyMetrics {
  std::optional<double> period_ns;
  std::optional<double> frequency_hz;
  std::optional<double> duty_cycle_pct;
};

[[nodiscard]] PeriodDutyMetrics compute_period_duty_for_polarity(
    const std::vector<DetectedEdge>& edges,
    const std::vector<std::size_t>& anchor_pos, bool rising_anchor) {
  PeriodDutyMetrics out;
  if (anchor_pos.size() < 2U) {
    return out;
  }

  const double span =
      edges[anchor_pos.back()].t_ns - edges[anchor_pos.front()].t_ns;
  const double period = span / static_cast<double>(anchor_pos.size() - 1U);
  if (std::isfinite(period) && period > 0.0) {
    out.period_ns = period;
    out.frequency_hz = 1.0e9 / period;
  }

  double duty_sum = 0.0;
  std::size_t duty_count = 0U;
  for (std::size_t i = 0U; i + 1U < anchor_pos.size(); ++i) {
    const std::size_t a0 = anchor_pos[i];
    const std::size_t a1 = anchor_pos[i + 1U];
    const double cycle = edges[a1].t_ns - edges[a0].t_ns;
    const bool has_opposite =
        (a0 + 1U) < a1 && (edges[a0 + 1U].rising != rising_anchor);
    if (cycle > 0.0 && has_opposite) {
      const double high_dur = rising_anchor
                                  ? (edges[a0 + 1U].t_ns - edges[a0].t_ns)
                                  : (edges[a1].t_ns - edges[a0 + 1U].t_ns);
      duty_sum += std::clamp((high_dur / cycle) * 100.0, 0.0, 100.0);
      ++duty_count;
    }
  }
  if (duty_count > 0U) {
    out.duty_cycle_pct = duty_sum / static_cast<double>(duty_count);
  }
  return out;
}

[[nodiscard]] PeriodDutyMetrics compute_period_and_duty(
    const std::vector<DetectedEdge>& edges) {
  std::vector<std::size_t> rising_pos;
  std::vector<std::size_t> falling_pos;
  for (std::size_t i = 0U; i < edges.size(); ++i) {
    if (edges[i].rising) {
      rising_pos.push_back(i);
    } else {
      falling_pos.push_back(i);
    }
  }
  if (rising_pos.size() >= 2U) {
    return compute_period_duty_for_polarity(edges, rising_pos, true);
  }
  return compute_period_duty_for_polarity(edges, falling_pos, false);
}

[[nodiscard]] std::optional<double> find_rising_level_ns(
    std::span<const float> samples, std::size_t cross_idx,
    std::size_t prev_bound, std::size_t next_bound, double level,
    double t_start_ns, double dt_ns) noexcept {
  if (static_cast<double>(samples[cross_idx]) < level) {
    for (std::size_t k = cross_idx + 1U; k <= next_bound; ++k) {
      if (static_cast<double>(samples[k]) >= level) {
        return interpolate_crossing_ns(k, static_cast<double>(samples[k - 1U]),
                                       static_cast<double>(samples[k]), level,
                                       t_start_ns, dt_ns);
      }
    }
    return std::nullopt;
  }
  if (static_cast<double>(samples[cross_idx - 1U]) >= level) {
    for (std::size_t k = cross_idx - 1U; k > prev_bound; --k) {
      if (static_cast<double>(samples[k - 1U]) < level) {
        return interpolate_crossing_ns(k, static_cast<double>(samples[k - 1U]),
                                       static_cast<double>(samples[k]), level,
                                       t_start_ns, dt_ns);
      }
    }
    return std::nullopt;
  }
  return interpolate_crossing_ns(
      cross_idx, static_cast<double>(samples[cross_idx - 1U]),
      static_cast<double>(samples[cross_idx]), level, t_start_ns, dt_ns);
}

[[nodiscard]] std::optional<double> find_falling_level_ns(
    std::span<const float> samples, std::size_t cross_idx,
    std::size_t prev_bound, std::size_t next_bound, double level,
    double t_start_ns, double dt_ns) noexcept {
  if (static_cast<double>(samples[cross_idx]) > level) {
    for (std::size_t k = cross_idx + 1U; k <= next_bound; ++k) {
      if (static_cast<double>(samples[k]) <= level) {
        return interpolate_crossing_ns(k, static_cast<double>(samples[k - 1U]),
                                       static_cast<double>(samples[k]), level,
                                       t_start_ns, dt_ns);
      }
    }
    return std::nullopt;
  }
  if (static_cast<double>(samples[cross_idx - 1U]) <= level) {
    for (std::size_t k = cross_idx - 1U; k > prev_bound; --k) {
      if (static_cast<double>(samples[k - 1U]) > level) {
        return interpolate_crossing_ns(k, static_cast<double>(samples[k - 1U]),
                                       static_cast<double>(samples[k]), level,
                                       t_start_ns, dt_ns);
      }
    }
    return std::nullopt;
  }
  return interpolate_crossing_ns(
      cross_idx, static_cast<double>(samples[cross_idx - 1U]),
      static_cast<double>(samples[cross_idx]), level, t_start_ns, dt_ns);
}

[[nodiscard]] std::optional<double> measure_single_rise_ns(
    std::span<const float> samples, std::size_t cross_idx,
    std::size_t prev_bound, std::size_t next_bound, double v_low_level,
    double v_high_level, double t_start_ns, double dt_ns) noexcept {
  if (cross_idx == 0U || cross_idx >= samples.size() ||
      next_bound >= samples.size() || cross_idx <= prev_bound ||
      cross_idx > next_bound) {
    return std::nullopt;
  }

  const auto t_low =
      find_rising_level_ns(samples, cross_idx, prev_bound, next_bound,
                           v_low_level, t_start_ns, dt_ns);
  const auto t_high =
      find_rising_level_ns(samples, cross_idx, prev_bound, next_bound,
                           v_high_level, t_start_ns, dt_ns);
  if (!t_low.has_value() || !t_high.has_value() || *t_high <= *t_low) {
    return std::nullopt;
  }
  return *t_high - *t_low;
}

[[nodiscard]] std::optional<double> measure_single_fall_ns(
    std::span<const float> samples, std::size_t cross_idx,
    std::size_t prev_bound, std::size_t next_bound, double v_low_level,
    double v_high_level, double t_start_ns, double dt_ns) noexcept {
  if (cross_idx == 0U || cross_idx >= samples.size() ||
      next_bound >= samples.size() || cross_idx <= prev_bound ||
      cross_idx > next_bound) {
    return std::nullopt;
  }

  const auto t_high =
      find_falling_level_ns(samples, cross_idx, prev_bound, next_bound,
                            v_high_level, t_start_ns, dt_ns);
  const auto t_low =
      find_falling_level_ns(samples, cross_idx, prev_bound, next_bound,
                            v_low_level, t_start_ns, dt_ns);
  if (!t_high.has_value() || !t_low.has_value() || *t_low <= *t_high) {
    return std::nullopt;
  }
  return *t_low - *t_high;
}

struct TransitionTimes {
  std::optional<double> rise_time_ns;
  std::optional<double> fall_time_ns;
};

[[nodiscard]] TransitionTimes compute_rise_fall_times(
    std::span<const float> samples, const std::vector<DetectedEdge>& edges,
    const MinMaxVolts& mm, double low_pct, double high_pct, double t_start_ns,
    double dt_ns) noexcept {
  TransitionTimes out;
  if (samples.size() < 2U || edges.empty() || mm.v_pp <= 0.0) {
    return out;
  }

  const double v_low_level = mm.v_min + ((low_pct / 100.0) * mm.v_pp);
  const double v_high_level = mm.v_min + ((high_pct / 100.0) * mm.v_pp);
  if (v_high_level <= v_low_level) {
    return out;
  }

  double rise_sum = 0.0;
  std::size_t rise_count = 0U;
  double fall_sum = 0.0;
  std::size_t fall_count = 0U;

  for (std::size_t i = 0U; i < edges.size(); ++i) {
    const std::size_t prev_bound =
        (i > 0U) ? edges[i - 1U].cross_index : std::size_t{0U};
    const std::size_t next_bound = (i + 1U < edges.size())
                                       ? edges[i + 1U].cross_index
                                       : (samples.size() - 1U);
    if (edges[i].rising) {
      if (const auto rt = measure_single_rise_ns(
              samples, edges[i].cross_index, prev_bound, next_bound,
              v_low_level, v_high_level, t_start_ns, dt_ns);
          rt.has_value()) {
        rise_sum += *rt;
        ++rise_count;
      }
    } else {
      if (const auto ft = measure_single_fall_ns(
              samples, edges[i].cross_index, prev_bound, next_bound,
              v_low_level, v_high_level, t_start_ns, dt_ns);
          ft.has_value()) {
        fall_sum += *ft;
        ++fall_count;
      }
    }
  }

  if (rise_count > 0U) {
    out.rise_time_ns = rise_sum / static_cast<double>(rise_count);
  }
  if (fall_count > 0U) {
    out.fall_time_ns = fall_sum / static_cast<double>(fall_count);
  }
  return out;
}

[[nodiscard]] std::optional<double> compute_delta_t_ns(
    const std::vector<double>& ref_rising, const std::vector<double>& ch_rising,
    const std::optional<double>& period_ns) {
  if (ref_rising.empty() || ch_rising.empty()) {
    return std::nullopt;
  }

  if (period_ns.has_value() && *period_ns > 0.0) {
    const double half_period = 0.5 * (*period_ns);
    double sum_delta = 0.0;
    std::size_t matched = 0U;
    for (const double r : ref_rising) {
      const auto it = std::ranges::lower_bound(ch_rising, r);
      std::optional<double> best_delta;
      if (it != ch_rising.end()) {
        best_delta = *it - r;
      }
      if (it != ch_rising.begin()) {
        const double prev_delta = *std::prev(it) - r;
        if (!best_delta.has_value() ||
            std::abs(prev_delta) < std::abs(*best_delta)) {
          best_delta = prev_delta;
        }
      }
      if (best_delta.has_value() && std::abs(*best_delta) <= half_period) {
        sum_delta += *best_delta;
        ++matched;
      }
    }
    if (matched > 0U) {
      return sum_delta / static_cast<double>(matched);
    }
  }

  const std::size_t pairs = std::min(ref_rising.size(), ch_rising.size());
  double sum_delta = 0.0;
  for (std::size_t i = 0U; i < pairs; ++i) {
    sum_delta += ch_rising[i] - ref_rising[i];
  }
  return sum_delta / static_cast<double>(pairs);
}

struct ReferenceSkewResult {
  std::optional<double> ref_threshold_v;
  std::optional<double> delta_t_ns;
  std::optional<double> phase_deg;
};

[[nodiscard]] ReferenceSkewResult compute_reference_skew(
    std::span<const float> ref_samples, const TimingEdgesParams& params,
    const std::vector<double>& ch_rising_ts,
    const std::optional<double>& period_ns, double t_start_ns, double dt_ns,
    std::vector<std::string>& warnings) {
  ReferenceSkewResult out;
  const MinMaxVolts ref_mm = compute_minmax(ref_samples);
  const double ref_thresh =
      params.ref_threshold_v.value_or(0.5 * (ref_mm.v_min + ref_mm.v_max));
  out.ref_threshold_v = ref_thresh;
  const double ref_hyst = params.hysteresis_v.value_or(
      (ref_mm.v_pp > 0.0) ? (kDefaultHysteresisFraction * ref_mm.v_pp) : 0.0);

  std::vector<double> ref_rising_ts;
  if (ref_samples.size() >= 2U && ref_mm.v_pp > 0.0) {
    for (const auto& e :
         detect_edges(ref_samples, ref_thresh, ref_hyst, t_start_ns, dt_ns)) {
      if (e.rising) {
        ref_rising_ts.push_back(e.t_ns);
      }
    }
  }

  out.delta_t_ns = compute_delta_t_ns(ref_rising_ts, ch_rising_ts, period_ns);
  if (!out.delta_t_ns.has_value()) {
    warnings.emplace_back(
        "Cannot compute delta_t_ns: missing rising edges on primary or "
        "reference channel");
  } else if (period_ns.has_value() && *period_ns > 0.0) {
    out.phase_deg = (*out.delta_t_ns / *period_ns) * 360.0;
  }
  return out;
}

[[nodiscard]] nlohmann::json opt_double_json(const std::optional<double>& val) {
  if (val.has_value() && std::isfinite(*val)) {
    return *val;
  }
  return nullptr;
}

class TimingEdgesPlugin final : public IMeasurementPlugin {
 public:
  [[nodiscard]] PluginDescriptor descriptor() const override {
    return PluginDescriptor{
        .id = std::string(kPluginId),
        .kind = PluginKind::Measurement,
        .version = std::string(kPluginVersion),
        .compiled = true,
        .enabled = false,
        .description =
            "Measures edge counts, frequency, period, duty cycle, rise/fall "
            "times, and optional two-channel phase skew using sub-sample "
            "linear interpolation.",
        .params_schema_json = std::string(kParamsSchemaJson),
    };
  }

  [[nodiscard]] AnalysisResult<MeasurementResult> execute(
      PluginExecutionContext& ctx,
      std::string_view params_json) const override {
    auto params_res = parse_params(params_json);
    if (!params_res.has_value()) {
      return std::unexpected(std::move(params_res.error()));
    }
    const TimingEdgesParams& params = *params_res;

    auto samples_res = ctx.materialize_analog_channel(params.channel);
    if (!samples_res.has_value()) {
      return std::unexpected(std::move(samples_res.error()));
    }
    const auto samples = *samples_res;
    if (samples.empty()) {
      return std::unexpected(
          make_plugin_error(AnalysisErrorCode::PluginExecutionFailed,
                            "Cannot compute timing_edges on empty slice"));
    }

    std::span<const float> ref_samples;
    if (params.reference_channel.has_value()) {
      auto ref_res = ctx.materialize_analog_channel(*params.reference_channel);
      if (!ref_res.has_value()) {
        return std::unexpected(std::move(ref_res.error()));
      }
      ref_samples = *ref_res;
    }

    const MinMaxVolts mm = compute_minmax(samples);
    const double threshold_v =
        params.threshold_v.value_or(0.5 * (mm.v_min + mm.v_max));
    const double hysteresis_v = params.hysteresis_v.value_or(
        (mm.v_pp > 0.0) ? (kDefaultHysteresisFraction * mm.v_pp) : 0.0);
    const auto t_start_ns = static_cast<double>(ctx.slice_t_start_ns());
    const double dt_ns = ctx.sample_interval_ns();

    std::vector<std::string> warnings;
    std::vector<DetectedEdge> edges;
    const bool has_signal = samples.size() >= 2U && mm.v_pp > 0.0;
    if (samples.size() < 2U) {
      warnings.emplace_back(
          "Insufficient samples (< 2) to detect signal edges");
    } else if (mm.v_pp <= 0.0) {
      warnings.emplace_back(
          "Signal is constant (v_pp == 0 V); no edges detected");
    } else {
      edges =
          detect_edges(samples, threshold_v, hysteresis_v, t_start_ns, dt_ns);
    }

    std::vector<double> ch_rising_ts;
    std::uint64_t falling_count = 0;
    for (const auto& edge : edges) {
      if (edge.rising) {
        ch_rising_ts.push_back(edge.t_ns);
      } else {
        ++falling_count;
      }
    }

    const PeriodDutyMetrics pd = compute_period_and_duty(edges);
    const TransitionTimes tt = compute_rise_fall_times(
        samples, edges, mm, params.low_pct, params.high_pct, t_start_ns, dt_ns);
    if (has_signal) {
      if (!pd.period_ns.has_value()) {
        warnings.emplace_back(
            "Insufficient edges (< 2 same-polarity edges) to compute period, "
            "frequency, and duty cycle");
      }
      if (!tt.rise_time_ns.has_value()) {
        warnings.emplace_back("No complete rising edge for rise_time_ns");
      }
      if (!tt.fall_time_ns.has_value()) {
        warnings.emplace_back("No complete falling edge for fall_time_ns");
      }
    }

    ReferenceSkewResult skew;
    nlohmann::json ref_ch_json = nullptr;
    if (params.reference_channel.has_value()) {
      ref_ch_json = std::string(ws::systems::acquisition::analog_channel_name(
          *params.reference_channel));
      skew = compute_reference_skew(ref_samples, params, ch_rising_ts,
                                    pd.period_ns, t_start_ns, dt_ns, warnings);
    }

    const nlohmann::json out{
        {"channel", std::string(ws::systems::acquisition::analog_channel_name(
                        params.channel))},
        {"sample_count", static_cast<std::uint64_t>(samples.size())},
        {"threshold_v", threshold_v},
        {"hysteresis_v", hysteresis_v},
        {"rising_edges", static_cast<std::uint64_t>(ch_rising_ts.size())},
        {"falling_edges", falling_count},
        {"period_ns", opt_double_json(pd.period_ns)},
        {"frequency_hz", opt_double_json(pd.frequency_hz)},
        {"duty_cycle_pct", opt_double_json(pd.duty_cycle_pct)},
        {"low_pct", params.low_pct},
        {"high_pct", params.high_pct},
        {"rise_time_ns", opt_double_json(tt.rise_time_ns)},
        {"fall_time_ns", opt_double_json(tt.fall_time_ns)},
        {"reference_channel", std::move(ref_ch_json)},
        {"ref_threshold_v", opt_double_json(skew.ref_threshold_v)},
        {"delta_t_ns", opt_double_json(skew.delta_t_ns)},
        {"phase_deg", opt_double_json(skew.phase_deg)},
    };

    return MeasurementResult{
        .measurements_json = out.dump(),
        .warnings = std::move(warnings),
    };
  }
};

}  // namespace

[[nodiscard]] std::shared_ptr<const IAnalysisPlugin>
create_timing_edges_plugin() {
  return std::make_shared<TimingEdgesPlugin>();
}

}  // namespace ws::systems::analysis::plugins
