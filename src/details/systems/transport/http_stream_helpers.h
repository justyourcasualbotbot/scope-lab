#ifndef SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_HTTP_STREAM_HELPERS_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_HTTP_STREAM_HELPERS_H_

#include <systems/acquisition/acquisition_types.h>
#include <systems/transport/transport_types.h>

#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "details/systems/transport/api_dispatcher.h"
#include "details/systems/transport/api_error_mapper.h"

namespace ws::details::transport {

inline constexpr std::size_t kRawStreamChunkBytes = 65536U;

[[nodiscard]] inline std::string_view beast_header_or_empty(
    const boost::beast::http::request<boost::beast::http::string_body>& req,
    boost::beast::http::field field) {
  const auto it = req.find(field);
  if (it == req.end()) {
    return {};
  }
  const auto sv = it->value();
  return {sv.data(), sv.size()};
}

[[nodiscard]] inline std::string_view beast_header_or_empty(
    const boost::beast::http::request<boost::beast::http::string_body>& req,
    std::string_view field_name) {
  const auto it =
      req.find(boost::beast::string_view(field_name.data(), field_name.size()));
  if (it == req.end()) {
    return {};
  }
  const auto sv = it->value();
  return {sv.data(), sv.size()};
}

[[nodiscard]] inline HttpRequest build_dispatcher_request(
    const boost::beast::http::request<boost::beast::http::string_body>& req,
    RequestChannel channel, std::string remote_ip) {
  const auto method_sv = req.method_string();
  const auto target_sv = req.target();
  return HttpRequest{
      .channel = channel,
      .method = std::string(method_sv.data(), method_sv.size()),
      .target = std::string(target_sv.data(), target_sv.size()),
      .remote_ip = std::move(remote_ip),
      .host_header = std::string(
          beast_header_or_empty(req, boost::beast::http::field::host)),
      .origin_header = std::string(
          beast_header_or_empty(req, boost::beast::http::field::origin)),
      .authorization_header = std::string(
          beast_header_or_empty(req, boost::beast::http::field::authorization)),
      .correlation_id_header =
          std::string(beast_header_or_empty(req, "X-Correlation-Id")),
      .content_type_header = std::string(
          beast_header_or_empty(req, boost::beast::http::field::content_type)),
      .body = req.body(),
  };
}

[[nodiscard]] inline boost::beast::http::response<
    boost::beast::http::string_body>
make_beast_api_error_response(const MappedApiError& err,
                              std::string_view correlation_id,
                              unsigned http_version, bool keep_alive) {
  namespace http = boost::beast::http;
  const std::string corr = resolve_correlation_id(correlation_id);
  http::response<http::string_body> res{
      http::int_to_status(err.http_status),
      http_version,
  };
  res.set(http::field::content_type, "application/json");
  res.set(http::field::cache_control, "no-store");
  res.set("X-Correlation-Id", corr);
  res.keep_alive(keep_alive);
  res.body() = serialize_api_error(err, corr).dump();
  res.prepare_payload();
  return res;
}

[[nodiscard]] inline boost::beast::http::response<
    boost::beast::http::string_body>
make_beast_transport_error_response(
    ws::systems::transport::TransportErrorCode code, std::string message,
    std::string_view correlation_id, unsigned http_version, bool keep_alive) {
  return make_beast_api_error_response(
      map_transport_error(
          ws::make_error(code, std::move(message), std::string("transport"))),
      correlation_id, http_version, keep_alive);
}

template <typename SyncWriteStream>
[[nodiscard]] inline boost::beast::error_code write_raw_stream_response_sync(
    SyncWriteStream& stream, std::uint16_t status,
    std::string_view content_type, std::string_view correlation_id,
    const ws::systems::acquisition::RawCaptureStreamInfo& raw,
    unsigned http_version, bool keep_alive, bool head_only) {
  namespace http = boost::beast::http;
  boost::beast::error_code ec;

  if (!raw.read_chunk) {
    auto err_res = make_beast_api_error_response(
        map_acquisition_error(ws::make_error(
            ws::systems::acquisition::AcquisitionErrorCode::PersistenceFailed,
            "Raw capture stream has no chunk reader",
            std::string("acquisition"))),
        correlation_id, http_version, keep_alive);
    http::write(stream, err_res, ec);
    return ec;
  }

  http::response<http::buffer_body> header_res{http::int_to_status(status),
                                               http_version};
  header_res.set(http::field::content_type, content_type);
  header_res.set(http::field::cache_control, "no-store");
  if (!correlation_id.empty()) {
    header_res.set("X-Correlation-Id", correlation_id);
  }
  header_res.content_length(raw.total_bytes);
  header_res.keep_alive(keep_alive);

  http::response_serializer<http::buffer_body> sr{header_res};
  if (head_only) {
    header_res.body().data = nullptr;
    header_res.body().size = 0U;
    header_res.body().more = false;
    http::write_header(stream, sr, ec);
    return ec;
  }

  http::write_header(stream, sr, ec);
  if (ec) {
    return ec;
  }

  std::uint64_t offset = 0U;
  std::vector<std::uint8_t> chunk_buf;
  while (offset < raw.total_bytes) {
    const std::uint64_t remaining = raw.total_bytes - offset;
    const auto to_read = static_cast<std::size_t>(
        remaining < kRawStreamChunkBytes ? remaining : kRawStreamChunkBytes);
    auto chunk_res = raw.read_chunk(offset, to_read);
    if (!chunk_res.has_value()) {
      return boost::asio::error::broken_pipe;
    }
    chunk_buf = std::move(chunk_res->data);
    if (chunk_buf.empty()) {
      return chunk_res->eof ? ec : boost::asio::error::broken_pipe;
    }
    offset += static_cast<std::uint64_t>(chunk_buf.size());
    header_res.body().data = chunk_buf.data();
    header_res.body().size = chunk_buf.size();
    header_res.body().more = !chunk_res->eof && offset < raw.total_bytes;

    http::write(stream, sr, ec);
    if (ec == http::error::need_buffer) {
      ec = {};
    } else if (ec) {
      return ec;
    }
  }

  if (!sr.is_done()) {
    header_res.body().data = nullptr;
    header_res.body().size = 0U;
    header_res.body().more = false;
    http::write(stream, sr, ec);
  }
  return ec;
}

// Writes an HttpResponse onto any synchronous Beast stream (plain TCP, TLS, or
// UDS). When HttpResponse::raw_stream is populated, streams chunks directly
// from RawCaptureStreamInfo::read_chunk with Content-Length (never buffering
// whole .bin files in RAM). RAII releases the stream on exit or disconnect.
template <typename SyncWriteStream>
[[nodiscard]] inline boost::beast::error_code write_http_response_sync(
    SyncWriteStream& stream, HttpResponse&& response, unsigned http_version,
    bool keep_alive, bool head_only) {
  namespace http = boost::beast::http;
  if (response.raw_stream.has_value()) {
    return write_raw_stream_response_sync(
        stream, response.status, response.content_type, response.correlation_id,
        *response.raw_stream, http_version, keep_alive, head_only);
  }

  boost::beast::error_code ec;
  http::response<http::string_body> res{http::int_to_status(response.status),
                                        http_version};
  res.set(http::field::content_type, response.content_type);
  res.set(http::field::cache_control, "no-store");
  if (!response.correlation_id.empty()) {
    res.set("X-Correlation-Id", response.correlation_id);
  }
  res.keep_alive(keep_alive);
  if (head_only) {
    res.content_length(response.body.size());
  } else {
    res.body() = std::move(response.body);
    res.prepare_payload();
  }
  http::write(stream, res, ec);
  return ec;
}

}  // namespace ws::details::transport

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_HTTP_STREAM_HELPERS_H_
