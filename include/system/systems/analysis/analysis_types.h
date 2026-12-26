#ifndef SCOPE_LAB_SYSTEM_SYSTEMS_ANALYSIS_ANALYSIS_TYPES_H_
#define SCOPE_LAB_SYSTEM_SYSTEMS_ANALYSIS_ANALYSIS_TYPES_H_

#include <request_source.h>
#include <ws/error/error.h>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ws::systems::analysis {

// Analysis domain error codes (1:1 with schemas/common.schema.json).
enum class AnalysisErrorCode : std::uint8_t {
  PluginNotFound,
  PluginDisabled,
  InvalidPluginParams,
  MissingInputChannel,
  PluginExecutionFailed,
  QueueFull,
};

using AnalysisError = ws::Error<AnalysisErrorCode>;

template <typename T>
using AnalysisResult = std::expected<T, AnalysisError>;

[[nodiscard]] constexpr std::string_view to_string(
    AnalysisErrorCode code) noexcept {
  switch (code) {
    case AnalysisErrorCode::PluginNotFound:
      return "PluginNotFound";
    case AnalysisErrorCode::PluginDisabled:
      return "PluginDisabled";
    case AnalysisErrorCode::InvalidPluginParams:
      return "InvalidPluginParams";
    case AnalysisErrorCode::MissingInputChannel:
      return "MissingInputChannel";
    case AnalysisErrorCode::PluginExecutionFailed:
      return "PluginExecutionFailed";
    case AnalysisErrorCode::QueueFull:
      return "QueueFull";
  }
  return "UnknownAnalysisErrorCode";
}

[[nodiscard]] inline std::string format_analysis_error(
    const AnalysisError& error) {
  return ws::format_error(
      error, [](AnalysisErrorCode code) { return to_string(code); });
}

// Structured error carrier for RunAnalysis preserving any originating upstream
// domain and machine-readable error code (for example upstream_domain =
// "acquisition", upstream_code = "CaptureNotFound" / "InvalidCaptureId" /
// "InvalidViewport", or upstream_domain = "bus", upstream_code = "Timeout")
// without scraping human-readable message text or introducing cross-system
// includes into analysis_types.h.
//
// Contract: wire_domain() and wire_code() are the canonical machine-readable
// error identifiers whenever is_upstream_error() is true (in which case
// error.code carries a fallback AnalysisErrorCode). Callers should only switch
// on error.code when !is_upstream_error().
struct AnalyzeError {
  AnalysisError error;
  std::optional<std::string> upstream_domain = std::nullopt;
  std::optional<std::string> upstream_code = std::nullopt;

  [[nodiscard]] bool is_upstream_error() const noexcept {
    return upstream_code.has_value() && !upstream_code->empty();
  }

  [[nodiscard]] std::string_view wire_code() const noexcept {
    if (upstream_code.has_value() && !upstream_code->empty()) {
      return *upstream_code;
    }
    return to_string(error.code);
  }

  [[nodiscard]] std::string_view wire_domain() const noexcept {
    if (upstream_domain.has_value() && !upstream_domain->empty()) {
      return *upstream_domain;
    }
    return "analysis";
  }

  [[nodiscard]] static AnalyzeError from_analysis(AnalysisError err) {
    return AnalyzeError{
        .error = std::move(err),
        .upstream_domain = std::nullopt,
        .upstream_code = std::nullopt,
    };
  }

  [[nodiscard]] bool operator==(const AnalyzeError&) const = default;
};

template <typename T>
using AnalyzeOutcome = std::expected<T, AnalyzeError>;

// Formats AnalyzeError using the canonical ws::format_error layout:
//   "<wire_code>: <message> [<source>]"
// where <source> falls back to wire_domain() if error.source is empty.
[[nodiscard]] inline std::string format_analyze_error(const AnalyzeError& err) {
  AnalysisError formatted_err = err.error;
  if (!formatted_err.source.has_value() || formatted_err.source->empty()) {
    formatted_err.source = std::string(err.wire_domain());
  }
  return ws::format_error(formatted_err, [&err](AnalysisErrorCode) noexcept {
    return err.wire_code();
  });
}

// Plugin category matching schemas/common.schema.json PluginKind.
enum class PluginKind : std::uint8_t {
  Measurement,
  Math,
  Decoder,
};

