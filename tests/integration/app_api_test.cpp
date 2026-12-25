// The scoped application through its public contract: ws::App in process and
// the real binary as a child process.

#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>
#include <user_api.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

// Include isolation: user code must not be able to reach system internals.
#if __has_include(<isystem.h>) || \
    __has_include(<systems/hardware/hardware_system.h>) || \
    __has_include(<ws/bus/bus.h>) || __has_include(<ws/config/config.h>) || \
    __has_include("details/platform/platform.h")
#error "scope_lab::app_api leaks internal include directories"
#endif

namespace {

using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

// A private copy of config/ with an ephemeral port, its own socket and no
// portmap script, laid out like an installed <root>/config.
class InstalledConfig {
 public:
  InstalledConfig() {
    std::string tmpl =
        (std::filesystem::temp_directory_path() / "scoped_app_XXXXXX").string();
    REQUIRE(::mkdtemp(tmpl.data()) != nullptr);
    root_ = tmpl;
    // The caller's environment must not decide the outcome.
    ::unsetenv("SCOPED_DATA_DIR");
    ::unsetenv("SCOPED_API_TOKEN");
    std::filesystem::copy("config", root_ / "config",
                          std::filesystem::copy_options::recursive);
    set("transport", "http_port", 0);
    set("transport", "uds_path", socket().string());
    set("acquisition", "max_samples_per_capture", 65536);
  }
  ~InstalledConfig() {
    std::error_code ec;
    std::filesystem::remove_all(root_, ec);
  }
  InstalledConfig(const InstalledConfig&) = delete;
  InstalledConfig& operator=(const InstalledConfig&) = delete;
  InstalledConfig(InstalledConfig&&) = delete;
  InstalledConfig& operator=(InstalledConfig&&) = delete;

  template <typename T>
  void set(const std::string& system, const std::string& key, const T& value) {
    const auto path = root_ / "config/systems" / (system + ".json");
    auto doc = nlohmann::json::parse(std::ifstream(path));
    doc["values"][key] = value;
    std::ofstream(path) << doc.dump(2);
  }

  [[nodiscard]] const std::filesystem::path& root() const { return root_; }
  [[nodiscard]] std::filesystem::path socket() const {
    return root_ / "s.sock";
  }
  [[nodiscard]] std::filesystem::path config_dir() const {
    return root_ / "config";
  }

 private:
  std::filesystem::path root_;
};

struct Reply {
  int status = 0;
  std::string body;
};

// Sends one HTTP request over a connected socket and closes it.
[[nodiscard]] Reply exchange(int fd, const std::string& method,
                             const std::string& target,
                             const std::string& body) {
  const std::string text =
      method + " " + target +
      " HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n"
      "Content-Length: " +
      std::to_string(body.size()) + "\r\n\r\n" + body;
  REQUIRE(::send(fd, text.data(), text.size(), MSG_NOSIGNAL) ==
          static_cast<ssize_t>(text.size()));
  std::string raw;
  std::array<char, 4096> chunk{};
  ssize_t got = 0;
  while ((got = ::recv(fd, chunk.data(), chunk.size(), 0)) > 0) {
    raw.append(chunk.data(), static_cast<std::size_t>(got));
  }
  ::close(fd);
  const auto split = raw.find("\r\n\r\n");
  REQUIRE(raw.starts_with("HTTP/1.1 "));
  REQUIRE(split != std::string::npos);
  return {.status = std::stoi(raw.substr(9, 3)), .body = raw.substr(split + 4)};
}

template <typename Address>
[[nodiscard]] int connect_to(int family, const Address& addr) {
  const int fd = ::socket(family, SOCK_STREAM | SOCK_CLOEXEC, 0);
  REQUIRE(fd >= 0);
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): POSIX API.
  const auto* generic = reinterpret_cast<const sockaddr*>(&addr);
  REQUIRE(::connect(fd, generic, sizeof(addr)) == 0);
  return fd;
}

