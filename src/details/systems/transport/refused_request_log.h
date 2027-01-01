#ifndef SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_REFUSED_REQUEST_LOG_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_REFUSED_REQUEST_LOG_H_

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace ws::details::transport {

struct RefusedRequest {
  std::string_view correlation_id;
  std::string_view method;
  std::string_view target;  // Whatever follows the path is not written.
  std::uint16_t status = 0;
  std::string_view error_code;
};

// Writes one line on stderr for each refused request, so that the correlation
// ID a user reports can be found in the log. Clients decide how often this
// happens, so the number of lines is limited and a log that is not read fast
// enough loses lines instead of holding up the server. Thread-safe.
class RefusedRequestLog {
 public:
  using Clock = std::chrono::steady_clock;
  // Writes one line, or returns false when that would block.
  using Sink = std::function<bool(std::string_view line)>;

  static constexpr std::size_t kMaxLines = 20;
  static constexpr std::chrono::seconds kWindow{10};

  explicit RefusedRequestLog(Sink sink = write_to_stderr)
      : sink_(std::move(sink)) {}

  void refused(const RefusedRequest& request,
               Clock::time_point now = Clock::now());

  // Writes how many lines were left out, once the limit allows a line again.
  void report_left_out(Clock::time_point now = Clock::now());
  // The same without the limit, for the end of the server.
  void report_all();

 private:
  [[nodiscard]] static bool write_to_stderr(std::string_view line);
  [[nodiscard]] bool may_write_locked(Clock::time_point now) const;
  [[nodiscard]] bool write_locked(const std::string& line,
                                  Clock::time_point now);
  void report_left_out_locked(Clock::time_point now);

  std::mutex mutex_;
  Sink sink_;
  // When the last lines were written; oldest_ is overwritten next.
  std::array<std::optional<Clock::time_point>, kMaxLines> written_{};
  std::size_t oldest_ = 0;
  std::size_t left_out_ = 0;
};

}  // namespace ws::details::transport

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_TRANSPORT_REFUSED_REQUEST_LOG_H_
