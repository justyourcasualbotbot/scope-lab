#include <systems/acquisition/acquisition_types.h>
#include <systems/analysis/analysis_system.h>
#include <systems/config/config_types.h>
#include <ws/config/config_loader.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <expected>
#include <filesystem>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "details/systems/analysis/float_scratch.h"
#include "details/systems/analysis/plugin_registry.h"

namespace ws::systems::analysis {
namespace {

constexpr std::string_view kSystemName = "analysis";
constexpr std::string_view kSystemVersion = "0.1.0";
constexpr std::size_t kControlEndpointCapacity = 64;
constexpr std::int64_t kMinMaxDecodedFrames = 1;
constexpr std::int64_t kMaxMaxDecodedFrames = 1'000'000;
constexpr std::chrono::milliseconds kCaptureViewTimeout{5000};

[[nodiscard]] AnalysisError make_analysis_error(AnalysisErrorCode code,
                                                std::string message) {
  return ws::make_error(code, std::move(message), std::string(kSystemName));
}

[[nodiscard]] AnalyzeError make_upstream_acquisition_error(
    AnalysisErrorCode fallback_code, std::string_view acq_code,
    std::string message,
    std::optional<std::string> source = std::optional<std::string>("analysis"),
    std::vector<std::string> context = {}) {
  return AnalyzeError{
      .error = ws::make_error(fallback_code, std::move(message),
                              std::move(source), std::move(context)),
      .upstream_domain = std::string("acquisition"),
      .upstream_code = std::string(acq_code),
  };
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

[[nodiscard]] double effective_sample_interval_ns(
    double interval_ns, double sample_rate_hz) noexcept {
  if (std::isfinite(interval_ns) && interval_ns > 0.0) {
    return interval_ns;
  }
  if (std::isfinite(sample_rate_hz) && sample_rate_hz > 0.0) {
    return 1.0e9 / sample_rate_hz;
  }
  return 0.0;
}

[[nodiscard]] ws::ConfigResult<nlohmann::json> parse_json_object_string(
    std::string_view text, std::string_view source) {
  const std::string_view trimmed = trim_ascii(text);
  if (trimmed.empty()) {
    return nlohmann::json::object();
  }
  try {
    nlohmann::json parsed = nlohmann::json::parse(trimmed);
    if (!parsed.is_object()) {
      return ws::unexpected_error(
          ws::ConfigErrorCode::TypeMismatch,
          "Analysis override payload must be a JSON object",
          std::string(source));
    }
    return parsed;
  } catch (const nlohmann::json::exception& ex) {
    return ws::unexpected_error(
        ws::ConfigErrorCode::ParseError,
        std::string("Failed to parse analysis overrides JSON: ") + ex.what(),
        std::string(source));
  }
}

[[nodiscard]] ws::ConfigResult<nlohmann::json> extract_tier1_values(
    const nlohmann::json& doc, std::string_view source) {
  if (!doc.is_object()) {
    return ws::unexpected_error(ws::ConfigErrorCode::TypeMismatch,
                                "Analysis config root must be a JSON object",
                                std::string(source));
  }
  if (const auto it = doc.find("values"); it != doc.end()) {
    if (!it->is_object()) {
      return ws::unexpected_error(
          ws::ConfigErrorCode::TypeMismatch,
          "Analysis config 'values' section must be a JSON object",
          std::string(source));
    }
    return *it;
  }
  return doc;
}

[[nodiscard]] ws::ConfigResult<ws::Config> load_merged_analysis_config(
    const ws::ConfigSchema& schema, const std::filesystem::path& config_path,
    std::string_view tier1_overrides_json,
    std::string_view user_overrides_json) {
  auto doc_res = ws::load_json(config_path);
  if (!doc_res.has_value()) {
    return std::unexpected(std::move(doc_res.error()));
  }
  auto values_res = extract_tier1_values(*doc_res, config_path.string());
  if (!values_res.has_value()) {
    return std::unexpected(std::move(values_res.error()));
  }
  auto tier1_obj_res = parse_json_object_string(tier1_overrides_json,
                                                "tier1:overrides:analysis");
  if (!tier1_obj_res.has_value()) {
    return std::unexpected(std::move(tier1_obj_res.error()));
  }
  const nlohmann::json merged_tier1 =
      tier1_obj_res->empty() ? *values_res
                             : ws::deep_merge(*values_res, *tier1_obj_res);

  auto user_obj_res =
      parse_json_object_string(user_overrides_json, "tier3:user:analysis");
  if (!user_obj_res.has_value()) {
    return std::unexpected(std::move(user_obj_res.error()));
  }
  std::optional<nlohmann::json> user_opt = std::nullopt;
  if (!user_obj_res->empty()) {
    user_opt = std::optional<nlohmann::json>{std::in_place, *user_obj_res};
  }
  return ws::load_from_json(
      schema, std::optional<nlohmann::json>{std::in_place, merged_tier1},
      user_opt);
}

[[nodiscard]] std::optional<std::string> validate_enabled_plugins_array(
    const nlohmann::json& val) {
  if (!val.is_array()) {
    return std::string("enabled_plugins must be an array of strings");
  }
  for (const auto& item : val) {
    if (!item.is_string() || item.get_ref<const std::string&>().empty()) {
      return std::string("enabled_plugins entries must be non-empty strings");
    }
  }
  return std::nullopt;
}

[[nodiscard]] std::optional<std::string> validate_max_decoded_frames(
    const nlohmann::json& val) {
  const auto n = val.get<std::int64_t>();
  if (n >= kMinMaxDecodedFrames && n <= kMaxMaxDecodedFrames) {
    return std::nullopt;
  }
  return "max_decoded_frames_per_call must be between " +
         std::to_string(kMinMaxDecodedFrames) + " and " +
         std::to_string(kMaxMaxDecodedFrames);
}

[[nodiscard]] ws::ConfigSchema make_analysis_schema() {
  ws::ConfigSchema schema;
  schema.add_field(ws::FieldSpec{
      .key = "enabled_plugins",
      .type = ws::ValueType::Array,
      .default_value = nlohmann::json::array(
          {"basic_voltage", "timing_edges", "gpio_events", "diff_channel",
           "decode_uart", "decode_spi", "decode_can"}),
      .user_whitelisted = true,
      .requires_restart = false,
      .validator = &validate_enabled_plugins_array,
  });
  schema.add_field(ws::FieldSpec{
      .key = "max_decoded_frames_per_call",
      .type = ws::ValueType::Int,
      .default_value = 10000,
      .user_whitelisted = true,
      .requires_restart = false,
      .validator = &validate_max_decoded_frames,
  });
  return schema;
}

[[nodiscard]] AnalysisSystemSettings extract_settings(const ws::Config& cfg) {
  AnalysisSystemSettings out;
  if (const auto arr = cfg.get_array("enabled_plugins"); arr.has_value()) {
    out.enabled_plugins.clear();
    out.enabled_plugins.reserve(arr->size());
    for (const auto& item : *arr) {
      if (item.is_string()) {
        out.enabled_plugins.push_back(item.get<std::string>());
      }
    }
  }
  if (const auto v = cfg.get_int("max_decoded_frames_per_call");
      v.has_value()) {
    out.max_decoded_frames_per_call = static_cast<std::uint32_t>(*v);
  }
  return out;
}

[[nodiscard]] std::string extract_error_field_path(
    std::string_view system_name, const ws::ConfigError& error) {
  if (error.message.has_value()) {
    constexpr std::string_view kKeyPrefix = "key '";
    const auto pos = error.message->find(kKeyPrefix);
    if (pos != std::string::npos) {
      const auto start = pos + kKeyPrefix.size();
      const auto end = error.message->find('\'', start);
      if (end != std::string::npos && end > start) {
        std::string path(system_name);
        path.push_back('.');
        path.append(error.message->substr(start, end - start));
        return path;
      }
    }
  }
  return std::string(system_name);
}

void discard_stop_drain(const std::shared_ptr<ws::Endpoint>& endpoint) {
  if (!endpoint) {
    return;
  }
  const auto res = endpoint->stop_and_drain();
  if (!res.has_value()) {
    (void)res.error().code;
  }
}

struct HotConfigRejection {
  std::string field_path;
  std::string reason;
};

[[nodiscard]] std::optional<std::int64_t> parse_json_int(
    std::string_view raw_json) {
  try {
    const nlohmann::json parsed = nlohmann::json::parse(raw_json);
    if (parsed.is_number_integer()) {
      return parsed.get<std::int64_t>();
    }
  } catch (const nlohmann::json::exception&) {
    return std::nullopt;
  }
  return std::nullopt;
}

[[nodiscard]] std::optional<std::vector<std::string>>
parse_json_non_empty_string_array(std::string_view raw_json) {
  try {
    const nlohmann::json parsed = nlohmann::json::parse(raw_json);
    if (!parsed.is_array()) {
      return std::nullopt;
    }
    std::vector<std::string> out;
    out.reserve(parsed.size());
    for (const auto& item : parsed) {
      if (!item.is_string()) {
        return std::nullopt;
      }
      const auto& str = item.get_ref<const std::string&>();
      if (str.empty()) {
        return std::nullopt;
      }
      out.push_back(str);
    }
    return out;
  } catch (const nlohmann::json::exception&) {
    return std::nullopt;
  }
}

[[nodiscard]] std::optional<HotConfigRejection> apply_hot_config_diff_item(
    const ws::systems::config::ConfigFieldDiff& diff,
    AnalysisSystemSettings& next, bool& changed) {
  if (diff.requires_restart) {
    return std::nullopt;
  }

  auto make_reject = [&](std::string reason) -> HotConfigRejection {
    return HotConfigRejection{
        .field_path = std::string(kSystemName) + "." + diff.field_path,
        .reason = std::move(reason),
    };
  };

  if (diff.field_path == "enabled_plugins") {
    auto parsed = parse_json_non_empty_string_array(diff.new_value_json);
    if (!parsed.has_value()) {
      return make_reject(
          "enabled_plugins must be an array of non-empty strings");
    }
    next.enabled_plugins = std::move(*parsed);
    changed = true;
    return std::nullopt;
  }

  if (diff.field_path == "max_decoded_frames_per_call") {
    const auto parsed = parse_json_int(diff.new_value_json);
    if (!parsed.has_value()) {
      return make_reject("max_decoded_frames_per_call must be an integer");
    }
    if (*parsed < kMinMaxDecodedFrames || *parsed > kMaxMaxDecodedFrames) {
      return make_reject("max_decoded_frames_per_call must be between " +
                         std::to_string(kMinMaxDecodedFrames) + " and " +
                         std::to_string(kMaxMaxDecodedFrames));
    }
    next.max_decoded_frames_per_call = static_cast<std::uint32_t>(*parsed);
    changed = true;
    return std::nullopt;
  }

  return make_reject("Unsupported hot-reload field '" + diff.field_path + "'");
}

[[nodiscard]] AnalysisResult<std::string> normalize_params_json(
    std::string_view raw_params) {
  const std::string_view trimmed = trim_ascii(raw_params);
  if (trimmed.empty()) {
    return std::string("{}");
  }
  try {
    const nlohmann::json parsed = nlohmann::json::parse(trimmed);
    if (!parsed.is_object()) {
      return std::unexpected(
          make_analysis_error(AnalysisErrorCode::InvalidPluginParams,
                              "Plugin params_json must be a JSON object"));
    }
    return parsed.dump();
  } catch (const nlohmann::json::exception& ex) {
    return std::unexpected(make_analysis_error(
        AnalysisErrorCode::InvalidPluginParams,
        std::string("Invalid plugin params_json syntax: ") + ex.what()));
  }
}

[[nodiscard]] AnalyzeError translate_acquisition_error(
    const ws::systems::acquisition::AcquisitionError& acq_err) {
  using ws::systems::acquisition::AcquisitionErrorCode;

  AnalysisErrorCode fallback_code = AnalysisErrorCode::PluginExecutionFailed;
  switch (acq_err.code) {
    case AcquisitionErrorCode::QueueFull:
      fallback_code = AnalysisErrorCode::QueueFull;
      break;
    case AcquisitionErrorCode::InvalidCaptureId:
    case AcquisitionErrorCode::InvalidViewport:
      fallback_code = AnalysisErrorCode::InvalidPluginParams;
      break;
    case AcquisitionErrorCode::InvalidChannel:
      fallback_code = AnalysisErrorCode::MissingInputChannel;
      break;
    case AcquisitionErrorCode::SampleLimitExceeded:
    case AcquisitionErrorCode::TimeoutOutOfRange:
    case AcquisitionErrorCode::NoFreeSlab:
    case AcquisitionErrorCode::CaptureNotFound:
    case AcquisitionErrorCode::PersistenceFailed:
      fallback_code = AnalysisErrorCode::PluginExecutionFailed;
      break;
  }

  const auto source =
      (acq_err.source.has_value() && !acq_err.source->empty())
          ? acq_err.source
          : std::optional<std::string>(std::string("acquisition"));
  return AnalyzeError{
      .error = ws::make_error(fallback_code, acq_err.message, source,
                              acq_err.context),
      .upstream_domain = std::string("acquisition"),
      .upstream_code =
          std::string(ws::systems::acquisition::to_string(acq_err.code)),
  };
}

[[nodiscard]] AnalyzeError translate_bus_view_error(
    const ws::BusError& bus_err) {
  const auto source = (bus_err.source.has_value() && !bus_err.source->empty())
                          ? bus_err.source
                          : std::optional<std::string>(std::string("bus"));
  const AnalysisErrorCode fallback =
      (bus_err.code == ws::BusErrorCode::QueueFull)
          ? AnalysisErrorCode::QueueFull
          : AnalysisErrorCode::PluginExecutionFailed;
  return AnalyzeError{
      .error =
          ws::make_error(fallback, bus_err.message, source, bus_err.context),
      .upstream_domain = std::string("bus"),
      .upstream_code = std::string(ws::to_string(bus_err.code)),
  };
}

struct SampleSliceBounds {
  std::size_t i_start = 0;
  std::size_t i_end = 0;
  std::int64_t t_start_ns = 0;
  std::int64_t t_end_ns = 0;
  double dt_ns = 1.0;
};

[[nodiscard]] AnalyzeOutcome<SampleSliceBounds> resolve_sample_slice_bounds(
    const ws::systems::acquisition::SampleMetadata& meta,
    std::optional<std::int64_t> req_t_start_ns,
    std::optional<std::int64_t> req_t_end_ns) {
  if (meta.num_samples == 0U) {
    return std::unexpected(make_upstream_acquisition_error(
        AnalysisErrorCode::InvalidPluginParams, "InvalidViewport",
        "Capture contains 0 samples"));
  }

  const auto n = static_cast<std::size_t>(meta.num_samples);
  const double dt = effective_sample_interval_ns(meta.sample_interval_ns,
                                                 meta.sample_rate_hz);

  if (!req_t_start_ns.has_value() && !req_t_end_ns.has_value()) {
    return SampleSliceBounds{
        .i_start = 0U,
        .i_end = n,
        .t_start_ns = meta.t_start_ns,
        .t_end_ns = meta.t_end_ns,
        .dt_ns = dt > 0.0 ? dt : 1.0,
    };
  }

  const std::int64_t t_start = req_t_start_ns.value_or(meta.t_start_ns);
  const std::int64_t t_end = req_t_end_ns.value_or(meta.t_end_ns);
  if (t_start >= t_end) {
    return std::unexpected(make_upstream_acquisition_error(
        AnalysisErrorCode::InvalidPluginParams, "InvalidViewport",
        "Viewport requires t_start_ns < t_end_ns"));
  }

  if (n == 1U) {
    if (t_end < meta.t_start_ns || t_start > meta.t_start_ns) {
      return std::unexpected(make_upstream_acquisition_error(
          AnalysisErrorCode::InvalidPluginParams, "InvalidViewport",
          "Viewport does not overlap capture time range"));
    }
    return SampleSliceBounds{
        .i_start = 0U,
        .i_end = 1U,
        .t_start_ns = meta.t_start_ns,
        .t_end_ns = meta.t_start_ns,
        .dt_ns = dt > 0.0 ? dt : 1.0,
    };
  }

  if (!std::isfinite(dt) || dt <= 0.0) {
    return std::unexpected(make_upstream_acquisition_error(
        AnalysisErrorCode::InvalidPluginParams, "InvalidViewport",
        "Capture metadata has invalid sample_interval_ns"));
  }

  if (t_end < meta.t_start_ns || t_start > meta.t_end_ns) {
    return std::unexpected(make_upstream_acquisition_error(
        AnalysisErrorCode::InvalidPluginParams, "InvalidViewport",
        "Viewport does not overlap capture time range"));
  }

  // Cast both operands to double BEFORE subtracting so extreme client bounds
  // (e.g. INT64_MIN / INT64_MAX with negative pre-trigger t_start_ns) never
  // trigger signed int64_t overflow UB.
  const double start_f = std::floor(
      (static_cast<double>(t_start) - static_cast<double>(meta.t_start_ns)) /
      dt);
  const double end_f = std::ceil(
      (static_cast<double>(t_end) - static_cast<double>(meta.t_start_ns)) / dt);

  const auto max_idx = static_cast<double>(n - 1U);
  const auto i_start =
      static_cast<std::size_t>(std::clamp(start_f, 0.0, max_idx));
  const auto i_end_incl =
      static_cast<std::size_t>(std::clamp(end_f, 0.0, max_idx));
  const std::size_t i_end = i_end_incl + 1U;
  if (i_start >= i_end || i_end > n) {
    return std::unexpected(make_upstream_acquisition_error(
        AnalysisErrorCode::InvalidPluginParams, "InvalidViewport",
        "Viewport maps to an empty sample range"));
  }

  const std::int64_t eff_t_start =
      meta.t_start_ns + std::llround(static_cast<double>(i_start) * dt);
  const std::int64_t eff_t_end =
      meta.t_start_ns + std::llround(static_cast<double>(i_end - 1U) * dt);
  return SampleSliceBounds{
      .i_start = i_start,
      .i_end = i_end,
      .t_start_ns = eff_t_start,
      .t_end_ns = eff_t_end,
      .dt_ns = dt,
  };
}

[[nodiscard]] AnalyzeOutcome<AnalyzeResult> invoke_plugin_by_kind(
    const IAnalysisPlugin& plugin, const PluginDescriptor& desc,
    PluginExecutionContext& ctx, std::string_view capture_id,
    std::string_view params_json, std::size_t max_decoded_frames) {
  AnalyzeResult out;
  out.capture_id = std::string(capture_id);
  out.plugin = desc.id;
  out.kind = desc.kind;

  const auto t0 = std::chrono::steady_clock::now();
  try {
    switch (desc.kind) {
      case PluginKind::Measurement: {
        const auto* meas = dynamic_cast<const IMeasurementPlugin*>(&plugin);
        if (meas == nullptr) {
          return std::unexpected(AnalyzeError::from_analysis(
              make_analysis_error(AnalysisErrorCode::PluginExecutionFailed,
                                  "Plugin '" + desc.id +
                                      "' declares kind=measurement but does "
                                      "not implement IMeasurementPlugin")));
        }
        auto res = meas->execute(ctx, params_json);
        if (!res.has_value()) {
          return std::unexpected(
              AnalyzeError::from_analysis(std::move(res.error())));
        }
        out.measurements_json = res->measurements_json.empty()
                                    ? std::string("{}")
                                    : std::move(res->measurements_json);
        out.warnings = std::move(res->warnings);
        break;
      }
      case PluginKind::Math: {
        const auto* math = dynamic_cast<const IMathPlugin*>(&plugin);
        if (math == nullptr) {
          return std::unexpected(AnalyzeError::from_analysis(
              make_analysis_error(AnalysisErrorCode::PluginExecutionFailed,
                                  "Plugin '" + desc.id +
                                      "' declares kind=math but does not "
                                      "implement IMathPlugin")));
        }
        auto res = math->execute(ctx, params_json);
        if (!res.has_value()) {
          return std::unexpected(
              AnalyzeError::from_analysis(std::move(res.error())));
        }
        out.warnings = res->warnings;
        out.math_output = std::move(*res);
        break;
      }
      case PluginKind::Decoder: {
        const auto* decoder = dynamic_cast<const IDecoderPlugin*>(&plugin);
        if (decoder == nullptr) {
          return std::unexpected(AnalyzeError::from_analysis(
              make_analysis_error(AnalysisErrorCode::PluginExecutionFailed,
                                  "Plugin '" + desc.id +
                                      "' declares kind=decoder but does not "
                                      "implement IDecoderPlugin")));
        }
        auto res = decoder->execute(ctx, params_json);
        if (!res.has_value()) {
          return std::unexpected(
              AnalyzeError::from_analysis(std::move(res.error())));
        }
        out.packets = std::move(*res);
        if (out.packets.size() > max_decoded_frames) {
          out.packets.resize(max_decoded_frames);
          out.warnings.push_back(
              "Decoded packets truncated to max_decoded_frames_per_call (" +
              std::to_string(max_decoded_frames) + ")");
        }
        break;
      }
    }
  } catch (const std::exception& ex) {
    return std::unexpected(AnalyzeError::from_analysis(make_analysis_error(
        AnalysisErrorCode::PluginExecutionFailed,
        "Plugin '" + desc.id +
            "' threw exception: " + std::string(ex.what()))));
  } catch (...) {
    return std::unexpected(AnalyzeError::from_analysis(
        make_analysis_error(AnalysisErrorCode::PluginExecutionFailed,
                            "Plugin '" + desc.id + "' threw unknown error")));
  }

  const auto t1 = std::chrono::steady_clock::now();
  out.duration_us = std::chrono::duration<double, std::micro>(t1 - t0).count();
  return out;
}

}  // namespace

struct AnalysisSystem::Impl {
  Impl(ws::Bus& bus_ref, AnalysisSystemOptions opts)
      : bus(bus_ref),
        options(std::move(opts)),
        schema(make_analysis_schema()) {}

