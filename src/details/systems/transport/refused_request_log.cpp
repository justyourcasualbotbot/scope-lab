#include "details/systems/transport/refused_request_log.h"

#include <poll.h>
#include <unistd.h>

#include <algorithm>
#include <cstddef>
#include <format>
#include <mutex>
#include <string>
#include <string_view>

#include "details/common/printable_text.h"

namespace ws::details::transport {

namespace {

constexpr std::size_t kMaxMethodLength = 16;
constexpr std::size_t kMaxPathLength = 200;

// Clients choose this text: no line breaks, no terminal codes, no flood.
[[nodiscard]] std::string harmless(std::string_view text,
                                   std::size_t max_length) {
  std::string out =
      ws::details::common::printable_text(text.substr(0, max_length));
  std::ranges::replace(out, ' ', '?');  // Blanks separate the parts of a line.
  if (text.size() > max_length) {
    out += "...";
  }
  return out.empty() ? "-" : out;
}

// Only the path: a query or the user part of a full URL can hold secrets.
[[nodiscard]] std::string_view path_of(std::string_view target) {
  return target.starts_with('/') ? target.substr(0, target.find_first_of("?#"))
                                 : std::string_view{};
}

}  // namespace

void RefusedRequestLog::refused(const RefusedRequest& request,
                                Clock::time_point now) {
  std::scoped_lock lock(mutex_);
  report_left_out_locked(now);
  if (left_out_ > 0U || !may_write_locked(now) ||
      !write_locked(
          std::format("[transport] refused {} {}: {} {} ({})\n",
                      harmless(request.method, kMaxMethodLength),
                      harmless(path_of(request.target), kMaxPathLength),
                      request.status, request.error_code,
                      request.correlation_id),
          now)) {
    ++left_out_;
  }
}

void RefusedRequestLog::report_left_out(Clock::time_point now) {
  std::scoped_lock lock(mutex_);
  report_left_out_locked(now);
}

void RefusedRequestLog::report_all() {
  std::scoped_lock lock(mutex_);
  written_.fill(std::nullopt);
  report_left_out_locked(Clock::now());
}

bool RefusedRequestLog::may_write_locked(Clock::time_point now) const {
  const auto& oldest = written_.at(oldest_);
  return !oldest.has_value() || now - *oldest >= kWindow;
}

bool RefusedRequestLog::write_locked(const std::string& line,
                                     Clock::time_point now) {
  if (!sink_(line)) {
    return false;
  }
  written_.at(oldest_) = now;
  oldest_ = (oldest_ + 1U) % kMaxLines;
  return true;
}

void RefusedRequestLog::report_left_out_locked(Clock::time_point now) {
  if (left_out_ > 0U && may_write_locked(now) &&
      write_locked(
          std::format("[transport] {} more refused requests are not shown\n",
                      left_out_),
          now)) {
    left_out_ = 0U;
  }
}

bool RefusedRequestLog::write_to_stderr(std::string_view line) {
  // A pipe that poll() calls writable takes PIPE_BUF bytes without waiting,
  // which is far more than one line. Without a reader it is writable, too.
  pollfd ready{.fd = STDERR_FILENO, .events = POLLOUT, .revents = 0};
  return ::poll(&ready, 1, 0) == 1 && ready.revents == POLLOUT &&
         ::write(STDERR_FILENO, line.data(), line.size()) > 0;
}

}  // namespace ws::details::transport
