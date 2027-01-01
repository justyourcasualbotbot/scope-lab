#ifndef SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_API_ERROR_MAPPER_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_API_ERROR_MAPPER_H_

#include <systems/acquisition/acquisition_types.h>
#include <systems/analysis/analysis_types.h>
#include <systems/config/config_types.h>
#include <systems/hardware/hardware_types.h>
#include <systems/transport/transport_types.h>
#include <ws/bus/bus_error.h>

#include <cstdint>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>

namespace ws::details::transport {

struct MappedApiError {
  std::uint16_t http_status = 500;
  std::string code;
  std::string message;
  std::string source;
  ws::systems::transport::ApiErrorSeverity severity =
      ws::systems::transport::ApiErrorSeverity::Recoverable;
  // The refused field of a hardware config, when one alone is to blame.
  std::optional<std::string> field_path = std::nullopt;

  [[nodiscard]] bool operator==(const MappedApiError&) const = default;
};

// Serializes a MappedApiError into the ApiError JSON object mandated by
// schemas/common.schema.json#/definitions/ApiError:
//   { code, message, source, correlation_id, severity[, field_path] }
// Uses 3-level string severity ("recoverable" | "degraded" | "fatal").
[[nodiscard]] nlohmann::json serialize_api_error(
    const MappedApiError& err, std::string_view correlation_id);

// Validates caller-supplied X-Correlation-Id header (non-empty printable ASCII,
// <= 128 chars, no CR/LF/NUL). Returns normalized header or generates a unique
// "corr-..." identifier when absent/invalid.
[[nodiscard]] std::string resolve_correlation_id(std::string_view header_value);

// Domain error mappers strictly aligned with docs/api_projection.md §5.1–§5.5.
[[nodiscard]] MappedApiError map_hardware_error(
    const ws::systems::hardware::HardwareError& err);

[[nodiscard]] MappedApiError map_acquisition_error(
    const ws::systems::acquisition::AcquisitionError& err);

// Inspects CaptureError structurally via is_upstream_error(), wire_domain(),
// and wire_code() without scraping human-readable message text.
[[nodiscard]] MappedApiError map_capture_error(
    const ws::systems::acquisition::CaptureError& err);

[[nodiscard]] MappedApiError map_analysis_error(
    const ws::systems::analysis::AnalysisError& err);

// Inspects AnalyzeError structurally via is_upstream_error(), wire_domain(),
// and wire_code() without scraping human-readable message text.
[[nodiscard]] MappedApiError map_analyze_error(
    const ws::systems::analysis::AnalyzeError& err);

[[nodiscard]] MappedApiError map_transport_error(
    const ws::systems::transport::TransportError& err);

[[nodiscard]] MappedApiError map_settings_profile_error(
    const ws::systems::config::SettingsProfileError& err);

[[nodiscard]] MappedApiError map_bus_error(const ws::BusError& err,
                                           std::string_view fallback_source);

}  // namespace ws::details::transport

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_API_ERROR_MAPPER_H_