[[nodiscard]] Reply request(const std::filesystem::path& socket_path,
                            const std::string& method,
                            const std::string& target,
                            const std::string& body = "") {
  sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  const std::string path = socket_path.string();
  REQUIRE(path.size() < sizeof(addr.sun_path));
  std::ranges::copy(path, std::begin(addr.sun_path));
  return exchange(connect_to(AF_UNIX, addr), method, target, body);
}

[[nodiscard]] Reply request(std::uint16_t port, const std::string& method,
                            const std::string& target) {
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(port);
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  return exchange(connect_to(AF_INET, addr), method, target, "");
}

// Raw reply to GET /api/v1/status, or empty while nothing listens. Has no
// assertions, so threads may call it.
[[nodiscard]] std::string try_get_status(
    const std::filesystem::path& socket_path) {
  sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  std::ranges::copy(socket_path.string().substr(0, sizeof(addr.sun_path) - 1U),
                    std::begin(addr.sun_path));
  const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  std::string raw;
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): POSIX API.
  const auto* generic = reinterpret_cast<const sockaddr*>(&addr);
  if (::connect(fd, generic, sizeof(addr)) == 0) {
    constexpr std::string_view kText =
        "GET /api/v1/status HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n";
    [[maybe_unused]] const ssize_t sent =
        ::send(fd, kText.data(), kText.size(), MSG_NOSIGNAL);
    std::array<char, 4096> chunk{};
    ssize_t got = 0;
    while ((got = ::recv(fd, chunk.data(), chunk.size(), 0)) > 0) {
      raw.append(chunk.data(), static_cast<std::size_t>(got));
    }
  }
  ::close(fd);
  return raw;
}

[[nodiscard]] ws::AppResult<ws::AppConfig> parse(
    std::vector<std::string> args) {
  std::vector<char*> argv;
  argv.reserve(args.size());
  for (auto& arg : args) {
    argv.push_back(arg.data());
  }
  return ws::parse_app_args(std::span<char* const>(argv));
}

struct ChildResult {
  int exit_code = -1;  // -1: killed by a signal.
  std::string output;  // stdout and stderr.
};

// Runs the scoped binary from cwd. When stop_signal is set, waits for the ready
// line, calls while_running and then sends the signal.
template <typename Fn>
[[nodiscard]] ChildResult run_scoped(const std::vector<std::string>& args,
                                     const std::filesystem::path& cwd,
                                     std::optional<int> stop_signal,
                                     const Fn& while_running) {
  std::vector<std::string> storage{SCOPED_BINARY};
  storage.insert(storage.end(), args.begin(), args.end());
  std::vector<char*> argv;
  argv.reserve(storage.size() + 1U);
  for (auto& arg : storage) {
    argv.push_back(arg.data());
  }
  argv.push_back(nullptr);

  std::array<int, 2> fds{};
  REQUIRE(::pipe2(fds.data(), O_CLOEXEC) == 0);
  const pid_t pid = ::fork();
  REQUIRE(pid >= 0);
  if (pid == 0) {
    if (::chdir(cwd.c_str()) == 0) {
      ::dup2(fds[1], STDOUT_FILENO);
      ::dup2(fds[1], STDERR_FILENO);
      ::execv(argv.front(), argv.data());
    }
    ::_exit(127);
  }
  ::close(fds[1]);
  // Never leaves a daemon behind, even when an assertion throws.
  struct ChildGuard {
    pid_t pid;
    int fd;
    ChildGuard(pid_t p, int f) : pid(p), fd(f) {}
    ChildGuard(const ChildGuard&) = delete;
    ChildGuard& operator=(const ChildGuard&) = delete;
    ChildGuard(ChildGuard&&) = delete;
    ChildGuard& operator=(ChildGuard&&) = delete;
    ~ChildGuard() {
      ::close(fd);
      if (pid > 0) {
        ::kill(pid, SIGKILL);
        ::waitpid(pid, nullptr, 0);
      }
    }
  } guard(pid, fds[0]);

  ChildResult out;
  std::array<char, 1024> chunk{};
  ssize_t got = 0;
  bool signalled = false;
  while ((got = ::read(fds[0], chunk.data(), chunk.size())) > 0) {
    out.output.append(chunk.data(), static_cast<std::size_t>(got));
    if (stop_signal.has_value() && !signalled &&
        out.output.contains(" node=")) {
      signalled = true;
      while_running();
      ::kill(pid, *stop_signal);
    }
  }
  int status = 0;
  REQUIRE(::waitpid(pid, &status, 0) == pid);
  guard.pid = 0;
  if (WIFEXITED(status)) {
    out.exit_code = WEXITSTATUS(status);
  }
  return out;
}

