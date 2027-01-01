#include <systems/acquisition/acquisition_types.h>
#include <systems/analysis/analysis_types.h>
#include <systems/hardware/hardware_types.h>
#include <systems/transport/transport_types.h>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <future>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "details/common/string_helpers.h"
#include "details/systems/transport/api_dispatcher.h"
#include "details/systems/transport/api_dispatcher_internal.h"
#include "details/systems/transport/api_error_mapper.h"
#include "details/systems/transport/api_wire_json.h"

namespace ws::details::transport {

namespace {

using internal::acquisition_error_response;
using internal::error_response;
using internal::json_ok;
using internal::make_cmd_options;
using internal::parse_query_params;
using internal::percent_decode;
using internal::transport_error_response;
using ws::details::common::trim_ascii;
namespace acq = ws::systems::acquisition;
namespace an = ws::systems::analysis;
namespace tx = ws::systems::transport;

// Upper bound when the client omits timeout_ms: the hardware system applies its
// configured default (at most 60 s) and resolves the capture itself.
constexpr std::chrono::milliseconds kMaxDefaultCaptureTimeout{60000};
constexpr std::chrono::milliseconds kCaptureWaitHeadroom{5000};
constexpr std::chrono::milliseconds kCaptureWaitSlice{25};
constexpr std::chrono::milliseconds kShutdownAbortGrace{1500};
constexpr std::chrono::milliseconds kCancelAbortGrace{1500};

// Counts one blocked capture request for as long as it is in scope.
class WaitSlot {
 public:
  explicit WaitSlot(std::atomic<std::size_t>& count)
      : count_(count),
        position_(count.fetch_add(1U, std::memory_order_acq_rel) + 1U) {}
  ~WaitSlot() { count_.fetch_sub(1U, std::memory_order_acq_rel); }

  WaitSlot(const WaitSlot&) = delete;
  WaitSlot& operator=(const WaitSlot&) = delete;
  WaitSlot(WaitSlot&&) = delete;
  WaitSlot& operator=(WaitSlot&&) = delete;

  [[nodiscard]] std::size_t position() const noexcept { return position_; }