  ~Impl() {
    const auto res = stop_impl();
    if (!res.has_value()) {
      (void)res.error().code;
    }
  }

  template <typename EventT>
  void publish_event(EventT event, ws::CorrelationId correlation_id =
                                       ws::kNoCorrelationId) const {
    if (bus.is_stopped()) {
      return;
    }
    const ws::MessageContext ctx{
        .correlation_id = correlation_id,
        .source = std::string(kSystemName),
    };
    const auto res = bus.publish(std::move(event), ctx);
    if (!res.has_value()) {
      (void)res.error().code;
    }
  }

  void handle_config_changed(const ws::systems::config::ConfigChanged& ev) {
    if (ev.target != ws::systems::config::ConfigTarget::System ||
        ev.system != kSystemName) {
      return;
    }

    std::optional<HotConfigRejection> rejection;
    std::optional<std::vector<std::string>> next_enabled;
    {
      std::scoped_lock lk(state_mutex);
      AnalysisSystemSettings next = settings;
      bool changed = false;
      for (const auto& diff : ev.diffs) {
        rejection = apply_hot_config_diff_item(diff, next, changed);
        if (rejection.has_value()) {
          break;
        }
      }
      if (!rejection.has_value() && changed) {
        next_enabled = next.enabled_plugins;
        settings = std::move(next);
      }
    }

    if (rejection.has_value()) {
      publish_event(ws::systems::config::ConfigRejected{
          .target = ws::systems::config::ConfigTarget::System,
          .system = std::string(kSystemName),
          .field_path = std::move(rejection->field_path),
          .reason = std::move(rejection->reason),
      });
      return;
    }

    if (next_enabled.has_value()) {
      registry.set_enabled_plugins(std::move(*next_enabled));
    }
  }