[[nodiscard]] ChildResult run_scoped(const std::vector<std::string>& args,
                                     const std::filesystem::path& cwd) {
  return run_scoped(args, cwd, std::nullopt, []() {});
}

}  // namespace

TEST_CASE("parse_app_args reads every flag and rejects bad input",
          "[app][args]") {
  CHECK(parse({}) == ws::AppConfig{});
  const ws::AppConfig expected{.config_path = "/etc/scoped",
                               .driver = "mock",
                               .profile = "5444DMSO",
                               .node_id = "bench-1"};
  CHECK(parse({"--config", "/etc/scoped", "--driver", "mock", "--profile",
               "5444DMSO", "--node-id", "bench-1"}) == expected);
  CHECK(parse({"--config=/etc/scoped", "--driver=mock", "--profile=5444DMSO",
               "--node-id=bench-1"}) == expected);

  for (const auto& bad : std::vector<std::vector<std::string>>{
           {"--port", "1"},
           {"config.json"},
           {"--driver"},
           {"--driver="},
           {"--driver", "--config"},
           {"--driver", "mock", "--driver", "pico"}}) {
    const auto res = parse(bad);
    REQUIRE(!res.has_value());
    CHECK(res.error().code == ws::AppErrorCode::InvalidArgument);
    CHECK(ws::exit_code(res.error().code) == 2);
  }
  CHECK(parse({"--node-id=--odd"}) == ws::AppConfig{.node_id = "--odd"});
  CHECK(ws::info_text("--help").value_or("").contains("--node-id"));
  CHECK(ws::info_text("--version").value_or("").starts_with("scoped "));
  CHECK(!ws::info_text("--driver").has_value());
}

