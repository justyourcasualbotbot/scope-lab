#ifndef SCOPE_LAB_TESTS_SUPPORT_DAEMON_PROCESS_H_
#define SCOPE_LAB_TESTS_SUPPORT_DAEMON_PROCESS_H_

// The real scoped and scope-cli binaries as child processes. Needs the macros
// SCOPED_BINARY and SCOPE_CLI_BINARY.

#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <map>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "support/installed_config.h"
#include "support/json_schema_check.h"

namespace scope_lab::test_support {

using nlohmann::json;
using EnvMap = std::map<std::string, std::string>;

// A child process with only the given environment. stdout and stderr are
// separate pipes. With readers = false nobody ever reads them.
class Child {
 public:
  Child(std::vector<std::string> args, const EnvMap& env, bool readers = true) {
    std::vector<std::string> env_text;
    env_text.reserve(env.size());
    for (const auto& [name, value] : env) {
      env_text.push_back(std::format("{}={}", name, value));
    }
    auto argv = pointers(args);
    auto envp = pointers(env_text);
    std::array<int, 2> out{};
    std::array<int, 2> err{};
    REQUIRE(::pipe2(out.data(), O_CLOEXEC) == 0);
    REQUIRE(::pipe2(err.data(), O_CLOEXEC) == 0);
    if (!readers) {
      ::close(std::exchange(out[0], -1));
      ::close(std::exchange(err[0], -1));
    }
    pid_ = ::fork();
    REQUIRE(pid_ >= 0);
    if (pid_ == 0) {
      ::dup2(out[1], STDOUT_FILENO);
      ::dup2(err[1], STDERR_FILENO);
      ::execve(argv.front(), argv.data(), envp.data());
      ::_exit(127);
    }
    ::close(out[1]);
    ::close(err[1]);
    fds_ = {out[0], err[0]};
  }
  ~Child() {
    for (const int fd : fds_) {
      if (fd >= 0) {
        ::close(fd);
      }
    }
    if (pid_ > 0) {
      ::kill(pid_, SIGKILL);
      ::waitpid(pid_, nullptr, 0);
    }
  }
  Child(const Child&) = delete;
  Child& operator=(const Child&) = delete;
  Child(Child&&) = delete;
  Child& operator=(Child&&) = delete;

  // Reads both pipes until stdout contains a line or both are closed.
  void read(bool until_line) {
    std::array<bool, 2> open{fds_[0] >= 0, fds_[1] >= 0};
    while ((open[0] || open[1]) && !(until_line && text_[0].contains('\n'))) {
      std::array<pollfd, 2> polls{};
      for (std::size_t i = 0; i < 2; ++i) {
        polls.at(i) = {
            .fd = open.at(i) ? fds_.at(i) : -1, .events = POLLIN, .revents = 0};
      }
      ::poll(polls.data(), polls.size(), -1);
      for (std::size_t i = 0; i < 2; ++i) {
        if (polls.at(i).revents == 0) {
          continue;
        }
        std::array<char, 4096> chunk{};
        const auto got = ::read(fds_.at(i), chunk.data(), chunk.size());
        open.at(i) = got > 0;
        text_.at(i).append(chunk.data(),
                           static_cast<std::size_t>(std::max<ssize_t>(got, 0)));
      }
    }
  }
  void signal(int number) const { ::kill(pid_, number); }
  // Leaves the exit code for wait().
  [[nodiscard]] bool exited() const {
    siginfo_t info{};
    return ::waitid(P_PID, static_cast<id_t>(pid_), &info,
                    WEXITED | WNOHANG | WNOWAIT) == 0 &&
           info.si_pid == pid_;
  }

  // Reads the remaining output and returns the exit code, or -1 for a signal.
  [[nodiscard]] int wait() {
    read(false);
    int status = 0;
    REQUIRE(::waitpid(pid_, &status, 0) == pid_);
    pid_ = 0;
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
  }
  [[nodiscard]] const std::string& out() const { return text_[0]; }
  [[nodiscard]] const std::string& err() const { return text_[1]; }

 private:
  static std::vector<char*> pointers(std::vector<std::string>& items) {
    std::vector<char*> out;
    out.reserve(items.size() + 1U);
    for (auto& item : items) {
      out.push_back(item.data());
    }
    out.push_back(nullptr);
    return out;
  }

  pid_t pid_ = 0;
  std::array<int, 2> fds_{-1, -1};
  std::array<std::string, 2> text_;
};

// A running scoped --driver mock. The destructor kills it if stop() was not
// called.
class Daemon {
 public:
  explicit Daemon(const InstalledConfig& installed, EnvMap env = {})
      : child_({SCOPED_BINARY, "--driver", "mock", "--node-id", "e2e",
                "--config", installed.config_dir().string()},
               with_portmap(std::move(env), installed)) {
    child_.read(true);
    INFO(child_.err());
    REQUIRE(child_.out().contains(" ready http"));
    const auto host = child_.out().find("://") + 3U;
    const auto begin = child_.out().find(':', host) + 1U;
    port_ = child_.out().substr(begin, child_.out().find(' ', begin) - begin);
  }