  [[nodiscard]] AnalyzeOutcome<AnalyzeResult> handle_run_analysis(
      const RunAnalysis& cmd, ws::CorrelationId correlation_id) {
    const AnalyzeRequest& req = cmd.request;

    // 1. Validate capture_id and explicit viewport bounds upfront.
    if (!ws::systems::acquisition::is_valid_capture_id(req.capture_id)) {
      return std::unexpected(make_upstream_acquisition_error(
          AnalysisErrorCode::InvalidPluginParams, "InvalidCaptureId",
          "Invalid capture_id '" + req.capture_id + "'"));
    }
    if (req.t_start_ns.has_value() && req.t_end_ns.has_value() &&
        *req.t_start_ns >= *req.t_end_ns) {
      return std::unexpected(make_upstream_acquisition_error(
          AnalysisErrorCode::InvalidPluginParams, "InvalidViewport",
          "Viewport requires t_start_ns < t_end_ns"));
    }

    // 2. Resolve compiled + runtime-enabled plugin BEFORE fetching capture.
    auto plugin_res = registry.resolve_for_execution(req.plugin);
    if (!plugin_res.has_value()) {
      return std::unexpected(
          AnalyzeError::from_analysis(std::move(plugin_res.error())));
    }
    const std::shared_ptr<const IAnalysisPlugin> plugin = *plugin_res;
    const PluginDescriptor desc = plugin->descriptor();

    // 3. Validate params_json syntax & object shape.
    auto params_res = normalize_params_json(req.params_json);
    if (!params_res.has_value()) {
      return std::unexpected(
          AnalyzeError::from_analysis(std::move(params_res.error())));
    }
    const std::string normalized_params = std::move(*params_res);

    // 4. Query AcquisitionSystem for zero-copy CaptureViewRef over ws::Bus.
    ws::CommandOptions view_opts;
    view_opts.correlation_id = correlation_id;
    view_opts.source = std::string(kSystemName);
    auto bus_view =
        bus.send_request<ws::systems::acquisition::GetCaptureView::Response>(
            ws::systems::acquisition::GetCaptureView{.capture_id =
                                                         req.capture_id},
            std::move(view_opts), kCaptureViewTimeout);
    if (!bus_view.has_value()) {
      return std::unexpected(translate_bus_view_error(bus_view.error()));
    }
    if (!bus_view->has_value()) {
      return std::unexpected(translate_acquisition_error(bus_view->error()));
    }

    std::size_t max_decoded_frames = 10000U;
    {
      std::scoped_lock lk(state_mutex);
      max_decoded_frames = settings.max_decoded_frames_per_call;
    }

    // 5. Scope CaptureViewRef tightly so RAM slabs unpin before publishing.
    AnalyzeOutcome<AnalyzeResult> outcome;
    {
      const ws::systems::acquisition::CaptureViewRef view =
          std::move(**bus_view);
      if (!view.valid()) {
        return std::unexpected(make_upstream_acquisition_error(
            AnalysisErrorCode::PluginExecutionFailed, "CaptureNotFound",
            "Capture '" + req.capture_id + "' returned empty view"));
      }

      auto slice_res = resolve_sample_slice_bounds(
          view.metadata(), req.t_start_ns, req.t_end_ns);
      if (!slice_res.has_value()) {
        return std::unexpected(std::move(slice_res.error()));
      }

      scratch_arena.clear_all();
      PluginExecutionContext ctx(
          view, slice_res->i_start, slice_res->i_end - slice_res->i_start,
          slice_res->t_start_ns, slice_res->t_end_ns, slice_res->dt_ns,
          max_decoded_frames, &scratch_arena);

      outcome = invoke_plugin_by_kind(*plugin, desc, ctx, req.capture_id,
                                      normalized_params, max_decoded_frames);
    }

    if (!outcome.has_value()) {
      return outcome;
    }

    publish_event(
        AnalysisCompleted{
            .capture_id = outcome->capture_id,
            .plugin = outcome->plugin,
            .kind = outcome->kind,
            .duration_us = outcome->duration_us,
            .packet_count = outcome->packets.size(),
            .warnings = outcome->warnings,
        },
        correlation_id);

    return outcome;
  }