TEST_CASE("App serves the API, stops cleanly and can start again",
          "[app][lifecycle]") {
  const InstalledConfig installed;
  std::filesystem::create_directories(installed.root() / "ui/dist");
  std::ofstream(installed.root() / "ui/dist/index.html") << "installed ui";
  const ws::AppConfig config{.config_path = installed.config_dir(),
                             .profile = "5444DMSO",
                             .node_id = "app-test"};
  ws::App app;
  CHECK(app.status() == ws::AppStatus{});
  CHECK(!app.endpoint().has_value());
  const auto early_stop = app.stop();
  REQUIRE(!early_stop.has_value());
  CHECK(early_stop.error().code == ws::AppErrorCode::NotRunning);

  for (int cycle = 0; cycle < 2; ++cycle) {
    CAPTURE(cycle);
    // The very first answer must already be right.
    std::string first_status;
    std::thread poller([&installed, &first_status]() {
      const auto begin = Clock::now();
      while (first_status.empty() &&
             Clock::now() - begin < std::chrono::seconds(5)) {
        first_status = try_get_status(installed.socket());
      }
    });
    const auto started = app.start(config);
    poller.join();
    REQUIRE(started.has_value());
    CAPTURE(first_status);
    CHECK(first_status.contains(R"("daemon_health":"healthy")"));
    CHECK(app.status() == ws::AppStatus{.running = true, .healthy_systems = 5});
    const auto endpoint = app.endpoint().value_or(
        ws::systems::transport::TransportEndpointInfo{});
    CHECK(endpoint.node_id == "app-test");
    CHECK(endpoint.bound_http_port != 0);
    CHECK(app.ready_line().contains("http://127.0.0.1:" +
                                    std::to_string(endpoint.bound_http_port)));
    const auto second = app.start(config);
    REQUIRE(!second.has_value());
    CHECK(second.error().code == ws::AppErrorCode::AlreadyRunning);

    // Relative ui_dist_dir and data_dir belong to the installation, not to the
    // working directory.
    CHECK(request(endpoint.bound_http_port, "GET", "/").body == "installed ui");
    const auto status = request(installed.socket(), "GET", "/api/v1/status");
    REQUIRE(status.status == 200);
    const auto json = nlohmann::json::parse(status.body);
    CHECK(json.at("node_id") == "app-test");
    CHECK(json.at("daemon_health") == "healthy");
    CHECK(ws::info_text("--version") ==
          "scoped " + json.at("version").get<std::string>() + "\n");
    const auto capture = request(installed.socket(), "POST", "/api/v1/capture",
                                 R"({"request_id":"one"})");
    CHECK(capture.status == 200);

    // Another thread asks for shutdown while this one waits.
    std::thread requester([&app]() {
      std::this_thread::sleep_for(milliseconds(20));
      app.request_shutdown();
    });
    const auto waited = app.wait_for_shutdown();
    requester.join();
    CHECK(waited.has_value());
    const auto stopped = app.stop();
    CHECK(stopped.has_value());
    CHECK(app.status() == ws::AppStatus{});
    CHECK(!std::filesystem::exists(installed.socket()));
  }
  CHECK(!std::filesystem::is_empty(installed.root() / "var/captures"));
}

TEST_CASE("App settings: flags beat user config, which beats system config",
          "[app][config]") {
  InstalledConfig installed;
  installed.set("transport", "node_id", "from-system");
  const auto node_id = [&installed](std::optional<std::string> flag) {
    const ws::AppConfig config{.config_path = installed.config_dir(),
                               .node_id = std::move(flag)};
    ws::App app;
    REQUIRE(app.start(config).has_value());
    const auto endpoint = app.endpoint().value_or(
        ws::systems::transport::TransportEndpointInfo{});
    return endpoint.node_id;  // Destroying a running App stops it.
  };
  CHECK(node_id(std::nullopt) == "from-system");
  std::ofstream(installed.config_dir() / "user.config.json")
      << R"({"transport":{"node_id":"from-user"}})";
  CHECK(node_id(std::nullopt) == "from-user");
  CHECK(node_id("from-flag") == "from-flag");

  ws::App app;
  const auto captures = installed.root() / "elsewhere";
  REQUIRE(::setenv("SCOPED_DATA_DIR", captures.c_str(), 1) == 0);
  const auto started = app.start({.config_path = installed.config_dir()});
  ::unsetenv("SCOPED_DATA_DIR");
  REQUIRE(started.has_value());
  CHECK(request(installed.socket(), "POST", "/api/v1/capture", "{}").status ==
        200);

  // stop() also releases a thread that is waiting for shutdown.
  std::atomic<bool> released{false};
  std::thread waiter([&app, &released]() {
    released.store(app.wait_for_shutdown().has_value() ||
                   !app.status().running);
  });
  std::this_thread::sleep_for(milliseconds(20));
  CHECK(app.stop().has_value());
  waiter.join();
  CHECK(released.load());
  CHECK(!std::filesystem::is_empty(captures));
}