[[nodiscard]] constexpr std::string_view to_string(PluginKind kind) noexcept {
  switch (kind) {
    case PluginKind::Measurement:
      return "measurement";
    case PluginKind::Math:
      return "math";
    case PluginKind::Decoder:
      return "decoder";
  }
  return "unknown";
}

// Public descriptor for a compiled analysis plugin (matches PluginDescriptor
// in schemas/common.schema.json). params_schema_json holds a canonical JSON
// Schema object string so this header remains self-contained under
// scope_lab::user_headers.
struct PluginDescriptor {
  std::string id;
  PluginKind kind = PluginKind::Measurement;
  std::string version;
  bool compiled = true;
  bool enabled = false;
  std::string description;
  std::string params_schema_json{"{}"};

  [[nodiscard]] bool operator==(const PluginDescriptor&) const = default;
};

// Single protocol packet emitted by an IDecoderPlugin (matches DecodedPacket
// in schemas/common.schema.json). fields_json holds a canonical JSON object
// string representing protocol-specific decoded fields.
struct DecodedPacket {
  std::string protocol;
  std::int64_t t_start_ns = 0;
  std::int64_t t_end_ns = 0;
  std::string summary;
  std::optional<std::string> error = std::nullopt;
  std::string fields_json{"{}"};

  [[nodiscard]] bool operator==(const DecodedPacket&) const = default;
};

// Output of an IMeasurementPlugin. measurements_json holds a canonical JSON
// object string containing measurement key/value outputs.
struct MeasurementResult {
  std::string measurements_json{"{}"};
  std::vector<std::string> warnings;

  [[nodiscard]] bool operator==(const MeasurementResult&) const = default;
};

// Output of an IMathPlugin (derived voltage/math waveform channel).
struct MathChannelOutput {
  std::string channel_name;
  std::vector<float> samples;
  std::int64_t t_start_ns = 0;
  double sample_interval_ns = 0.0;
  std::vector<std::string> warnings;

  [[nodiscard]] bool operator==(const MathChannelOutput&) const = default;
};

// Request payload for RunAnalysis / POST /api/v1/analyze.
struct AnalyzeRequest {
  std::string capture_id;
  std::string plugin;
  std::string params_json{"{}"};
  std::optional<std::int64_t> t_start_ns = std::nullopt;
  std::optional<std::int64_t> t_end_ns = std::nullopt;
  std::optional<ws::RequestSource> source = std::nullopt;

  [[nodiscard]] bool operator==(const AnalyzeRequest&) const = default;
};

// Unified response payload for RunAnalysis / POST /api/v1/analyze.
struct AnalyzeResult {
  std::string capture_id;
  std::string plugin;
  PluginKind kind = PluginKind::Measurement;
  double duration_us = 0.0;
  std::string measurements_json;
  std::vector<DecodedPacket> packets;
  std::optional<MathChannelOutput> math_output = std::nullopt;
  std::vector<std::string> warnings;

  [[nodiscard]] bool operator==(const AnalyzeResult&) const = default;
};

// ---------------------------------------------------------------------------
// AnalysisSystem bus requests (each declares its exact Response type)
// ---------------------------------------------------------------------------

struct ListPlugins {
  using Response = std::vector<PluginDescriptor>;

  [[nodiscard]] bool operator==(const ListPlugins&) const = default;
};

struct RunAnalysis {
  using Response = AnalyzeOutcome<AnalyzeResult>;

  AnalyzeRequest request;

  [[nodiscard]] bool operator==(const RunAnalysis&) const = default;
};

// ---------------------------------------------------------------------------
// AnalysisSystem bus events
// ---------------------------------------------------------------------------

struct AnalysisCompleted {
  std::string capture_id;
  std::string plugin;
  PluginKind kind = PluginKind::Measurement;
  double duration_us = 0.0;
  std::size_t packet_count = 0;
  std::vector<std::string> warnings;
  // The analysed window, relative to the trigger.
  std::optional<std::int64_t> t_start_ns = std::nullopt;
  std::optional<std::int64_t> t_end_ns = std::nullopt;
  // Channels and pins or ports the plugin was asked to use; empty if unknown.
  std::vector<std::string> channels;
  std::optional<ws::RequestSource> source = std::nullopt;

  [[nodiscard]] bool operator==(const AnalysisCompleted&) const = default;
};

}  // namespace ws::systems::analysis

#endif  // SCOPE_LAB_SYSTEM_SYSTEMS_ANALYSIS_ANALYSIS_TYPES_H_