 private:
  std::atomic<std::size_t>& count_;
  std::size_t position_;
};

[[nodiscard]] acq::CaptureError shutdown_capture_error() {
  return acq::CaptureError{
      .error = ws::make_error(acq::AcquisitionErrorCode::CaptureNotFound,
                              std::string("Capture cancelled because the "
                                          "daemon is shutting down"),
                              std::string("acquisition")),
      .upstream_domain = std::string("hardware"),
      .upstream_code = std::string("CaptureAborted"),
  };
}

// Takes the final result. During shutdown, withdrawn and unresolved captures
// would otherwise ask the client to retry.
[[nodiscard]] acq::CaptureResult final_capture_result(
    const acq::CaptureSubmission& submission, bool shutting_down) {
  auto result = submission.wait_for(std::chrono::milliseconds::zero());
  if (shutting_down && !result.has_value()) {
    const auto code = result.error().wire_code();
    if (code == "QueueFull" || code == "CaptureTimeout") {
      return std::unexpected(shutdown_capture_error());
    }
  }
  return result;
}

[[nodiscard]] std::optional<std::int64_t> parse_i64_str(std::string_view sv) {
  if (sv.empty()) {
    return std::nullopt;
  }
  std::int64_t val = 0;
  const char* begin = sv.data();
  const char* end = begin + sv.size();
  const auto [ptr, ec] = std::from_chars(begin, end, val);
  if (ec != std::errc{} || ptr != end) {
    return std::nullopt;
  }
  return val;
}

constexpr std::uint32_t kMaxCaptureListLimit = 10'000;

[[nodiscard]] std::optional<std::uint32_t> parse_u32_str(std::string_view sv) {
  if (sv.empty()) {
    return std::nullopt;
  }
  std::uint32_t val = 0;
  const char* begin = sv.data();
  const char* end = begin + sv.size();
  const auto [ptr, ec] = std::from_chars(begin, end, val);
  if (ec != std::errc{} || ptr != end) {
    return std::nullopt;
  }
  return val;
}

[[nodiscard]] std::optional<std::string> decode_and_validate_capture_id(
    std::string_view raw_id) {
  auto decoded = percent_decode(raw_id, false);
  if (!decoded.has_value() || !acq::is_valid_capture_id(*decoded)) {
    return std::nullopt;
  }
  return decoded;
}

struct ParsedEnvelopeQuery {
  std::optional<std::int64_t> t_start_ns = std::nullopt;
  std::optional<std::int64_t> t_end_ns = std::nullopt;
  std::optional<std::uint32_t> bins = std::nullopt;
  std::vector<std::string> channels;
  bool include_transitions = false;
  bool is_agent_source = false;
  std::string source_tool;
};

void append_comma_separated_tokens(std::string_view val,
                                   std::vector<std::string>& out) {
  std::size_t pos = 0;
  while (pos <= val.size()) {
    const std::size_t comma = val.find(',', pos);
    const std::string_view tok =
        trim_ascii((comma == std::string::npos) ? val.substr(pos)
                                                : val.substr(pos, comma - pos));
    if (!tok.empty()) {
      out.emplace_back(tok);
    }
    if (comma == std::string::npos) {
      break;
    }
    pos = comma + 1;
  }
}

[[nodiscard]] std::expected<void, MappedApiError> apply_envelope_query_param(
    std::string_view key, std::string_view val, ParsedEnvelopeQuery& out) {
  if (key == "t_start_ns") {
    const auto parsed = parse_i64_str(val);
    if (!parsed.has_value()) {
      return std::unexpected(map_transport_error(ws::make_error(
          tx::TransportErrorCode::BadRequest,
          "Query parameter 't_start_ns' must be an integer", "transport")));
    }
    out.t_start_ns = parsed;
    return {};
  }
  if (key == "t_end_ns") {
    const auto parsed = parse_i64_str(val);
    if (!parsed.has_value()) {
      return std::unexpected(map_transport_error(ws::make_error(
          tx::TransportErrorCode::BadRequest,
          "Query parameter 't_end_ns' must be an integer", "transport")));
    }
    out.t_end_ns = parsed;
    return {};
  }
  if (key == "bins") {
    const auto parsed = parse_u32_str(val);
    if (!parsed.has_value()) {
      return std::unexpected(map_transport_error(ws::make_error(
          tx::TransportErrorCode::BadRequest,
          "Query parameter 'bins' must be a positive integer", "transport")));
    }
    if (*parsed == 0U) {
      return std::unexpected(map_acquisition_error(ws::make_error(
          acq::AcquisitionErrorCode::InvalidViewport,
          "Query parameter 'bins' must be >= 1", "acquisition")));
    }
    out.bins = parsed;
    return {};
  }
  if (key == "channels") {
    append_comma_separated_tokens(val, out.channels);
    return {};
  }
  if (key == "transitions") {
    if (val != "true" && val != "false") {
      return std::unexpected(map_transport_error(ws::make_error(
          tx::TransportErrorCode::BadRequest,
          "Query parameter 'transitions' must be 'true' or 'false'",
          "transport")));
    }
    out.include_transitions = (val == "true");
    return {};
  }
  if (key == "source") {
    if (const auto source = ws::parse_request_source(val); source.has_value()) {
      out.is_agent_source = source == ws::RequestSource::Agent;
      return {};
    }
    return std::unexpected(map_transport_error(ws::make_error(
        tx::TransportErrorCode::BadRequest,
        "Query parameter 'source' must be 'ui' or 'agent'", "transport")));
  }
  if (key == "source_tool") {
    out.source_tool = std::string(val);
    return {};
  }
  return std::unexpected(map_transport_error(ws::make_error(
      tx::TransportErrorCode::BadRequest,
      "Unknown query parameter '" + std::string(key) + "' on /envelope",
      "transport")));
}

[[nodiscard]] std::expected<ParsedEnvelopeQuery, MappedApiError>
parse_envelope_query(std::string_view query) {
  auto params_res = parse_query_params(query);
  if (!params_res.has_value()) {
    return std::unexpected(map_transport_error(params_res.error()));
  }

  ParsedEnvelopeQuery out;
  for (const auto& [key, val] : *params_res) {
    if (auto r = apply_envelope_query_param(key, val, out); !r.has_value()) {
      return std::unexpected(r.error());
    }
  }

  if (out.t_start_ns.has_value() && out.t_end_ns.has_value() &&
      *out.t_start_ns >= *out.t_end_ns) {
    return std::unexpected(map_acquisition_error(ws::make_error(
        acq::AcquisitionErrorCode::InvalidViewport,
        "t_start_ns must be strictly less than t_end_ns", "acquisition")));
  }
  return out;
}

}  // namespace

acq::CaptureResult ApiDispatcher::await_capture(
    const acq::CaptureSubmission& submission,
    std::optional<std::uint32_t> timeout_ms, ws::CorrelationId bus_corr,
    std::chrono::steady_clock::time_point start_deadline) {
  using Clock = std::chrono::steady_clock;
  if (!submission.valid()) {
    return submission.get();
  }

  // Returns true when the capture was withdrawn before it started.
  auto withdraw = [&]() {
    if (submission.submission_id == 0U) {
      return false;
    }
    const auto res = bus_.send_request<acq::CancelQueuedCapture::Response>(
        acq::CancelQueuedCapture{.submission_id = submission.submission_id},
        make_cmd_options(bus_corr), config_.metadata_timeout);
    return res.has_value() && *res;
  };

  const auto final_deadline =
      start_deadline + kCaptureWaitHeadroom +
      (timeout_ms.has_value() ? std::chrono::milliseconds(*timeout_ms)
                              : kMaxDefaultCaptureTimeout);
  bool start_checked = false;
  std::optional<Clock::time_point> shutdown_deadline;

  while (submission.future.wait_for(kCaptureWaitSlice) !=
         std::future_status::ready) {
    const auto now_tp = Clock::now();
    if (shutting_down_.load(std::memory_order_acquire)) {
      if (!shutdown_deadline.has_value()) {
        shutdown_deadline = now_tp + kShutdownAbortGrace;
      }
      // Repeated each slice: the capture may be between dequeue and arming.
      if (!withdraw()) {
        const auto sent = bus_.send_command(
            ws::systems::hardware::AbortCapture{.reason = "transport stopping"},
            make_cmd_options(bus_corr));
        if (!sent.has_value()) {
          break;  // Hardware is already gone, so nothing will resolve this.
        }
      }
      if (now_tp >= *shutdown_deadline) {
        break;
      }
    } else if (!start_checked && now_tp >= start_deadline) {
      start_checked = true;
      (void)withdraw();
    }
    if (now_tp >= final_deadline) {
      break;
    }
  }
  return final_capture_result(submission, shutdown_deadline.has_value());
}

HttpResponse ApiDispatcher::handle_post_capture(
    std::string_view body, std::string_view corr_id, ws::CorrelationId bus_corr,
    std::chrono::steady_clock::time_point received_at) {
  auto parsed = parse_capture_request(body);
  if (!parsed.has_value()) {
    return error_response(map_transport_error(parsed.error()), corr_id);
  }
  if (shutting_down_.load(std::memory_order_acquire)) {
    return error_response(map_capture_error(shutdown_capture_error()), corr_id);
  }

  const WaitSlot slot(waiting_captures_);
  const auto start_deadline = received_at + config_.capture_start_timeout;
  if (slot.position() > config_.max_waiting_captures ||
      std::chrono::steady_clock::now() >= start_deadline) {
    return acquisition_error_response(
        acq::AcquisitionErrorCode::QueueFull,
        "Too many captures are waiting for the oscilloscope; retry shortly",
        corr_id);
  }

  const std::optional<std::uint32_t> timeout_ms = parsed->timeout_ms;
  acq::RequestCapture cmd{
      .timeout_ms = timeout_ms,
      .num_samples = parsed->num_samples,
      .config_override_json = std::move(parsed->config_override_json),
      .expected_config_revision = parsed->expected_config_revision,
      .holder_id = std::move(parsed->holder_id),
      .request_id = std::move(parsed->request_id),
      .persist = parsed->persist,
      .source = parsed->source,
  };

  auto sub_bus = bus_.send_request<acq::RequestCapture::Response>(
      std::move(cmd), make_cmd_options(bus_corr), config_.metadata_timeout);
  if (!sub_bus.has_value()) {
    return error_response(map_bus_error(sub_bus.error(), "acquisition"),
                          corr_id);
  }
  if (!sub_bus->has_value()) {
    return error_response(map_acquisition_error(sub_bus->error()), corr_id);
  }

  const acq::CaptureSubmission& submission = **sub_bus;
  auto cap_res =
      await_capture(submission, timeout_ms, bus_corr, start_deadline);
  if (!cap_res.has_value()) {
    return error_response(map_capture_error(cap_res.error()), corr_id);
  }
  if (submission.deduplicated) {
    cap_res->deduplicated = true;
  }
  return json_ok(build_capture_response_json(*cap_res), corr_id);
}

HttpResponse ApiDispatcher::handle_post_capture_cancel(
    std::string_view body, std::string_view corr_id,
    ws::CorrelationId bus_corr) {
  auto parsed = parse_cancel_capture_request(body);
  if (!parsed.has_value()) {
    return error_response(map_transport_error(parsed.error()), corr_id);
  }

  bool accepted = false;
  const auto deadline = std::chrono::steady_clock::now() + kCancelAbortGrace;
  while (true) {
    const auto res = bus_.send_request<acq::CancelCapture::Response>(
        *parsed, make_cmd_options(bus_corr), config_.metadata_timeout);
    if (!res.has_value()) {
      return error_response(map_bus_error(res.error(), "acquisition"), corr_id);
    }
    if (*res == acq::CancelCaptureOutcome::NotOwner) {
      return error_response(
          map_hardware_error(ws::make_error(
              ws::systems::hardware::HardwareErrorCode::LeaseNotOwned,
              std::string("Capture belongs to a different holder_id"),
              std::string("hardware"))),
          corr_id);
    }
    if (*res == acq::CancelCaptureOutcome::NotFound && !accepted) {
      return acquisition_error_response(
          acq::AcquisitionErrorCode::CaptureNotFound,
          "No queued or running capture has request_id '" + parsed->request_id +
              "'",
          corr_id);
    }
    accepted = true;
    // Repeated because an abort sent while the capture is being armed is lost.
    if (*res != acq::CancelCaptureOutcome::Aborting ||
        std::chrono::steady_clock::now() >= deadline) {
      break;
    }
    std::this_thread::sleep_for(kCaptureWaitSlice);
  }
  return json_ok({{"request_id", parsed->request_id}, {"accepted", true}},
                 corr_id);
}

HttpResponse ApiDispatcher::handle_get_captures(std::string_view query,
                                                std::string_view corr_id,
                                                ws::CorrelationId bus_corr) {
  const auto params = parse_query_params(query);
  if (!params.has_value()) {
    return error_response(map_transport_error(params.error()), corr_id);
  }
  std::optional<std::uint32_t> limit;
  for (const auto& [key, val] : *params) {
    if (key != "limit") {
      continue;
    }
    limit = parse_u32_str(val);
    if (!limit.has_value() || *limit == 0U || *limit > kMaxCaptureListLimit) {
      return transport_error_response(
          tx::TransportErrorCode::BadRequest,
          "Query parameter 'limit' must be an integer from 1 to " +
              std::to_string(kMaxCaptureListLimit),
          corr_id);
    }
  }

  auto bus_res = bus_.send_request<acq::ListCaptures::Response>(
      acq::ListCaptures{}, make_cmd_options(bus_corr),
      config_.metadata_timeout);
  if (!bus_res.has_value()) {
    return error_response(map_bus_error(bus_res.error(), "acquisition"),
                          corr_id);
  }
  if (!bus_res->has_value()) {
    return error_response(map_acquisition_error(bus_res->error()), corr_id);
  }
  auto& captures = (*bus_res)->captures;  // Newest first.
  if (limit.has_value() && captures.size() > *limit) {
    captures.resize(*limit);
  }
  return json_ok(build_capture_list_response_json(**bus_res), corr_id);
}

HttpResponse ApiDispatcher::handle_get_capture_metadata(
    std::string_view raw_id, std::string_view corr_id,
    ws::CorrelationId bus_corr) {
  auto capture_id = decode_and_validate_capture_id(raw_id);
  if (!capture_id.has_value()) {
    return acquisition_error_response(
        acq::AcquisitionErrorCode::InvalidCaptureId,
        "Invalid capture_id path parameter", corr_id);
  }

  auto bus_res = bus_.send_request<acq::GetCaptureMetadata::Response>(
      acq::GetCaptureMetadata{.capture_id = std::move(*capture_id)},
      make_cmd_options(bus_corr), config_.metadata_timeout);
  if (!bus_res.has_value()) {
    return error_response(map_bus_error(bus_res.error(), "acquisition"),
                          corr_id);
  }
  if (!bus_res->has_value()) {
    return error_response(map_acquisition_error(bus_res->error()), corr_id);
  }
  return json_ok(build_capture_metadata_response_json(**bus_res), corr_id);
}

HttpResponse ApiDispatcher::handle_get_capture_envelope(
    std::string_view raw_id, std::string_view query, std::string_view corr_id,
    ws::CorrelationId bus_corr) {
  auto capture_id = decode_and_validate_capture_id(raw_id);
  if (!capture_id.has_value()) {
    return acquisition_error_response(
        acq::AcquisitionErrorCode::InvalidCaptureId,
        "Invalid capture_id path parameter", corr_id);
  }

  auto q_res = parse_envelope_query(query);
  if (!q_res.has_value()) {
    return error_response(q_res.error(), corr_id);
  }

  if (q_res->is_agent_source) {
    acq::GetCaptureSlice cmd{
        .request =
            acq::SliceRequest{
                .capture_id = std::move(*capture_id),
                .t_start_ns = q_res->t_start_ns,
                .t_end_ns = q_res->t_end_ns,
                .bins = q_res->bins,
                .channels = std::move(q_res->channels),
                .source_tool = q_res->source_tool.empty()
                                   ? std::string("http-api")
                                   : std::move(q_res->source_tool),
                .is_agent_inspection = true,
                .include_transitions = q_res->include_transitions,
            },
    };
    auto bus_res = bus_.send_request<acq::GetCaptureSlice::Response>(
        std::move(cmd), make_cmd_options(bus_corr), config_.analysis_timeout);
    if (!bus_res.has_value()) {
      return error_response(map_bus_error(bus_res.error(), "acquisition"),
                            corr_id);
    }
    if (!bus_res->has_value()) {
      return error_response(map_acquisition_error(bus_res->error()), corr_id);
    }
    return json_ok(build_envelope_response_json((*bus_res)->envelope), corr_id);
  }

  acq::GetCaptureEnvelope cmd{
      .capture_id = std::move(*capture_id),
      .t_start_ns = q_res->t_start_ns,
      .t_end_ns = q_res->t_end_ns,
      .bins = q_res->bins,
      .channels = std::move(q_res->channels),
      .include_transitions = q_res->include_transitions,
  };
  auto bus_res = bus_.send_request<acq::GetCaptureEnvelope::Response>(
      std::move(cmd), make_cmd_options(bus_corr), config_.analysis_timeout);
  if (!bus_res.has_value()) {
    return error_response(map_bus_error(bus_res.error(), "acquisition"),
                          corr_id);
  }
  if (!bus_res->has_value()) {
    return error_response(map_acquisition_error(bus_res->error()), corr_id);
  }
  return json_ok(build_envelope_response_json(**bus_res), corr_id);
}

HttpResponse ApiDispatcher::handle_get_capture_raw(std::string_view raw_id,
                                                   std::string_view query,
                                                   std::string_view corr_id,
                                                   ws::CorrelationId bus_corr) {
  auto capture_id = decode_and_validate_capture_id(raw_id);
  if (!capture_id.has_value()) {
    return acquisition_error_response(
        acq::AcquisitionErrorCode::InvalidCaptureId,
        "Invalid capture_id path parameter", corr_id);
  }

  acq::RawCapturePart part = acq::RawCapturePart::Bin;
  auto q_res = parse_query_params(query);
  if (!q_res.has_value()) {
    return error_response(map_transport_error(q_res.error()), corr_id);
  }
  for (const auto& [k, v] : *q_res) {
    if (k != "part") {
      return transport_error_response(
          tx::TransportErrorCode::BadRequest,
          "Unknown query parameter '" + k + "' on /raw", corr_id);
    }
    if (v == "bin") {
      part = acq::RawCapturePart::Bin;
    } else if (v == "json") {
      part = acq::RawCapturePart::Json;
    } else {
      return transport_error_response(
          tx::TransportErrorCode::BadRequest,
          "Query parameter 'part' must be 'bin' or 'json'", corr_id);
    }
  }

  auto bus_res = bus_.send_request<acq::OpenCaptureRawStream::Response>(
      acq::OpenCaptureRawStream{
          .capture_id = std::move(*capture_id),
          .part = part,
      },
      make_cmd_options(bus_corr), config_.analysis_timeout);
  if (!bus_res.has_value()) {
    return error_response(map_bus_error(bus_res.error(), "acquisition"),
                          corr_id);
  }
  if (!bus_res->has_value()) {
    return error_response(map_acquisition_error(bus_res->error()), corr_id);
  }

  acq::RawCaptureStreamInfo stream = std::move(**bus_res);
  std::string content_type = stream.content_type;
  if (content_type.empty()) {
    content_type = (part == acq::RawCapturePart::Json)
                       ? std::string("application/json")
                       : std::string("application/octet-stream");
  }

  return HttpResponse{
      .status = 200,
      .content_type = std::move(content_type),
      .correlation_id = std::string(corr_id),
      .body = {},
      .raw_stream = std::move(stream),
  };
}

HttpResponse ApiDispatcher::handle_post_analyze(std::string_view body,
                                                std::string_view corr_id,
                                                ws::CorrelationId bus_corr) {
  auto parsed = parse_analyze_request(body);
  if (!parsed.has_value()) {
    return error_response(map_transport_error(parsed.error()), corr_id);
  }
  if (!acq::is_valid_capture_id(parsed->capture_id)) {
    return acquisition_error_response(
        acq::AcquisitionErrorCode::InvalidCaptureId,
        "Invalid capture_id in AnalyzeRequest", corr_id);
  }
  if (parsed->t_start_ns.has_value() && parsed->t_end_ns.has_value() &&
      *parsed->t_start_ns >= *parsed->t_end_ns) {
    return acquisition_error_response(
        acq::AcquisitionErrorCode::InvalidViewport,
        "t_start_ns must be strictly less than t_end_ns", corr_id);
  }

  auto bus_res = bus_.send_request<an::RunAnalysis::Response>(
      an::RunAnalysis{.request = std::move(*parsed)},
      make_cmd_options(bus_corr), config_.analysis_timeout);
  if (!bus_res.has_value()) {
    return error_response(map_bus_error(bus_res.error(), "analysis"), corr_id);
  }
  if (!bus_res->has_value()) {
    return error_response(map_analyze_error(bus_res->error()), corr_id);
  }
  return json_ok(build_analyze_response_json(**bus_res), corr_id);
}

}  // namespace ws::details::transport