TEST_CASE("App reports a released scope as degraded only on the API",
          "[app][status]") {
  const InstalledConfig installed;
  ws::App app;
  REQUIRE(app.start({.config_path = installed.config_dir()}).has_value());
  REQUIRE(request(installed.socket(), "POST", "/api/v1/hardware/release", "{}")
              .status == 200);
  const auto json = nlohmann::json::parse(
      request(installed.socket(), "GET", "/api/v1/status").body);
  CHECK(json.at("daemon_health") == "degraded");
  CHECK(json.at("systems").at("hardware").at("state") == "degraded");
  CHECK(json.at("systems").at("analysis").at("state") == "healthy");
  CHECK(app.stop().has_value());
}

TEST_CASE("App start failures name the cause and leave nothing running",
          "[app][errors]") {
  const InstalledConfig installed;
  ws::App app;
  const auto expect_failure = [&app](const ws::AppConfig& config,
                                     ws::AppErrorCode code,
                                     std::string_view mentions) {
    const auto res = app.start(config);
    REQUIRE(!res.has_value());
    CAPTURE(ws::format_app_error(res.error()));
    CHECK(res.error().code == code);
    CHECK(res.error().message.value_or("").contains(mentions));
    CHECK(app.status() == ws::AppStatus{});
  };

  expect_failure({.config_path = installed.root() / "missing.json"},
                 ws::AppErrorCode::ConfigNotFound, "missing.json");
  const auto broken = installed.root() / "broken.json";
  std::ofstream(broken) << "{ not json";
  expect_failure({.config_path = broken}, ws::AppErrorCode::ConfigInvalid,
                 "broken.json");
  std::ofstream(broken) << R"({"app":{},"systems":{}})";
  expect_failure({.config_path = broken}, ws::AppErrorCode::ConfigInvalid,
                 "systems.config");
  expect_failure({.config_path = installed.config_dir(), .driver = "nope"},
                 ws::AppErrorCode::SystemInitFailed, "hardware");

  // The last system fails: the socket path is taken by a regular file.
  std::ofstream(installed.socket()) << "occupied";
  expect_failure({.config_path = installed.config_dir()},
                 ws::AppErrorCode::SystemStartFailed, "transport");
  CHECK(std::filesystem::is_regular_file(installed.socket()));
  std::filesystem::remove(installed.socket());

  REQUIRE(app.start({.config_path = installed.config_dir()}).has_value());
  CHECK(app.stop().has_value());
}

TEST_CASE("scoped runs from any directory and exits cleanly on signals",
          "[app][binary]") {
  const InstalledConfig installed;
  const std::vector<std::string> args{"--config",
                                      installed.config_dir().string()};

  for (const int signal : {SIGTERM, SIGINT}) {
    CAPTURE(signal);
    Clock::time_point stop_begin;
    const auto res = run_scoped(args, "/", signal, [&]() {
      CHECK(request(installed.socket(), "GET", "/api/v1/status").status == 200);
      stop_begin = Clock::now();
    });
    CAPTURE(res.output);
    CHECK(res.exit_code == 0);
    CHECK(Clock::now() - stop_begin < std::chrono::seconds(5));
    CHECK(!std::filesystem::exists(installed.socket()));
  }

  // Without --config, ./config is found.
  CHECK(run_scoped({}, installed.root(), SIGTERM, []() {}).exit_code == 0);
}

TEST_CASE("scoped exit codes separate bad input from failures",
          "[app][binary]") {
  const InstalledConfig installed;
  const auto config = installed.config_dir().string();
  const auto version = run_scoped({"--version"}, "/");
  CHECK(version.exit_code == 0);
  CHECK(version.output == ws::info_text("--version"));
  CHECK(run_scoped({"--help"}, "/").exit_code == 0);

  const auto bad_flag = run_scoped({"--nope"}, "/");
  CHECK(bad_flag.exit_code == 2);
  CHECK(bad_flag.output.contains("InvalidArgument"));
  CHECK(run_scoped({"--config", "/nowhere"}, "/").exit_code == 2);

  const auto pico = run_scoped({"--config", config, "--driver", "pico"}, "/");
  CHECK(pico.exit_code == 1);
  CHECK(pico.output.contains("hardware"));
}