  [[nodiscard]] std::expected<void, ws::systems::SystemError>
  register_bus_handlers(const std::shared_ptr<ws::Endpoint>& ctrl_ep,
                        const std::shared_ptr<ws::Endpoint>& wrk_ep,
                        std::vector<ws::RegistrationHandle>& out_handles) {
    auto add_handle = [&](ws::BusResult<ws::RegistrationHandle> res)
        -> std::expected<void, ws::systems::SystemError> {
      if (!res.has_value()) {
        return ws::unexpected_error(ws::systems::SystemErrorCode::StartFailed,
                                    ws::format_bus_error(res.error()),
                                    "AnalysisSystem::start");
      }
      out_handles.push_back(std::move(*res));
      return {};
    };

    if (auto r = add_handle(bus.register_request_handler<ListPlugins>(
            ctrl_ep,
            [this](const ListPlugins&) -> ListPlugins::Response {
              return registry.list_descriptors();
            }));
        !r.has_value()) {
      return r;
    }

    if (auto r = add_handle(bus.subscribe<ws::systems::config::ConfigChanged>(
            ctrl_ep,
            [this](const ws::systems::config::ConfigChanged& ev) {
              handle_config_changed(ev);
            }));
        !r.has_value()) {
      return r;
    }

    if (auto r = add_handle(bus.register_request_handler<RunAnalysis>(
            wrk_ep,
            [this](const RunAnalysis& req,
                   const ws::EnvelopeMeta& meta) -> RunAnalysis::Response {
              return handle_run_analysis(req, meta.correlation_id);
            }));
        !r.has_value()) {
      return r;
    }

    return {};
  }

