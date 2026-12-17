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
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ws::systems::analysis::plugins {

namespace {

constexpr std::string_view kPluginId = "basic_voltage";
constexpr std::string_view kPluginVersion = "0.1.0";
constexpr std::string_view kParamsSchemaJson =
    R"({"type":"object","additionalProperties":false,"properties":{"channel":{"type":"string","enum":["A","B","C","D"],"default":"A","description":"Analog channel to measure (defaults to A)."}}})";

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

struct BasicVoltageParams {
  std::uint8_t channel = ws::systems::acquisition::kChannelA;
};

[[nodiscard]] AnalysisResult<BasicVoltageParams> parse_params(
    std::string_view params_json) {
  const std::string_view trimmed = trim_ascii(params_json);
  if (trimmed.empty()) {
    return BasicVoltageParams{};
  }

  const nlohmann::json parsed =
      nlohmann::json::parse(trimmed.begin(), trimmed.end(), nullptr, false);
  if (parsed.is_discarded() || !parsed.is_object()) {
    return std::unexpected(
        make_plugin_error(AnalysisErrorCode::InvalidPluginParams,
                          "basic_voltage params must be a valid JSON object"));
  }

  BasicVoltageParams out;
  for (const auto& [key, value] : parsed.items()) {
    if (key != "channel") {
      return std::unexpected(
          make_plugin_error(AnalysisErrorCode::InvalidPluginParams,
                            "Unknown parameter '" + key + "'"));
    }
    if (!value.is_string()) {
      return std::unexpected(
          make_plugin_error(AnalysisErrorCode::InvalidPluginParams,
                            "Parameter 'channel' must be a string (A..D)"));
    }
    const auto parsed_ch = ws::systems::acquisition::parse_analog_channel(
        value.get_ref<const std::string&>());
    if (!parsed_ch.has_value()) {
      return std::unexpected(make_plugin_error(
          AnalysisErrorCode::InvalidPluginParams,
          "Parameter 'channel' must be one of A, B, C, D; got '" +
              value.get_ref<const std::string&>() + "'"));
    }
    out.channel = *parsed_ch;
  }
  return out;
}

struct VoltageStats {
  double v_min = 0.0;
  double v_max = 0.0;
  double v_pp = 0.0;
  double v_mean = 0.0;
  double v_rms = 0.0;
  double v_ac_rms = 0.0;
  std::uint64_t sample_count = 0;
  std::uint64_t clipped_samples = 0;
  bool clipped = false;
};

[[nodiscard]] VoltageStats compute_voltage_stats(
    std::span<const float> samples, std::span<const std::int16_t> raw_samples,
    const ws::systems::acquisition::ChannelScale& scale) noexcept {
  VoltageStats stats;
  stats.sample_count = static_cast<std::uint64_t>(samples.size());

  auto v_min = static_cast<double>(samples[0]);
  double v_max = v_min;
  double sum_v = 0.0;
  double sum_v2 = 0.0;
  for (const float sample : samples) {
    const auto v = static_cast<double>(sample);
    v_min = std::min(v_min, v);
    v_max = std::max(v_max, v);
    sum_v += v;
    sum_v2 += v * v;
  }

  const auto n = static_cast<double>(samples.size());
  const double mean = sum_v / n;
  double sum_ac2 = 0.0;
  for (const float sample : samples) {
    const double diff = static_cast<double>(sample) - mean;
    sum_ac2 += diff * diff;
  }

  std::uint64_t clipped_count = 0;
  for (const std::int16_t raw : raw_samples) {
    if (scale.is_clipped(raw)) {
      ++clipped_count;
    }
  }

  stats.v_min = v_min;
  stats.v_max = v_max;
  stats.v_pp = v_max - v_min;
  stats.v_mean = mean;
  stats.v_rms = std::sqrt(std::max(0.0, sum_v2 / n));
  stats.v_ac_rms = std::sqrt(std::max(0.0, sum_ac2 / n));
  stats.clipped_samples = clipped_count;
  stats.clipped = clipped_count > 0U;
  return stats;
}

class BasicVoltagePlugin final : public IMeasurementPlugin {
 public:
  [[nodiscard]] PluginDescriptor descriptor() const override {
    return PluginDescriptor{
        .id = std::string(kPluginId),
        .kind = PluginKind::Measurement,
        .version = std::string(kPluginVersion),
        .compiled = true,
        .enabled = false,
        .description =
            "Computes min, max, peak-to-peak, mean, RMS, AC-RMS voltage "
            "statistics and ADC clip counts for an analog channel.",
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
    const std::uint8_t ch = params_res->channel;

    auto raw_res = ctx.raw_analog_span(ch);
    if (!raw_res.has_value()) {
      return std::unexpected(std::move(raw_res.error()));
    }
    const auto* scale = ctx.analog_scale(ch);
    if (scale == nullptr) {
      return std::unexpected(
          make_plugin_error(AnalysisErrorCode::MissingInputChannel,
                            "Missing ChannelScale for requested channel"));
    }
    auto samples_res = ctx.materialize_analog_channel(ch);
    if (!samples_res.has_value()) {
      return std::unexpected(std::move(samples_res.error()));
    }

    const auto samples = *samples_res;
    const auto raw_samples = *raw_res;
    if (samples.empty() || raw_samples.size() != samples.size()) {
      return std::unexpected(
          make_plugin_error(AnalysisErrorCode::PluginExecutionFailed,
                            "Cannot compute basic_voltage on empty slice"));
    }

    const VoltageStats stats =
        compute_voltage_stats(samples, raw_samples, *scale);
    const std::string ch_name(
        ws::systems::acquisition::analog_channel_name(ch));

    const nlohmann::json out{
        {"channel", ch_name},       {"sample_count", stats.sample_count},
        {"v_min", stats.v_min},     {"v_max", stats.v_max},
        {"v_pp", stats.v_pp},       {"v_mean", stats.v_mean},
        {"v_rms", stats.v_rms},     {"v_ac_rms", stats.v_ac_rms},
        {"clipped", stats.clipped}, {"clipped_samples", stats.clipped_samples},
    };

    MeasurementResult result;
    result.measurements_json = out.dump();
    if (stats.clipped) {
      result.warnings.push_back("Channel " + ch_name + " clipped on " +
                                std::to_string(stats.clipped_samples) + " of " +
                                std::to_string(stats.sample_count) +
                                " samples; voltage metrics may be inaccurate");
    }
    return result;
  }
};

}  // namespace

[[nodiscard]] std::shared_ptr<const IAnalysisPlugin>
create_basic_voltage_plugin() {
  return std::make_shared<BasicVoltagePlugin>();
}

}  // namespace ws::systems::analysis::plugins