  [[nodiscard]] const std::string& port() const { return port_; }
  // Everything logged so far; complete after stop().
  [[nodiscard]] const std::string& log() const { return child_.err(); }
  [[nodiscard]] int stop() {
    child_.signal(SIGTERM);
    return child_.wait();
  }

 private:
  static EnvMap with_portmap(EnvMap env, const InstalledConfig& installed) {
    env["PORTMAP_HOME"] = (installed.root() / "portmap").string();
    return env;
  }

  Child child_;
  std::string port_;
};

struct CliRun {
  int exit_code = -1;
  std::string out;
  std::string err;

  // The parsed reply of a command that must have worked.
  [[nodiscard]] json ok() const {
    INFO(err);
    REQUIRE(exit_code == 0);
    CHECK(err.empty());
    CHECK(std::ranges::count(out, '\n') == 1);  // Compact by default.
    return json::parse(out);
  }
  // The error code of a command that must have failed.
  [[nodiscard]] std::string failed(int expected_exit_code) const {
    INFO(out);
    INFO(err);
    CHECK(exit_code == expected_exit_code);
    CHECK(out.empty());
    const auto error = json::parse(err);
    for (const char* key :
         {"code", "message", "source", "correlation_id", "severity"}) {
      CHECK(error.contains(key));
    }
    return error.at("code");
  }
};

[[nodiscard]] inline CliRun cli(std::vector<std::string> args,
                                const EnvMap& env) {
  args.insert(args.begin(), SCOPE_CLI_BINARY);
  Child child(std::move(args), env);
  const int code = child.wait();
  return {.exit_code = code, .out = child.out(), .err = child.err()};
}

inline void check_schema(const json& value, const std::string& definition,
                         const std::string& file = "api.schema.json") {
  SchemaChecker checker;
  const auto problems = checker.check(value, file, definition);
  CAPTURE(definition, problems);
  CHECK(problems.empty());
}

struct HttpReply {
  int status = 0;
  std::string head;
  std::string body;

  // The parsed body of a request that must have worked.
  [[nodiscard]] json ok() const {
    INFO(body);
    REQUIRE(status == 200);
    return json::parse(body);
  }
  // The error code of a request that must have failed with this status.
  [[nodiscard]] std::string failed(int expected_status) const {
    INFO(body);
    CHECK(status == expected_status);
    const auto error = json::parse(body);
    check_schema(error, "ApiError", "common.schema.json");
    return error.at("code");
  }
};

// Sends one request over a new socket and reads the reply.
template <typename Address>
[[nodiscard]] HttpReply exchange(const Address& addr, const std::string& host,
                                 const std::string& method,
                                 const std::string& target,
                                 const std::string& body,
                                 const std::string& headers) {
  const auto* address = reinterpret_cast<const sockaddr*>(&addr);
  const int fd = ::socket(address->sa_family, SOCK_STREAM | SOCK_CLOEXEC, 0);
  REQUIRE(fd >= 0);
  REQUIRE(::connect(fd, address, sizeof(addr)) == 0);
  const std::string_view connection =
      headers.contains("Connection: ") ? "" : "Connection: close\r\n";
  const std::string request = std::format(
      "{} {} HTTP/1.1\r\nHost: {}\r\nContent-Length: {}\r\n"
      "{}{}\r\n{}",
      method, target, host, body.size(), connection, headers, body);
  // A refused upload may end early, with a reply.
  (void)::send(fd, request.data(), request.size(), MSG_NOSIGNAL);
  std::string reply;
  std::array<char, 4096> chunk{};
  for (ssize_t got = 0; (got = ::read(fd, chunk.data(), chunk.size())) > 0;) {
    reply.append(chunk.data(), static_cast<std::size_t>(got));
  }
  ::close(fd);
  INFO(reply);
  REQUIRE(reply.starts_with("HTTP/1.1 "));
  const auto split = reply.find("\r\n\r\n");
  REQUIRE(split != std::string::npos);
  return {.status = std::stoi(reply.substr(9, 3)),
          .head = reply.substr(0, split),
          .body = reply.substr(split + 4U)};
}

// What a browser or another client sends, over loopback HTTP. Headers end with
// a line break each.
[[nodiscard]] inline HttpReply http(const Daemon& daemon,
                                    const std::string& method,
                                    const std::string& target,
                                    const std::string& body = {},
                                    const std::string& headers = {}) {
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(static_cast<std::uint16_t>(std::stoi(daemon.port())));
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  return exchange(addr, "127.0.0.1:" + daemon.port(), method, target, body,
                  headers);
}

// The same over the Unix socket.
[[nodiscard]] inline HttpReply http_unix(const std::filesystem::path& socket,
                                         const std::string& method,
                                         const std::string& target,
                                         const std::string& headers = {}) {
  const std::string path = socket.string();
  sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  REQUIRE(path.size() < sizeof(addr.sun_path));
  path.copy(addr.sun_path, path.size());
  return exchange(addr, "localhost", method, target, {}, headers);
}

}  // namespace scope_lab::test_support

#endif  // SCOPE_LAB_TESTS_SUPPORT_DAEMON_PROCESS_H_
