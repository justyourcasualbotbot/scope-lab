#include "details/systems/transport/api_error_mapper.h"

#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "details/common/error_field_path.h"
#include "details/common/string_helpers.h"

namespace ws::details::transport {

namespace {

using ws::details::common::field_path_of;
using ws::details::common::trim_ascii;
using ws::systems::acquisition::AcquisitionError;
using ws::systems::acquisition::AcquisitionErrorCode;
using ws::systems::acquisition::CaptureError;
using ws::systems::analysis::AnalysisError;
using ws::systems::analysis::AnalysisErrorCode;
using ws::systems::analysis::AnalyzeError;
using ws::systems::hardware::HardwareError;
using ws::systems::hardware::HardwareErrorCode;
using ws::systems::transport::ApiErrorSeverity;
using ws::systems::transport::TransportError;
using ws::systems::transport::TransportErrorCode;

constexpr std::size_t kMaxCorrelationIdLen = 128;

[[nodiscard]] std::string non_empty_or(const std::optional<std::string>& opt,
                                       std::string_view fallback) {
  if (opt.has_value() && !trim_ascii(*opt).empty()) {
    return *opt;
  }
  return std::string(fallback);
}

[[nodiscard]] std::string non_empty_str(std::string_view msg,
                                        std::string_view fallback) {
  if (!trim_ascii(msg).empty()) {
    return std::string(msg);
  }
  return std::string(fallback);
}

[[nodiscard]] std::string non_empty_msg(const std::optional<std::string>& msg,
                                        std::string_view fallback) {
  return non_empty_or(msg, fallback);
}

[[nodiscard]] std::optional<HardwareErrorCode> parse_hardware_error_code(
    std::string_view code) noexcept {
  if (code == "DeviceNotFound") {
    return HardwareErrorCode::DeviceNotFound;
  }
  if (code == "DeviceBusy") {
    return HardwareErrorCode::DeviceBusy;
  }
  if (code == "HardwareReleased") {
    return HardwareErrorCode::HardwareReleased;
  }
  if (code == "DriverError") {
    return HardwareErrorCode::DriverError;
  }
  if (code == "ManualLockActive") {
    return HardwareErrorCode::ManualLockActive;
  }
  if (code == "LeaseNotOwned") {
    return HardwareErrorCode::LeaseNotOwned;
  }
  if (code == "ConfigInvalid") {
    return HardwareErrorCode::ConfigInvalid;
  }
  if (code == "ConfigRevisionMismatch") {
    return HardwareErrorCode::ConfigRevisionMismatch;
  }
  if (code == "CaptureTimeout") {
    return HardwareErrorCode::CaptureTimeout;
  }
  if (code == "CaptureAborted") {
    return HardwareErrorCode::CaptureAborted;
  }
  if (code == "ProfileLoadFailed") {
    return HardwareErrorCode::ProfileLoadFailed;
  }
  if (code == "QueueFull") {
    return HardwareErrorCode::QueueFull;
  }
  return std::nullopt;
}

[[nodiscard]] std::optional<AcquisitionErrorCode> parse_acquisition_error_code(
    std::string_view code) noexcept {
  if (code == "SampleLimitExceeded") {
    return AcquisitionErrorCode::SampleLimitExceeded;
  }
  if (code == "TimeoutOutOfRange") {
    return AcquisitionErrorCode::TimeoutOutOfRange;
  }
  if (code == "NoFreeSlab") {
    return AcquisitionErrorCode::NoFreeSlab;
  }
  if (code == "CaptureNotFound") {
    return AcquisitionErrorCode::CaptureNotFound;
  }
  if (code == "InvalidCaptureId") {
    return AcquisitionErrorCode::InvalidCaptureId;
  }
  if (code == "InvalidViewport") {
    return AcquisitionErrorCode::InvalidViewport;
  }
  if (code == "InvalidChannel") {
    return AcquisitionErrorCode::InvalidChannel;
  }
  if (code == "PersistenceFailed") {
    return AcquisitionErrorCode::PersistenceFailed;
  }
  if (code == "QueueFull") {
    return AcquisitionErrorCode::QueueFull;
  }
  return std::nullopt;
}

[[nodiscard]] std::optional<AnalysisErrorCode> parse_analysis_error_code(
    std::string_view code) noexcept {
  if (code == "PluginNotFound") {
    return AnalysisErrorCode::PluginNotFound;
  }
  if (code == "PluginDisabled") {
    return AnalysisErrorCode::PluginDisabled;
  }
  if (code == "InvalidPluginParams") {
    return AnalysisErrorCode::InvalidPluginParams;
  }
  if (code == "MissingInputChannel") {
    return AnalysisErrorCode::MissingInputChannel;
  }
  if (code == "PluginExecutionFailed") {
    return AnalysisErrorCode::PluginExecutionFailed;
  }
  if (code == "QueueFull") {
    return AnalysisErrorCode::QueueFull;
  }
  return std::nullopt;
}

[[nodiscard]] std::optional<TransportErrorCode> parse_transport_error_code(
    std::string_view code) noexcept {
  if (code == "PortmapCollision") {
    return TransportErrorCode::PortmapCollision;
  }
  if (code == "InvalidTransportConfig") {
    return TransportErrorCode::InvalidTransportConfig;
  }
  if (code == "UnsupportedTransportMode") {
    return TransportErrorCode::UnsupportedTransportMode;
  }
  if (code == "BindFailed") {
    return TransportErrorCode::BindFailed;
  }
  if (code == "Unauthorized") {
    return TransportErrorCode::Unauthorized;
  }
  if (code == "InvalidWsTicket") {
    return TransportErrorCode::InvalidWsTicket;
  }
  if (code == "ForbiddenCidr") {
    return TransportErrorCode::ForbiddenCidr;
  }
  if (code == "ForbiddenOrigin") {
    return TransportErrorCode::ForbiddenOrigin;
  }
  if (code == "BadRequest") {
    return TransportErrorCode::BadRequest;
  }
  if (code == "RequestTimeout") {
    return TransportErrorCode::RequestTimeout;
  }
  if (code == "NotFound") {
    return TransportErrorCode::NotFound;
  }
  return std::nullopt;
}

[[nodiscard]] MappedApiError map_upstream_wire_error(
    std::string_view domain, std::string_view code,
    const std::optional<std::string>& raw_message,
    const std::optional<std::string>& raw_source) {
  std::string message = non_empty_or(raw_message, code);
  if (domain == "hardware") {
    if (const auto hw = parse_hardware_error_code(code); hw.has_value()) {
      return map_hardware_error(ws::make_error(
          *hw, std::move(message), non_empty_or(raw_source, "hardware")));
    }
  } else if (domain == "acquisition") {
    if (const auto acq = parse_acquisition_error_code(code); acq.has_value()) {
      return map_acquisition_error(ws::make_error(
          *acq, std::move(message), non_empty_or(raw_source, "acquisition")));
    }
  } else if (domain == "analysis") {
    if (const auto an = parse_analysis_error_code(code); an.has_value()) {
      return map_analysis_error(ws::make_error(
          *an, std::move(message), non_empty_or(raw_source, "analysis")));
    }
  } else if (domain == "transport") {
    if (const auto tx = parse_transport_error_code(code); tx.has_value()) {
      return map_transport_error(ws::make_error(
          *tx, std::move(message), non_empty_or(raw_source, "transport")));
    }
  } else if (domain == "bus") {
    if (code == "Timeout") {
      return MappedApiError{
          .http_status = 504,
          .code = "RequestTimeout",
          .message =
              non_empty_msg(raw_message, "Backend bus request timed out"),
          .source = non_empty_or(raw_source, "transport"),
          .severity = ApiErrorSeverity::Recoverable,
      };
    }
    if (code == "QueueFull") {
      return MappedApiError{
          .http_status = 503,
          .code = "QueueFull",
          .message = non_empty_msg(raw_message, "Backend bus queue full"),
          .source = non_empty_or(raw_source, "transport"),
          .severity = ApiErrorSeverity::Recoverable,
      };
    }
    if (code == "InvalidArgument") {
      return MappedApiError{
          .http_status = 400,
          .code = "BadRequest",
          .message = non_empty_msg(raw_message, "Invalid bus request argument"),
          .source = non_empty_or(raw_source, "transport"),
          .severity = ApiErrorSeverity::Recoverable,
      };
    }
    return MappedApiError{
        .http_status = 503,
        .code = "InvalidState",
        .message = non_empty_msg(raw_message, "Backend bus unavailable"),
        .source = non_empty_or(raw_source, "system"),
        .severity = ApiErrorSeverity::Degraded,
    };
  }

  return MappedApiError{
      .http_status = 500,
      .code = "InvalidState",
      .message = non_empty_msg(raw_message, "Unhandled upstream error"),
      .source = non_empty_or(raw_source, domain.empty() ? "system" : domain),
      .severity = ApiErrorSeverity::Degraded,
  };
}

}  // namespace

nlohmann::json serialize_api_error(const MappedApiError& err,
                                   std::string_view correlation_id) {
  const std::string resolved_corr = trim_ascii(correlation_id).empty()
                                        ? resolve_correlation_id("")
                                        : std::string(correlation_id);
  nlohmann::json out{
      {"code", err.code.empty() ? std::string("InvalidState") : err.code},
      {"message", non_empty_str(err.message, "Request failed")},
      {"source", non_empty_str(err.source, "transport")},
      {"correlation_id", resolved_corr},
      {"severity",
       std::string(ws::systems::transport::to_string(err.severity))},
  };
  if (err.field_path.has_value()) {
    out["field_path"] = *err.field_path;
  }
  return out;
}

std::string resolve_correlation_id(std::string_view header_value) {
  const std::string_view trimmed = trim_ascii(header_value);
  if (!trimmed.empty() && trimmed.size() <= kMaxCorrelationIdLen) {
    bool valid = true;
    for (const char ch : trimmed) {
      const auto uch = static_cast<unsigned char>(ch);
      if (uch < 0x21U || uch > 0x7EU) {
        valid = false;
        break;
      }
    }
    if (valid) {
      return std::string(trimmed);
    }
  }
  static std::atomic<std::uint64_t> counter{1};
  const std::uint64_t seq = counter.fetch_add(1U, std::memory_order_relaxed);
  return "corr-" + std::to_string(seq);
}

MappedApiError map_hardware_error(const HardwareError& err) {
  std::uint16_t status = 500;
  ApiErrorSeverity severity = ApiErrorSeverity::Recoverable;
  switch (err.code) {
    case HardwareErrorCode::DeviceNotFound:
    case HardwareErrorCode::DeviceBusy:
      status = 503;
      severity = ApiErrorSeverity::Degraded;
      break;
    case HardwareErrorCode::HardwareReleased:
      status = 409;
      severity = ApiErrorSeverity::Degraded;
      break;
    case HardwareErrorCode::DriverError:
      status = 502;
      severity = ApiErrorSeverity::Degraded;
      break;
    case HardwareErrorCode::ManualLockActive:
    case HardwareErrorCode::ConfigRevisionMismatch:
      status = 409;
      severity = ApiErrorSeverity::Recoverable;
      break;
    case HardwareErrorCode::LeaseNotOwned:
      status = 403;
      severity = ApiErrorSeverity::Recoverable;
      break;
    case HardwareErrorCode::ConfigInvalid:
      status = 400;
      severity = ApiErrorSeverity::Recoverable;
      break;
    case HardwareErrorCode::CaptureTimeout:
      // Not 408: browsers send a request again on 408, arming a new capture.
      status = 504;
      severity = ApiErrorSeverity::Recoverable;
      break;
    case HardwareErrorCode::CaptureAborted:
      status = 499;
      severity = ApiErrorSeverity::Recoverable;
      break;
    case HardwareErrorCode::ProfileLoadFailed:
      status = 500;
      severity = ApiErrorSeverity::Degraded;
      break;
    case HardwareErrorCode::QueueFull:
      status = 503;
      severity = ApiErrorSeverity::Recoverable;
      break;
  }
  const std::string_view code_str = ws::systems::hardware::to_string(err.code);
  return MappedApiError{
      .http_status = status,
      .code = std::string(code_str),
      .message = non_empty_msg(err.message, code_str),
      .source = non_empty_or(err.source, "hardware"),
      .severity = severity,
      .field_path = field_path_of(err),
  };
}

MappedApiError map_acquisition_error(const AcquisitionError& err) {
  std::uint16_t status = 500;
  ApiErrorSeverity severity = ApiErrorSeverity::Recoverable;
  switch (err.code) {
    case AcquisitionErrorCode::SampleLimitExceeded:
    case AcquisitionErrorCode::TimeoutOutOfRange:
    case AcquisitionErrorCode::InvalidCaptureId:
    case AcquisitionErrorCode::InvalidViewport:
    case AcquisitionErrorCode::InvalidChannel:
      status = 400;
      severity = ApiErrorSeverity::Recoverable;
      break;
    case AcquisitionErrorCode::NoFreeSlab:
    case AcquisitionErrorCode::QueueFull:
      status = 503;
      severity = ApiErrorSeverity::Recoverable;
      break;
    case AcquisitionErrorCode::CaptureNotFound:
      status = 404;
      severity = ApiErrorSeverity::Recoverable;
      break;
    case AcquisitionErrorCode::PersistenceFailed:
      status = 500;
      severity = ApiErrorSeverity::Degraded;
      break;
  }
  const std::string_view code_str =
      ws::systems::acquisition::to_string(err.code);
  return MappedApiError{
      .http_status = status,
      .code = std::string(code_str),
      .message = non_empty_msg(err.message, code_str),
      .source = non_empty_or(err.source, "acquisition"),
      .severity = severity,
      .field_path = field_path_of(err),
  };
}

MappedApiError map_capture_error(const CaptureError& err) {
  if (err.is_upstream_error()) {
    auto mapped = map_upstream_wire_error(err.wire_domain(), err.wire_code(),
                                          err.error.message, err.error.source);
    mapped.field_path = field_path_of(err.error);
    return mapped;
  }
  return map_acquisition_error(err.error);
}

MappedApiError map_analysis_error(const AnalysisError& err) {
  std::uint16_t status = 500;
  switch (err.code) {
    case AnalysisErrorCode::PluginNotFound:
      status = 404;
      break;
    case AnalysisErrorCode::PluginDisabled:
      status = 403;
      break;
    case AnalysisErrorCode::InvalidPluginParams:
    case AnalysisErrorCode::MissingInputChannel:
      status = 400;
      break;
    case AnalysisErrorCode::PluginExecutionFailed:
      status = 500;
      break;
    case AnalysisErrorCode::QueueFull:
      status = 503;
      break;
  }
  const std::string_view code_str = ws::systems::analysis::to_string(err.code);
  return MappedApiError{
      .http_status = status,
      .code = std::string(code_str),
      .message = non_empty_msg(err.message, code_str),
      .source = non_empty_or(err.source, "analysis"),
      .severity = ApiErrorSeverity::Recoverable,
  };
}

MappedApiError map_analyze_error(const AnalyzeError& err) {
  if (err.is_upstream_error()) {
    return map_upstream_wire_error(err.wire_domain(), err.wire_code(),
                                   err.error.message, err.error.source);
  }
  return map_analysis_error(err.error);
}

MappedApiError map_transport_error(const TransportError& err) {
  const std::uint16_t raw_status =
      ws::systems::transport::transport_error_http_status(err.code);
  const std::uint16_t status = (raw_status == 0U) ? 500U : raw_status;
  const ApiErrorSeverity severity =
      ws::systems::transport::transport_error_severity(err.code);
  const std::string_view code_str = ws::systems::transport::to_string(err.code);
  return MappedApiError{
      .http_status = status,
      .code = std::string(code_str),
      .message = non_empty_msg(err.message, code_str),
      .source = non_empty_or(err.source, "transport"),
      .severity = severity,
      .field_path = field_path_of(err),
  };
}

MappedApiError map_settings_profile_error(
    const ws::systems::config::SettingsProfileError& err) {
  using Code = ws::systems::config::SettingsProfileErrorCode;
  std::uint16_t status = 500;
  ApiErrorSeverity severity = ApiErrorSeverity::Recoverable;
  switch (err.code) {
    case Code::SettingsProfileNotFound:
      status = 404;
      break;
    case Code::SettingsProfileExists:
    case Code::SettingsProfileBuiltIn:
    case Code::SettingsProfileLimitReached:
      status = 409;
      break;
    case Code::SettingsProfileNameInvalid:
      status = 400;
      break;
    case Code::SettingsProfileNotSaved:
      severity = ApiErrorSeverity::Degraded;
      break;
  }
  const std::string_view code_str = ws::systems::config::to_string(err.code);
  return MappedApiError{
      .http_status = status,
      .code = std::string(code_str),
      .message = non_empty_msg(err.message, code_str),
      .source = non_empty_or(err.source, "config"),
      .severity = severity,
  };
}

MappedApiError map_bus_error(const ws::BusError& err,
                             std::string_view fallback_source) {
  const std::string src = non_empty_or(
      err.source, fallback_source.empty() ? "transport" : fallback_source);
  switch (err.code) {
    case ws::BusErrorCode::Timeout:
      return MappedApiError{
          .http_status = 504,
          .code = "RequestTimeout",
          .message = non_empty_msg(err.message,
                                   "Backend system did not respond in time"),
          .source = "transport",
          .severity = ApiErrorSeverity::Recoverable,
      };
    case ws::BusErrorCode::QueueFull:
      return MappedApiError{
          .http_status = 503,
          .code = "QueueFull",
          .message = non_empty_msg(err.message, "System command queue full"),
          .source = src,
          .severity = ApiErrorSeverity::Recoverable,
      };
    case ws::BusErrorCode::InvalidArgument:
      return MappedApiError{
          .http_status = 400,
          .code = "BadRequest",
          .message = non_empty_msg(err.message, "Invalid bus request argument"),
          .source = "transport",
          .severity = ApiErrorSeverity::Recoverable,
      };
    case ws::BusErrorCode::NoCommandHandler:
    case ws::BusErrorCode::BusStopped:
      return MappedApiError{
          .http_status = 503,
          .code = "InvalidState",
          .message =
              non_empty_msg(err.message, "Target backend system unavailable"),
          .source = src,
          .severity = ApiErrorSeverity::Degraded,
      };
    case ws::BusErrorCode::DuplicateCommandHandler:
    case ws::BusErrorCode::HandlerThrew:
      return MappedApiError{
          .http_status = 500,
          .code = "InvalidState",
          .message = non_empty_msg(err.message, "Backend handler failure"),
          .source = src,
          .severity = ApiErrorSeverity::Degraded,
      };
  }
  return MappedApiError{
      .http_status = 500,
      .code = "InvalidState",
      .message = non_empty_msg(err.message, "Unknown bus error"),
      .source = src,
      .severity = ApiErrorSeverity::Degraded,
  };
}

}  // namespace ws::details::transport