  void unsubscribe_all_handles() {
    std::vector<ws::RegistrationHandle> handles;
    {
      std::scoped_lock lk(state_mutex);
      handles.swap(bus_handles);
    }
    for (auto& h : handles) {
      h.unsubscribe();
    }
  }

  auto stop_impl() -> std::expected<void, ws::systems::SystemError> {
    std::shared_ptr<ws::Endpoint> ctrl_ep;
    std::shared_ptr<ws::Endpoint> wrk_ep;
    std::vector<ws::RegistrationHandle> handles;
    {
      std::scoped_lock lk(state_mutex);
      if (!started) {
        health = ws::systems::HealthStatus{
            .state = ws::systems::Health::Stopped,
            .detail = std::nullopt,
        };
        return {};
      }
      ctrl_ep = std::move(control_endpoint);
      wrk_ep = std::move(work_endpoint);
      handles.swap(bus_handles);
    }

    for (auto& h : handles) {
      h.unsubscribe();
    }
    discard_stop_drain(wrk_ep);
    discard_stop_drain(ctrl_ep);

    // Safe to release arena now that analysis.work worker thread has exited.
    scratch_arena.release_all();

    {
      std::scoped_lock lk(state_mutex);
      started = false;
      health = ws::systems::HealthStatus{
          .state = ws::systems::Health::Stopped,
          .detail = std::nullopt,
      };
    }
    return {};
  }

