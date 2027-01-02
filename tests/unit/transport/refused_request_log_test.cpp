#include "details/systems/transport/refused_request_log.h"

#include <fcntl.h>
#include <unistd.h>

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace {

using std::chrono::seconds;
using ws::details::transport::RefusedRequest;
using ws::details::transport::RefusedRequestLog;

constexpr RefusedRequest kRequest{.correlation_id = "corr-7",
                                  .method = "PUT",
                                  .target = "/api/v1/config?dry_run=secret",
                                  .status = 409,
                                  .error_code = "ManualLockActive"};

struct Captured {
  std::vector<std::string> lines;
  bool blocked = false;
  RefusedRequestLog log{[this](std::string_view line) {
    if (!blocked) {
      lines.emplace_back(line);
    }
    return !blocked;
  }};
};

}  // namespace

TEST_CASE("A refused request is one line without anything secret",
          "[transport][log]") {
  Captured out;
  out.log.refused(kRequest);
  REQUIRE(out.lines.size() == 1);
  CHECK(out.lines[0] ==
        "[transport] refused PUT /api/v1/config: 409 ManualLockActive "
        "(corr-7)\n");

  for (const std::string_view target :
       {"/a\nb\x1b[2J\xff c#secret", "http://user:secret@host/x", "", "*"}) {
    auto request = kRequest;
    request.target = target;
    request.method = "G\r\nT";
    out.log.refused(request);
  }
  const std::string long_target = "/" + std::string(100000, 'x');
  auto request = kRequest;
  request.target = long_target;
  request.method = long_target;
  out.log.refused(request);
  REQUIRE(out.lines.size() == 6);
  CHECK(out.lines[1].starts_with("[transport] refused G??T /a?b?[2J??c: 409"));
  CHECK(out.lines[2].starts_with("[transport] refused G??T -: 409"));
  for (const auto& line : out.lines) {
    CAPTURE(line);
    CHECK(!line.contains("secret"));
    CHECK(line.size() < 400);
    CHECK(line.find('\n') == line.size() - 1U);
  }
}

TEST_CASE("Refused requests are limited and the rest is counted",
          "[transport][log]") {
  Captured out;
  const auto start = RefusedRequestLog::Clock::now();
  for (int i = 0; i < 1020; ++i) {
    out.log.refused(kRequest, start + seconds(i / 200));  // Within 6 s.
  }
  CHECK(out.lines.size() == 20);
  out.log.report_left_out(start + seconds(9));
  CHECK(out.lines.size() == 20);
  // Without a further request.
  out.log.report_left_out(start + seconds(10));
  REQUIRE(out.lines.size() == 21);
  CHECK(out.lines.back() ==
        "[transport] 1000 more refused requests are not shown\n");

  // Never more than 20 lines in any 10 s, the one with the count included.
  for (int i = 0; i < 100; ++i) {
    out.log.refused(kRequest, start + seconds(11));
  }
  CHECK(out.lines.size() == 40);
  out.log.report_all();
  CHECK(out.lines.back() ==
        "[transport] 81 more refused requests are not shown\n");
}

TEST_CASE("A log that nobody reads loses lines and not time",
          "[transport][log]") {
  Captured out;
  out.blocked = true;
  out.log.refused(kRequest);
  out.log.refused(kRequest);
  out.blocked = false;
  out.log.refused(kRequest);
  REQUIRE(out.lines.size() == 2);
  CHECK(out.lines[0] == "[transport] 2 more refused requests are not shown\n");
}

TEST_CASE("A log whose reader is gone loses lines and not the daemon",
          "[transport][log]") {
  const int original = ::dup(STDERR_FILENO);
  REQUIRE(original >= 0);
  // Makes a new pipe stderr and returns its read end.
  const auto new_stderr = [] {
    std::array<int, 2> fds{};
    REQUIRE(::pipe2(fds.data(), O_CLOEXEC) == 0);
    REQUIRE(::dup2(fds[1], STDERR_FILENO) >= 0);
    ::close(fds[1]);
    return fds[0];
  };
  RefusedRequestLog log;
  ::close(new_stderr());
  log.refused(kRequest);  // SIGPIPE would end this process.
  const int reader = new_stderr();
  log.refused(kRequest);
  REQUIRE(::dup2(original, STDERR_FILENO) >= 0);
  ::close(original);

  std::string text;
  std::array<char, 512> chunk{};
  for (ssize_t got = 0;
       (got = ::read(reader, chunk.data(), chunk.size())) > 0;) {
    text.append(chunk.data(), static_cast<std::size_t>(got));
  }
  ::close(reader);
  CHECK(
      text.starts_with("[transport] 1 more refused requests are not shown\n"
                       "[transport] refused PUT "));
}
