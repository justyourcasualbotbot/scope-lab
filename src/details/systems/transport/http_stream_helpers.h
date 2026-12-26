#ifndef SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_HTTP_STREAM_HELPERS_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_HTTP_STREAM_HELPERS_H_

#include <systems/acquisition/acquisition_types.h>
#include <systems/transport/transport_types.h>

#include <boost/asio/any_io_executor.hpp>
#include <boost/asio/bind_executor.hpp>
#include <boost/asio/buffer.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/write.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "details/common/json_helpers.h"
#include "details/systems/transport/api_dispatcher.h"
#include "details/systems/transport/api_error_mapper.h"
#include "details/systems/transport/dispatch_worker_pool.h"

namespace ws::details::transport {

inline constexpr std::size_t kRawStreamChunkBytes = 65536U;
inline constexpr std::uint16_t kHttpStatusClientClosedRequest = 499U;
// Pause before accepting again after a listener error such as EMFILE. The
// pending connection stays in the backlog, so retrying at once would spin.
inline constexpr std::chrono::milliseconds kAcceptRetryDelay{100};
// Write deadline for the last response of a connection during stop().
inline constexpr std::chrono::seconds kShutdownWriteTimeout{1};

// Runs an io_context worker until it is out of work. A handler exception drops
// that one operation instead of escaping the thread and terminating the
// process.
inline void run_io_context_guarded(boost::asio::io_context& ioc) {
  while (true) {
    try {
      ioc.run();
      return;
    } catch (const std::exception& ex) {
      std::cerr << "[transport] io worker caught exception: " << ex.what()
                << '\n';
    } catch (...) {
      std::cerr << "[transport] io worker caught unknown exception\n";
    }
  }
}

template <typename Body>
inline void set_beast_response_status(boost::beast::http::response<Body>& res,
                                      std::uint16_t status,
                                      unsigned http_version) {
  res.version(http_version);
  res.result(static_cast<unsigned>(status));
  if (status == kHttpStatusClientClosedRequest) {
    res.reason("Client Closed Request");
  }
}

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

// A repeated Host is ambiguous. It counts as missing, which is refused.
[[nodiscard]] inline std::string_view host_header_or_empty(
    const boost::beast::http::request<boost::beast::http::string_body>& req) {
  if (req.count(boost::beast::http::field::host) != 1U) {
    return {};
  }
  return beast_header_or_empty(req, boost::beast::http::field::host);
}

// No website may show the page in a frame, and no browser may guess a type.
template <typename Body>
inline void set_security_headers(boost::beast::http::response<Body>& res) {
  res.set("Content-Security-Policy", "frame-ancestors 'none'");
  res.set("X-Content-Type-Options", "nosniff");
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
      .host_header = std::string(host_header_or_empty(req)),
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
  http::response<http::string_body> res;
  set_beast_response_status(res, err.http_status, http_version);
  set_security_headers(res);
  res.set(http::field::content_type, "application/json");
  res.set(http::field::cache_control, "no-store");
  res.set("X-Correlation-Id", corr);
  res.keep_alive(keep_alive);
  res.body() =
      ws::details::common::dump_json_utf8_safe(serialize_api_error(err, corr));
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

[[nodiscard]] inline boost::beast::http::response<
    boost::beast::http::string_body>
make_beast_queue_full_response(std::string_view correlation_id,
                               unsigned http_version, bool keep_alive) {
  const MappedApiError err{
      .http_status = 503U,
      .code = "QueueFull",
      .message = "Transport dispatch worker queue is full; retry shortly",
      .source = "transport",
      .severity = ws::systems::transport::ApiErrorSeverity::Recoverable,
  };
  return make_beast_api_error_response(err, correlation_id, http_version,
                                       keep_alive);
}

[[nodiscard]] inline boost::beast::http::response<
    boost::beast::http::string_body>
build_beast_string_response(HttpResponse&& response, unsigned http_version,
                            bool keep_alive, bool head_only) {
  namespace http = boost::beast::http;
  http::response<http::string_body> res;
  set_beast_response_status(res, response.status, http_version);
  set_security_headers(res);
  res.set(http::field::content_type, response.content_type);
  res.set(http::field::cache_control, response.cache_control);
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
  return res;
}

[[nodiscard]] inline boost::beast::http::response<
    boost::beast::http::empty_body>
build_beast_raw_header_response(std::uint16_t status,
                                std::string_view content_type,
                                std::string_view correlation_id,
                                std::uint64_t total_bytes,
                                unsigned http_version, bool keep_alive) {
  namespace http = boost::beast::http;
  http::response<http::empty_body> res;
  set_beast_response_status(res, status, http_version);
  set_security_headers(res);
  res.set(http::field::content_type, content_type);
  res.set(http::field::cache_control, "no-store");
  if (!correlation_id.empty()) {
    res.set("X-Correlation-Id", correlation_id);
  }
  res.content_length(total_bytes);
  res.keep_alive(keep_alive);
  return res;
}

namespace detail {

template <typename StreamT, typename ArmTimeoutFn, typename CancelTimeoutFn,
          typename IsClosingFn, typename OnCompleteFn>
struct AsyncHttpResponseWriter
    : public std::enable_shared_from_this<AsyncHttpResponseWriter<
          StreamT, ArmTimeoutFn, CancelTimeoutFn, IsClosingFn, OnCompleteFn>> {
  AsyncHttpResponseWriter(StreamT& stream_ref,
                          boost::asio::any_io_executor strand_exec,
                          DispatchWorkerPool& pool_ref,
                          std::chrono::seconds timeout_dur, bool is_head,
                          ArmTimeoutFn arm_fn, CancelTimeoutFn cancel_fn,
                          IsClosingFn closing_fn, OnCompleteFn complete_fn)
      : stream(stream_ref),
        strand(std::move(strand_exec)),
        dispatch_pool(pool_ref),
        write_timeout(timeout_dur),
        head_only(is_head),
        arm_timeout(std::move(arm_fn)),
        cancel_timeout(std::move(cancel_fn)),
        is_closing(std::move(closing_fn)),
        on_complete(std::move(complete_fn)) {}

  void start_string_response(
      boost::beast::http::response<boost::beast::http::string_body> res) {
    if (is_closing()) {
      finish(boost::asio::error::operation_aborted);
      return;
    }
    auto& res_ref = string_res.emplace(std::move(res));
    arm_timeout(write_timeout);
    auto self = this->shared_from_this();
    boost::beast::http::async_write(
        stream, res_ref,
        boost::asio::bind_executor(
            strand,
            [self = std::move(self)](boost::beast::error_code ec, std::size_t) {
              self->cancel_timeout();
              self->finish(ec);
            }));
  }

  void start_raw_stream(HttpResponse&& response, unsigned http_version,
                        bool keep_alive) {
    if (is_closing()) {
      response.raw_stream.reset();
      finish(boost::asio::error::operation_aborted);
      return;
    }
    if (!response.raw_stream.has_value() || !response.raw_stream->read_chunk) {
      response.raw_stream.reset();
      start_string_response(make_beast_api_error_response(
          map_acquisition_error(ws::make_error(
              ws::systems::acquisition::AcquisitionErrorCode::PersistenceFailed,
              "Raw capture stream has no chunk reader",
              std::string("acquisition"))),
          response.correlation_id, http_version, keep_alive));
      return;
    }

    raw_stream = std::move(*response.raw_stream);
    total_bytes = raw_stream->total_bytes;
    auto& hdr_ref = raw_header_res.emplace(build_beast_raw_header_response(
        response.status, response.content_type, response.correlation_id,
        total_bytes, http_version, keep_alive));
    auto& sr_ref = raw_header_sr.emplace(hdr_ref);

    arm_timeout(write_timeout);
    auto self = this->shared_from_this();
    boost::beast::http::async_write_header(
        stream, sr_ref,
        boost::asio::bind_executor(
            strand,
            [self = std::move(self)](boost::beast::error_code ec, std::size_t) {
              self->cancel_timeout();
              if (ec || self->is_closing()) {
                self->raw_stream.reset();
                self->finish(ec ? ec : boost::asio::error::operation_aborted);
                return;
              }
              if (self->head_only || self->total_bytes == 0U) {
                self->raw_stream.reset();
                self->finish({});
                return;
              }
              self->read_next_chunk();
            }));
  }

  void read_next_chunk() {
    if (is_closing()) {
      raw_stream.reset();
      finish(boost::asio::error::operation_aborted);
      return;
    }
    if (offset >= total_bytes) {
      raw_stream.reset();
      finish({});
      return;
    }

    const std::uint64_t remaining = total_bytes - offset;
    const auto to_read = static_cast<std::size_t>(
        remaining < kRawStreamChunkBytes ? remaining : kRawStreamChunkBytes);
    const std::uint64_t read_offset = offset;

    auto self = this->shared_from_this();
    const bool posted = dispatch_pool.try_post(
        [self = std::move(self), read_offset, to_read]() mutable {
          const auto exec = self->strand;
          if (self->is_closing() || !self->raw_stream.has_value() ||
              !self->raw_stream->read_chunk) {
            boost::asio::post(exec, [self = std::move(self)]() {
              self->raw_stream.reset();
              self->finish(boost::asio::error::operation_aborted);
            });
            return;
          }
          auto chunk_res = self->raw_stream->read_chunk(read_offset, to_read);
          boost::asio::post(exec, [self = std::move(self),
                                   res = std::move(chunk_res)]() mutable {
            self->on_chunk_read(std::move(res));
          });
        },
        /*allow_over_capacity=*/true);

    if (!posted) {
      raw_stream.reset();
      finish(boost::asio::error::operation_aborted);
    }
  }

  void on_chunk_read(ws::systems::acquisition::AcquisitionResult<
                     ws::systems::acquisition::RawCaptureChunk>
                         chunk_res) {
    if (is_closing()) {
      raw_stream.reset();
      finish(boost::asio::error::operation_aborted);
      return;
    }
    if (!chunk_res.has_value()) {
      raw_stream.reset();
      finish(boost::asio::error::broken_pipe);
      return;
    }
    chunk_buf = std::move(chunk_res->data);
    if (chunk_buf.empty()) {
      const bool clean_eof = chunk_res->eof && offset == total_bytes;
      raw_stream.reset();
      finish(clean_eof ? boost::beast::error_code{}
                       : boost::asio::error::broken_pipe);
      return;
    }
    const std::uint64_t remaining = total_bytes - offset;
    if (static_cast<std::uint64_t>(chunk_buf.size()) > remaining) {
      raw_stream.reset();
      finish(boost::asio::error::broken_pipe);
      return;
    }

    offset += static_cast<std::uint64_t>(chunk_buf.size());
    arm_timeout(write_timeout);
    auto self = this->shared_from_this();
    boost::asio::async_write(
        stream, boost::asio::buffer(chunk_buf.data(), chunk_buf.size()),
        boost::asio::bind_executor(
            strand,
            [self = std::move(self)](boost::beast::error_code ec, std::size_t) {
              self->cancel_timeout();
              if (ec || self->is_closing()) {
                self->raw_stream.reset();
                self->finish(ec ? ec : boost::asio::error::operation_aborted);
                return;
              }
              self->read_next_chunk();
            }));
  }

  void finish(boost::beast::error_code ec) {
    raw_stream.reset();
    if (!completed) {
      completed = true;
      auto cb = std::move(on_complete);
      cb(ec);
    }
  }

  StreamT& stream;
  boost::asio::any_io_executor strand;
  DispatchWorkerPool& dispatch_pool;
  std::chrono::seconds write_timeout;
  bool head_only = false;
  bool completed = false;
  ArmTimeoutFn arm_timeout;
  CancelTimeoutFn cancel_timeout;
  IsClosingFn is_closing;
  OnCompleteFn on_complete;

  std::optional<boost::beast::http::response<boost::beast::http::string_body>>
      string_res;
  std::optional<ws::systems::acquisition::RawCaptureStreamInfo> raw_stream;
  std::optional<boost::beast::http::response<boost::beast::http::empty_body>>
      raw_header_res;
  std::optional<
      boost::beast::http::response_serializer<boost::beast::http::empty_body>>
      raw_header_sr;
  std::uint64_t total_bytes = 0U;
  std::uint64_t offset = 0U;
  std::vector<std::uint8_t> chunk_buf;
};

}  // namespace detail

// Asynchronously writes a pre-built Beast string_body response with a bounded
// write deadline. Must be invoked on `strand`.
template <typename StreamT, typename ArmTimeoutFn, typename CancelTimeoutFn,
          typename IsClosingFn, typename OnCompleteFn>
inline void async_write_beast_response(
    StreamT& stream, const boost::asio::any_io_executor& strand,
    DispatchWorkerPool& dispatch_pool,
    boost::beast::http::response<boost::beast::http::string_body> res,
    std::chrono::seconds write_timeout, ArmTimeoutFn&& arm_timeout,
    CancelTimeoutFn&& cancel_timeout, IsClosingFn&& is_closing,
    OnCompleteFn&& on_complete) {
  using Writer = detail::AsyncHttpResponseWriter<
      StreamT, std::decay_t<ArmTimeoutFn>, std::decay_t<CancelTimeoutFn>,
      std::decay_t<IsClosingFn>, std::decay_t<OnCompleteFn>>;
  auto writer =
      std::make_shared<Writer>(stream, strand, dispatch_pool, write_timeout,
                               false, std::forward<ArmTimeoutFn>(arm_timeout),
                               std::forward<CancelTimeoutFn>(cancel_timeout),
                               std::forward<IsClosingFn>(is_closing),
                               std::forward<OnCompleteFn>(on_complete));
  writer->start_string_response(std::move(res));
}

// Asynchronously writes an HttpResponse onto any Beast/Asio async stream
// (plain TCP, TLS, or UDS) with per-write deadlines. When
// HttpResponse::raw_stream is populated, streams 64 KiB chunks off the
// io_context via DispatchWorkerPool and guarantees RAII stream cleanup on EOF,
// error, timeout, or force_close(). Must be invoked on `strand`.
template <typename StreamT, typename ArmTimeoutFn, typename CancelTimeoutFn,
          typename IsClosingFn, typename OnCompleteFn>
inline void async_write_http_response(
    StreamT& stream, const boost::asio::any_io_executor& strand,
    DispatchWorkerPool& dispatch_pool, HttpResponse&& response,
    unsigned http_version, bool keep_alive, bool head_only,
    std::chrono::seconds write_timeout, ArmTimeoutFn&& arm_timeout,
    CancelTimeoutFn&& cancel_timeout, IsClosingFn&& is_closing,
    OnCompleteFn&& on_complete) {
  using Writer = detail::AsyncHttpResponseWriter<
      StreamT, std::decay_t<ArmTimeoutFn>, std::decay_t<CancelTimeoutFn>,
      std::decay_t<IsClosingFn>, std::decay_t<OnCompleteFn>>;
  auto writer = std::make_shared<Writer>(
      stream, strand, dispatch_pool, write_timeout, head_only,
      std::forward<ArmTimeoutFn>(arm_timeout),
      std::forward<CancelTimeoutFn>(cancel_timeout),
      std::forward<IsClosingFn>(is_closing),
      std::forward<OnCompleteFn>(on_complete));
  if (response.raw_stream.has_value()) {
    writer->start_raw_stream(std::move(response), http_version, keep_alive);
    return;
  }
  writer->start_string_response(build_beast_string_response(
      std::move(response), http_version, keep_alive, head_only));
}

}  // namespace ws::details::transport

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_HTTP_STREAM_HELPERS_H_