  ws::Bus& bus;
  AnalysisSystemOptions options;
  ws::ConfigSchema schema;

  mutable std::mutex state_mutex;
  bool initialized = false;
  bool started = false;
  ws::systems::HealthStatus health{
      .state = ws::systems::Health::Stopped,
      .detail = std::nullopt,
  };
  AnalysisSystemSettings settings;

  detail::PluginRegistry registry;
  // Owned exclusively by the single analysis.work worker thread while running.
  detail::FloatScratchArena scratch_arena;

  std::shared_ptr<ws::Endpoint> control_endpoint;
  std::shared_ptr<ws::Endpoint> work_endpoint;
  std::vector<ws::RegistrationHandle> bus_handles;
};

AnalysisSystem::AnalysisSystem(ws::Bus& bus)
    : AnalysisSystem(bus, AnalysisSystemOptions{}) {}

AnalysisSystem::AnalysisSystem(ws::Bus& bus, AnalysisSystemOptions options)
    : impl_(std::make_unique<Impl>(bus, std::move(options))) {}

AnalysisSystem::~AnalysisSystem() = default;

auto AnalysisSystem::initialize(std::filesystem::path const& config_path,
                                std::string_view user_overrides_json)
    -> std::expected<void, ws::systems::SystemError> {
  std::optional<ws::systems::config::ConfigRejected> rejected_event;
  std::optional<ws::systems::SystemError> init_error;

  {
    std::scoped_lock lk(impl_->state_mutex);
    if (impl_->started) {
      return ws::unexpected_error(ws::systems::SystemErrorCode::InvalidState,
                                  "Cannot initialize AnalysisSystem while "
                                  "running",
                                  "AnalysisSystem::initialize");
    }

    auto fail_init = [&](std::string field_path, std::string msg,
                         bool emit_config_rejected) {
      impl_->health = ws::systems::HealthStatus{
          .state = ws::systems::Health::Failed,
          .detail = msg,
      };
      if (emit_config_rejected) {
        rejected_event = ws::systems::config::ConfigRejected{
            .target = ws::systems::config::ConfigTarget::System,
            .system = std::string(kSystemName),
            .field_path = std::move(field_path),
            .reason = msg,
        };
      }
      init_error = ws::make_error(ws::systems::SystemErrorCode::InitFailed,
                                  std::move(msg), "AnalysisSystem::initialize");
    };

    auto init_body = [&]() {
      if (config_path.empty()) {
        fail_init(std::string(kSystemName), "config_path must not be empty",
                  true);
        return;
      }

      auto loaded = load_merged_analysis_config(
          impl_->schema, config_path, impl_->options.tier1_overrides_json,
          user_overrides_json);
      if (!loaded.has_value()) {
        fail_init(extract_error_field_path(kSystemName, loaded.error()),
                  ws::format_config_error(loaded.error()), true);
        return;
      }

      const AnalysisSystemSettings next_settings = extract_settings(*loaded);

      impl_->registry.clear_plugins();
      detail::register_builtin_plugins(impl_->registry);
      for (const auto& extra : impl_->options.extra_plugins) {
        if (!impl_->registry.register_plugin(extra)) {
          impl_->registry.clear_plugins();
          fail_init(std::string(kSystemName),
                    "Invalid or duplicate plugin in extra_plugins", false);
          return;
        }
      }
      impl_->registry.set_enabled_plugins(next_settings.enabled_plugins);

      impl_->settings = next_settings;
      impl_->initialized = true;
      impl_->health = ws::systems::HealthStatus{
          .state = ws::systems::Health::Stopped,
          .detail = "initialized",
      };
    };

    init_body();
  }

  if (rejected_event.has_value()) {
    impl_->publish_event(std::move(*rejected_event));
  }
  if (init_error.has_value()) {
    return std::unexpected(std::move(*init_error));
  }
  return {};
}

auto AnalysisSystem::start() -> std::expected<void, ws::systems::SystemError> {
  {
    std::scoped_lock lk(impl_->state_mutex);
    if (!impl_->initialized) {
      return ws::unexpected_error(
          ws::systems::SystemErrorCode::InvalidState,
          "AnalysisSystem must be initialized before start",
          "AnalysisSystem::start");
    }
    if (impl_->started) {
      return ws::unexpected_error(ws::systems::SystemErrorCode::InvalidState,
                                  "AnalysisSystem is already running",
                                  "AnalysisSystem::start");
    }
  }

  auto ctrl_ep_res = impl_->bus.create_endpoint(ws::EndpointConfig{
      .name = "analysis.control",
      .queue_capacity = kControlEndpointCapacity,
      .overflow_policy = ws::OverflowPolicy::DropOldest,
  });
  if (!ctrl_ep_res.has_value()) {
    std::scoped_lock lk(impl_->state_mutex);
    impl_->health = ws::systems::HealthStatus{
        .state = ws::systems::Health::Failed,
        .detail = ws::format_bus_error(ctrl_ep_res.error()),
    };
    return ws::unexpected_error(ws::systems::SystemErrorCode::StartFailed,
                                ws::format_bus_error(ctrl_ep_res.error()),
                                "AnalysisSystem::start");
  }

  const std::size_t work_capacity =
      std::max<std::size_t>(1U, impl_->options.max_queue_depth);
  auto wrk_ep_res = impl_->bus.create_endpoint(ws::EndpointConfig{
      .name = "analysis.work",
      .queue_capacity = work_capacity,
      .overflow_policy = ws::OverflowPolicy::Reject,
  });
  if (!wrk_ep_res.has_value()) {
    discard_stop_drain(*ctrl_ep_res);
    std::scoped_lock lk(impl_->state_mutex);
    impl_->health = ws::systems::HealthStatus{
        .state = ws::systems::Health::Failed,
        .detail = ws::format_bus_error(wrk_ep_res.error()),
    };
    return ws::unexpected_error(ws::systems::SystemErrorCode::StartFailed,
                                ws::format_bus_error(wrk_ep_res.error()),
                                "AnalysisSystem::start");
  }

  auto ctrl_ep = std::move(*ctrl_ep_res);
  auto wrk_ep = std::move(*wrk_ep_res);
  std::vector<ws::RegistrationHandle> handles;
  auto reg_res = impl_->register_bus_handlers(ctrl_ep, wrk_ep, handles);
  if (!reg_res.has_value()) {
    for (auto& h : handles) {
      h.unsubscribe();
    }
    discard_stop_drain(wrk_ep);
    discard_stop_drain(ctrl_ep);
    std::scoped_lock lk(impl_->state_mutex);
    impl_->health = ws::systems::HealthStatus{
        .state = ws::systems::Health::Failed,
        .detail = reg_res.error().message.value_or("Bus registration failed"),
    };
    return reg_res;
  }

  {
    std::scoped_lock lk(impl_->state_mutex);
    impl_->control_endpoint = ctrl_ep;
    impl_->work_endpoint = wrk_ep;
    impl_->bus_handles = std::move(handles);
    impl_->started = true;
    impl_->health = ws::systems::HealthStatus{
        .state = ws::systems::Health::Healthy,
        .detail = std::nullopt,
    };
  }

  auto rollback_start = [&](const ws::BusError& err) {
    impl_->unsubscribe_all_handles();
    discard_stop_drain(wrk_ep);
    discard_stop_drain(ctrl_ep);
    std::scoped_lock lk(impl_->state_mutex);
    impl_->control_endpoint.reset();
    impl_->work_endpoint.reset();
    impl_->started = false;
    impl_->health = ws::systems::HealthStatus{
        .state = ws::systems::Health::Failed,
        .detail = ws::format_bus_error(err),
    };
    return ws::unexpected_error(ws::systems::SystemErrorCode::StartFailed,
                                ws::format_bus_error(err),
                                "AnalysisSystem::start");
  };

  if (auto st = ctrl_ep->start_worker(); !st.has_value()) {
    return rollback_start(st.error());
  }
  if (auto st = wrk_ep->start_worker(); !st.has_value()) {
    return rollback_start(st.error());
  }

  return {};
}

auto AnalysisSystem::stop() -> std::expected<void, ws::systems::SystemError> {
  return impl_->stop_impl();
}

auto AnalysisSystem::name() const -> std::string_view { return kSystemName; }

auto AnalysisSystem::version() const -> std::string_view {
  return kSystemVersion;
}

auto AnalysisSystem::health() const -> ws::systems::HealthStatus {
  std::scoped_lock lk(impl_->state_mutex);
  return impl_->health;
}

AnalysisSystemSettings AnalysisSystem::settings() const {
  std::scoped_lock lk(impl_->state_mutex);
  return impl_->settings;
}

std::vector<PluginDescriptor> AnalysisSystem::list_plugins() const {
  return impl_->registry.list_descriptors();
}

}  // namespace ws::systems::analysis
