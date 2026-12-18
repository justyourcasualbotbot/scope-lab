#include <systems/acquisition/acquisition_types.h>
#include <systems/analysis/analysis_types.h>
#include <systems/analysis/plugin_interfaces.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ws::systems::analysis::plugins {

namespace {

constexpr std::string_view kPluginId = "gpio_events";
constexpr std::string_view kPluginVersion = "0.1.0";
constexpr std::size_t kDefaultMaxRleEvents = 1024;
constexpr std::size_t kMinMaxRleEvents = 1;
constexpr std::size_t kMaxMaxRleEvents = 100'000;
constexpr std::string_view kParamsSchemaJson =
    R"({"type":"object","additionalProperties":false,"properties":{"source":{"type":"string","enum":["digital","analog"],"default":"digital","description":"Logic source mode: hardware MSO digital pins or Schmitt-triggered analog channel."},"pins":{"type":"array","items":{"type":"integer","minimum":0,"maximum":15},"minItems":1,"uniqueItems":true,"description":"Digital pins 0..15 to inspect when source is digital (defaults to all enabled MSO ports)."},"channel":{"type":"string","enum":["A","B","C","D"],"description":"Analog channel to Schmitt-trigger (required when source is analog)."},"v_low":{"type":"number","description":"Lower Schmitt threshold in volts (required when source is analog; must be < v_high)."},"v_high":{"type":"number","description":"Upper Schmitt threshold in volts (required when source is analog; must be > v_low)."},"max_rle_events":{"type":"integer","minimum":1,"maximum":100000,"default":1024,"description":"Maximum RLE transitions emitted per channel before truncating with a warning."}}})";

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

enum class GpioSourceMode : std::uint8_t {
  Digital,
  Analog,
};

struct GpioEventsParams {
  GpioSourceMode source = GpioSourceMode::Digital;
  std::optional<std::vector<std::uint8_t>> pins;
  std::optional<std::uint8_t> analog_channel;
  std::optional<double> v_low;
  std::optional<double> v_high;
  std::size_t max_rle_events = kDefaultMaxRleEvents;
};

[[nodiscard]] AnalysisResult<std::uint8_t> parse_single_pin(
    const nlohmann::json& item) {
  if (!item.is_number_integer()) {
    return std::unexpected(
        make_plugin_error(AnalysisErrorCode::InvalidPluginParams,
                          "Parameter 'pins' elements must be integers 0..15"));
  }
  if (item.is_number_unsigned()) {
    const auto uval = item.get<std::uint64_t>();
    if (uval >= ws::systems::acquisition::kDigitalChannelCount) {
      return std::unexpected(
          make_plugin_error(AnalysisErrorCode::InvalidPluginParams,
                            "Digital pin index must be in 0..15"));
    }
    return static_cast<std::uint8_t>(uval);
  }
  const auto sval = item.get<std::int64_t>();
  if (sval < 0 || std::cmp_greater_equal(
                      sval, ws::systems::acquisition::kDigitalChannelCount)) {
    return std::unexpected(
        make_plugin_error(AnalysisErrorCode::InvalidPluginParams,
                          "Digital pin index must be in 0..15"));
  }
  return static_cast<std::uint8_t>(sval);
}

[[nodiscard]] AnalysisResult<std::vector<std::uint8_t>> parse_pins_array(
    const nlohmann::json& val) {
  if (!val.is_array() || val.empty()) {
    return std::unexpected(make_plugin_error(
        AnalysisErrorCode::InvalidPluginParams,
        "Parameter 'pins' must be a non-empty array of integers in 0..15"));
  }

  std::array<bool, ws::systems::acquisition::kDigitalChannelCount> seen{};
  std::vector<std::uint8_t> pins;
  pins.reserve(val.size());
  for (const auto& item : val) {
    auto pin_res = parse_single_pin(item);
    if (!pin_res.has_value()) {
      return std::unexpected(std::move(pin_res.error()));
    }
    const std::uint8_t pin = *pin_res;
    if (seen[pin]) {
      return std::unexpected(make_plugin_error(
          AnalysisErrorCode::InvalidPluginParams,
          "Duplicate pin D" + std::to_string(pin) + " in 'pins'"));
    }
    seen[pin] = true;
    pins.push_back(pin);
  }
  return pins;
}

[[nodiscard]] AnalysisResult<std::size_t> parse_max_rle_events(
    const nlohmann::json& val) {
  if (!val.is_number_integer()) {
    return std::unexpected(
        make_plugin_error(AnalysisErrorCode::InvalidPluginParams,
                          "Parameter 'max_rle_events' must be an integer"));
  }
  if (val.is_number_unsigned()) {
    const auto u = val.get<std::uint64_t>();
    if (u < kMinMaxRleEvents || u > kMaxMaxRleEvents) {
      return std::unexpected(
          make_plugin_error(AnalysisErrorCode::InvalidPluginParams,
                            "Parameter 'max_rle_events' must be in [" +
                                std::to_string(kMinMaxRleEvents) + ", " +
                                std::to_string(kMaxMaxRleEvents) + "]"));
    }
    return static_cast<std::size_t>(u);
  }
  const auto n = val.get<std::int64_t>();
  if (std::cmp_less(n, kMinMaxRleEvents) ||
      std::cmp_greater(n, kMaxMaxRleEvents)) {
    return std::unexpected(
        make_plugin_error(AnalysisErrorCode::InvalidPluginParams,
                          "Parameter 'max_rle_events' must be in [" +
                              std::to_string(kMinMaxRleEvents) + ", " +
                              std::to_string(kMaxMaxRleEvents) + "]"));
  }
  return static_cast<std::size_t>(n);
}

[[nodiscard]] AnalysisResult<double> parse_finite_number(
    const nlohmann::json& val, std::string_view name) {
  if (!val.is_number()) {
    return std::unexpected(make_plugin_error(
        AnalysisErrorCode::InvalidPluginParams,
        "Parameter '" + std::string(name) + "' must be a finite number"));
  }
  const double num = val.get<double>();
  if (!std::isfinite(num)) {
    return std::unexpected(make_plugin_error(
        AnalysisErrorCode::InvalidPluginParams,
        "Parameter '" + std::string(name) + "' must be finite"));
  }
  return num;
}

[[nodiscard]] AnalysisResult<GpioSourceMode> parse_source_mode(
    const nlohmann::json& value) {
  if (!value.is_string()) {
    return std::unexpected(
        make_plugin_error(AnalysisErrorCode::InvalidPluginParams,
                          "Parameter 'source' must be 'digital' or 'analog'"));
  }
  const auto& mode = value.get_ref<const std::string&>();
  if (mode == "digital") {
    return GpioSourceMode::Digital;
  }
  if (mode == "analog") {
    return GpioSourceMode::Analog;
  }
  return std::unexpected(make_plugin_error(
      AnalysisErrorCode::InvalidPluginParams,
      "Parameter 'source' must be 'digital' or 'analog'; got '" + mode + "'"));
}

[[nodiscard]] AnalysisResult<std::uint8_t> parse_analog_channel_param(
    const nlohmann::json& value) {
  if (!value.is_string()) {
    return std::unexpected(
        make_plugin_error(AnalysisErrorCode::InvalidPluginParams,
                          "Parameter 'channel' must be a string (A..D)"));
  }
  const auto ch = ws::systems::acquisition::parse_analog_channel(
      value.get_ref<const std::string&>());
  if (!ch.has_value()) {
    return std::unexpected(
        make_plugin_error(AnalysisErrorCode::InvalidPluginParams,
                          "Parameter 'channel' must be one of A, B, C, D"));
  }
  return *ch;
}

[[nodiscard]] AnalysisResult<void> apply_param_field(
    std::string_view key, const nlohmann::json& value, GpioEventsParams& out) {
  if (key == "source") {
    auto mode = parse_source_mode(value);
    if (!mode.has_value()) {
      return std::unexpected(std::move(mode.error()));
    }
    out.source = *mode;
    return {};
  }
  if (key == "pins") {
    auto pins_res = parse_pins_array(value);
    if (!pins_res.has_value()) {
      return std::unexpected(std::move(pins_res.error()));
    }
    out.pins = std::move(*pins_res);
    return {};
  }
  if (key == "channel") {
    auto ch = parse_analog_channel_param(value);
    if (!ch.has_value()) {
      return std::unexpected(std::move(ch.error()));
    }
    out.analog_channel = *ch;
    return {};
  }
  if (key == "v_low" || key == "v_high") {
    auto v = parse_finite_number(value, key);
    if (!v.has_value()) {
      return std::unexpected(std::move(v.error()));
    }
    if (key == "v_low") {
      out.v_low = *v;
    } else {
      out.v_high = *v;
    }
    return {};
  }
  if (key == "max_rle_events") {
    auto cap = parse_max_rle_events(value);
    if (!cap.has_value()) {
      return std::unexpected(std::move(cap.error()));
    }
    out.max_rle_events = *cap;
    return {};
  }
  return std::unexpected(
      make_plugin_error(AnalysisErrorCode::InvalidPluginParams,
                        "Unknown parameter '" + std::string(key) + "'"));
}

[[nodiscard]] AnalysisResult<GpioEventsParams> validate_mode_constraints(
    GpioEventsParams out) {
  if (out.source == GpioSourceMode::Digital) {
    if (out.analog_channel.has_value() || out.v_low.has_value() ||
        out.v_high.has_value()) {
      return std::unexpected(make_plugin_error(
          AnalysisErrorCode::InvalidPluginParams,
          "Parameters 'channel', 'v_low', and 'v_high' are only valid when "
          "source is 'analog'"));
    }
    return out;
  }

  if (out.pins.has_value()) {
    return std::unexpected(make_plugin_error(
        AnalysisErrorCode::InvalidPluginParams,
        "Parameter 'pins' is only valid when source is 'digital'"));
  }
  if (!out.analog_channel.has_value() || !out.v_low.has_value() ||
      !out.v_high.has_value()) {
    return std::unexpected(make_plugin_error(
        AnalysisErrorCode::InvalidPluginParams,
        "Analog mode requires 'channel', 'v_low', and 'v_high'"));
  }
  if (!(*out.v_low < *out.v_high)) {
    return std::unexpected(make_plugin_error(
        AnalysisErrorCode::InvalidPluginParams,
        "Analog Schmitt thresholds require finite v_low < v_high"));
  }
  return out;
}

[[nodiscard]] AnalysisResult<GpioEventsParams> parse_params(
    std::string_view params_json) {
  const std::string_view trimmed = trim_ascii(params_json);
  if (trimmed.empty()) {
    return GpioEventsParams{};
  }

  const nlohmann::json parsed =
      nlohmann::json::parse(trimmed.begin(), trimmed.end(), nullptr, false);
  if (parsed.is_discarded() || !parsed.is_object()) {
    return std::unexpected(
        make_plugin_error(AnalysisErrorCode::InvalidPluginParams,
                          "gpio_events params must be a valid JSON object"));
  }

  GpioEventsParams out;
  for (const auto& [key, value] : parsed.items()) {
    if (auto r = apply_param_field(key, value, out); !r.has_value()) {
      return std::unexpected(std::move(r.error()));
    }
  }
  return validate_mode_constraints(std::move(out));
}

struct RleEntry {
  std::int64_t timestamp_ns = 0;
  bool level = false;
};

struct ChannelLogicSummary {
  bool initial_level = false;
  bool final_level = false;
  std::uint64_t rising_edges = 0;
  std::uint64_t falling_edges = 0;
  std::uint64_t total_edges = 0;
  std::optional<double> min_high_pulse_ns;
  std::optional<double> max_high_pulse_ns;
  std::optional<double> min_low_pulse_ns;
  std::optional<double> max_low_pulse_ns;
  double duty_cycle_pct = 0.0;
  bool rle_truncated = false;
  std::size_t total_rle_events = 0;
  std::vector<RleEntry> rle_summary;
};

void update_min_max(std::optional<double>& lo, std::optional<double>& hi,
                    double val) noexcept {
  lo = lo.has_value() ? std::min(*lo, val) : val;
  hi = hi.has_value() ? std::max(*hi, val) : val;
}

void record_pulse_width(ChannelLogicSummary& out, bool prev_rising,
                        bool cur_rising, double dur_ns) noexcept {
  if (prev_rising && !cur_rising) {
    update_min_max(out.min_high_pulse_ns, out.max_high_pulse_ns, dur_ns);
  } else if (!prev_rising && cur_rising) {
    update_min_max(out.min_low_pulse_ns, out.max_low_pulse_ns, dur_ns);
  }
}

[[nodiscard]] ChannelLogicSummary summarize_logic_source(
    const PluginLogicSource& src, std::int64_t slice_t_start_ns,
    double sample_interval_ns, std::size_t max_rle_events) {
  ChannelLogicSummary out;
  const std::size_t count = src.sample_count();
  out.initial_level = src.initial_level();
  out.final_level = out.initial_level;
  if (count == 0U) {
    return out;
  }

  out.rle_summary.reserve(std::min<std::size_t>(max_rle_events, 64U));
  out.total_rle_events = 1U;
  if (max_rle_events >= 1U) {
    out.rle_summary.push_back(
        RleEntry{.timestamp_ns = slice_t_start_ns, .level = out.initial_level});
  } else {
    out.rle_truncated = true;
  }

  bool state = out.initial_level;
  std::size_t prev_state_idx = 0U;
  std::size_t high_samples = 0U;
  bool has_prev_edge = false;
  std::size_t prev_edge_idx = 0U;
  bool prev_edge_rising = false;

  src.for_each_edge([&](const LogicEdge& edge) {
    if (state) {
      high_samples += (edge.sample_index - prev_state_idx);
    }
    if (edge.rising) {
      ++out.rising_edges;
    } else {
      ++out.falling_edges;
    }
    ++out.total_edges;

    if (has_prev_edge) {
      const double dur_ns =
          static_cast<double>(edge.sample_index - prev_edge_idx) *
          sample_interval_ns;
      record_pulse_width(out, prev_edge_rising, edge.rising, dur_ns);
    }

    ++out.total_rle_events;
    if (out.rle_summary.size() < max_rle_events) {
      out.rle_summary.push_back(
          RleEntry{.timestamp_ns = edge.timestamp_ns, .level = edge.rising});
    } else {
      out.rle_truncated = true;
    }

    has_prev_edge = true;
    prev_edge_idx = edge.sample_index;
    prev_edge_rising = edge.rising;
    state = edge.rising;
    prev_state_idx = edge.sample_index;
  });

  if (state) {
    high_samples += (count - prev_state_idx);
  }
  out.final_level = state;
  out.duty_cycle_pct =
      (100.0 * static_cast<double>(high_samples)) / static_cast<double>(count);
  return out;
}

[[nodiscard]] nlohmann::json opt_double_json(const std::optional<double>& val) {
  if (val.has_value() && std::isfinite(*val)) {
    return *val;
  }
  return nullptr;
}

[[nodiscard]] nlohmann::json build_channel_json(const ChannelLogicSummary& sum,
                                                nlohmann::json base) {
  nlohmann::json rle_arr = nlohmann::json::array();
  for (const auto& ev : sum.rle_summary) {
    rle_arr.push_back(
        nlohmann::json{{"timestamp_ns", ev.timestamp_ns}, {"level", ev.level}});
  }
  base["initial_level"] = sum.initial_level;
  base["final_level"] = sum.final_level;
  base["rising_edges"] = sum.rising_edges;
  base["falling_edges"] = sum.falling_edges;
  base["total_edges"] = sum.total_edges;
  base["min_high_pulse_ns"] = opt_double_json(sum.min_high_pulse_ns);
  base["max_high_pulse_ns"] = opt_double_json(sum.max_high_pulse_ns);
  base["min_low_pulse_ns"] = opt_double_json(sum.min_low_pulse_ns);
  base["max_low_pulse_ns"] = opt_double_json(sum.max_low_pulse_ns);
  base["duty_cycle_pct"] = sum.duty_cycle_pct;
  base["rle_truncated"] = sum.rle_truncated;
  base["rle_summary"] = std::move(rle_arr);
  return base;
}

[[nodiscard]] AnalysisResult<std::vector<std::uint8_t>> resolve_default_pins(
    const PluginExecutionContext& ctx) {
  std::vector<std::uint8_t> pins;
  if (ctx.has_digital_port(ws::systems::acquisition::kDigitalPort0)) {
    for (std::uint8_t p = 0; p < ws::systems::acquisition::kDigitalPinsPerPort;
         ++p) {
      pins.push_back(p);
    }
  }
  if (ctx.has_digital_port(ws::systems::acquisition::kDigitalPort1)) {
    for (std::uint8_t p = 0; p < ws::systems::acquisition::kDigitalPinsPerPort;
         ++p) {
      pins.push_back(static_cast<std::uint8_t>(
          p + ws::systems::acquisition::kDigitalPinsPerPort));
    }
  }
  if (pins.empty()) {
    return std::unexpected(make_plugin_error(
        AnalysisErrorCode::MissingInputChannel,
        "No digital MSO ports (PORT0/PORT1) are present in capture"));
  }
  return pins;
}

[[nodiscard]] AnalysisResult<void> execute_digital_mode(
    const PluginExecutionContext& ctx, const GpioEventsParams& params,
    nlohmann::json& channels_arr, std::vector<std::string>& warnings) {
  std::vector<std::uint8_t> pins;
  if (params.pins.has_value()) {
    pins = *params.pins;
  } else {
    auto default_pins = resolve_default_pins(ctx);
    if (!default_pins.has_value()) {
      return std::unexpected(std::move(default_pins.error()));
    }
    pins = std::move(*default_pins);
  }

  for (const std::uint8_t pin : pins) {
    auto src_res =
        ctx.make_logic_source(ws::systems::acquisition::LogicSourceSpec{
            .kind = ws::systems::acquisition::LogicSourceKind::DigitalPin,
            .digital_pin = pin,
        });
    if (!src_res.has_value()) {
      return std::unexpected(std::move(src_res.error()));
    }

    const ChannelLogicSummary sum =
        summarize_logic_source(*src_res, ctx.slice_t_start_ns(),
                               ctx.sample_interval_ns(), params.max_rle_events);
    const std::string pin_name = "D" + std::to_string(pin);
    if (sum.rle_truncated) {
      warnings.push_back(
          "RLE summary for " + pin_name + " truncated to max_rle_events (" +
          std::to_string(params.max_rle_events) +
          "); total events: " + std::to_string(sum.total_rle_events));
    }
    channels_arr.push_back(build_channel_json(
        sum, nlohmann::json{{"name", pin_name}, {"pin", pin}}));
  }
  return {};
}

[[nodiscard]] AnalysisResult<void> execute_analog_mode(
    const PluginExecutionContext& ctx, const GpioEventsParams& params,
    nlohmann::json& channels_arr, std::vector<std::string>& warnings) {
  if (!params.analog_channel.has_value() || !params.v_low.has_value() ||
      !params.v_high.has_value()) {
    return std::unexpected(make_plugin_error(
        AnalysisErrorCode::InvalidPluginParams,
        "Analog mode requires 'channel', 'v_low', and 'v_high'"));
  }
  const std::uint8_t ch = *params.analog_channel;
  const double v_low = *params.v_low;
  const double v_high = *params.v_high;

  auto src_res =
      ctx.make_logic_source(ws::systems::acquisition::LogicSourceSpec{
          .kind = ws::systems::acquisition::LogicSourceKind::AnalogSchmitt,
          .analog_channel = ch,
          .v_low = v_low,
          .v_high = v_high,
      });
  if (!src_res.has_value()) {
    return std::unexpected(std::move(src_res.error()));
  }

  const ChannelLogicSummary sum =
      summarize_logic_source(*src_res, ctx.slice_t_start_ns(),
                             ctx.sample_interval_ns(), params.max_rle_events);
  const std::string ch_name(ws::systems::acquisition::analog_channel_name(ch));
  if (sum.rle_truncated) {
    warnings.push_back(
        "RLE summary for channel " + ch_name +
        " truncated to max_rle_events (" +
        std::to_string(params.max_rle_events) +
        "); total events: " + std::to_string(sum.total_rle_events));
  }
  channels_arr.push_back(
      build_channel_json(sum, nlohmann::json{{"name", ch_name},
                                             {"channel", ch_name},
                                             {"v_low", v_low},
                                             {"v_high", v_high}}));
  return {};
}

class GpioEventsPlugin final : public IMeasurementPlugin {
 public:
  [[nodiscard]] PluginDescriptor descriptor() const override {
    return PluginDescriptor{
        .id = std::string(kPluginId),
        .kind = PluginKind::Measurement,
        .version = std::string(kPluginVersion),
        .compiled = true,
        .enabled = false,
        .description =
            "Detects edge counts, pulse widths, duty cycle, and compact RLE "
            "transitions across MSO digital pins (D0..D15) or a "
            "Schmitt-triggered analog channel.",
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
    const GpioEventsParams& params = *params_res;

    if (ctx.slice_sample_count() == 0U) {
      return std::unexpected(
          make_plugin_error(AnalysisErrorCode::PluginExecutionFailed,
                            "Cannot compute gpio_events on empty slice"));
    }

    nlohmann::json channels_arr = nlohmann::json::array();
    std::vector<std::string> warnings;
    auto run_res =
        (params.source == GpioSourceMode::Digital)
            ? execute_digital_mode(ctx, params, channels_arr, warnings)
            : execute_analog_mode(ctx, params, channels_arr, warnings);
    if (!run_res.has_value()) {
      return std::unexpected(std::move(run_res.error()));
    }

    const nlohmann::json out{
        {"source",
         params.source == GpioSourceMode::Digital ? "digital" : "analog"},
        {"sample_count", static_cast<std::uint64_t>(ctx.slice_sample_count())},
        {"max_rle_events", static_cast<std::uint64_t>(params.max_rle_events)},
        {"channels", std::move(channels_arr)},
    };

    return MeasurementResult{
        .measurements_json = out.dump(),
        .warnings = std::move(warnings),
    };
  }
};

}  // namespace

[[nodiscard]] std::shared_ptr<const IAnalysisPlugin>
create_gpio_events_plugin() {
  return std::make_shared<GpioEventsPlugin>();
}

}  // namespace ws::systems::analysis::plugins
