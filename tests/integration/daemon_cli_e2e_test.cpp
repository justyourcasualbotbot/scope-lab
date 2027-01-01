// The real scoped and scope-cli binaries together: every command over a Unix
// socket, loopback HTTP, a forwarded connection and LAN HTTPS. Replies are
// checked against schemas/.

#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <limits>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "security/ephemeral_tls_cert.h"
#include "support/daemon_process.h"
#include "support/installed_config.h"

namespace {

using nlohmann::json;
using scope_lab::test_support::check_schema;
using scope_lab::test_support::Child;
using scope_lab::test_support::cli;
using scope_lab::test_support::Daemon;
using scope_lab::test_support::EnvMap;
using scope_lab::test_support::http;
using scope_lab::test_support::InstalledConfig;

[[nodiscard]] std::string read_file(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  REQUIRE(in);
  return {std::istreambuf_iterator<char>(in), {}};
}

template <typename T>
[[nodiscard]] T read_at(const std::string& bytes, std::size_t offset) {
  T value{};
  std::memcpy(&value, bytes.substr(offset, sizeof(T)).data(), sizeof(T));
  return value;
}

// Stands in for sshd with "ssh -R": listens on a loopback port or a Unix
// socket and passes connections on to the daemon's socket. Each connection
// breaks once the daemon has answered with more than reply_limit bytes.
class Forward {
 public:
  Forward(std::optional<std::filesystem::path> listen_path,
          std::filesystem::path target,
          std::size_t reply_limit = std::numeric_limits<std::size_t>::max())
      : target_(std::move(target)), reply_limit_(reply_limit) {
    if (listen_path.has_value()) {
      const auto addr = unix_address(*listen_path);
      listen_on(AF_UNIX, addr);
    } else {
      sockaddr_in addr{};
      addr.sin_family = AF_INET;
      addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
      listen_on(AF_INET, addr);
      socklen_t size = sizeof(addr);
      // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): POSIX.
      REQUIRE(::getsockname(listener_, reinterpret_cast<sockaddr*>(&addr),
                            &size) == 0);
      port_ = ntohs(addr.sin_port);
    }
    thread_ = std::thread([this]() { serve(); });
  }
  ~Forward() {
    stopping_.store(true);
    ::shutdown(listener_, SHUT_RDWR);
    thread_.join();
    ::close(listener_);
  }
  Forward(const Forward&) = delete;
  Forward& operator=(const Forward&) = delete;
  Forward(Forward&&) = delete;
  Forward& operator=(Forward&&) = delete;

  [[nodiscard]] std::uint16_t port() const { return port_; }

 private:
  static sockaddr_un unix_address(const std::filesystem::path& path) {
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::ranges::copy(path.string().substr(0, sizeof(addr.sun_path) - 1U),
                      std::begin(addr.sun_path));
    return addr;
  }

  template <typename Address>
  void listen_on(int family, const Address& addr) {
    listener_ = ::socket(family, SOCK_STREAM | SOCK_CLOEXEC, 0);
    REQUIRE(listener_ >= 0);
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): POSIX API.
    const auto* generic = reinterpret_cast<const sockaddr*>(&addr);
    REQUIRE(::bind(listener_, generic, sizeof(addr)) == 0);
    REQUIRE(::listen(listener_, 8) == 0);
  }

  void serve() const {
    while (!stopping_.load()) {
      const int client = ::accept4(listener_, nullptr, nullptr, SOCK_CLOEXEC);
      if (client < 0) {
        return;
      }
      const int daemon = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
      const auto addr = unix_address(target_);
      // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): POSIX.
      const auto* generic = reinterpret_cast<const sockaddr*>(&addr);
      if (::connect(daemon, generic, sizeof(addr)) == 0) {
        pump(client, daemon);
      }
      ::close(daemon);
      ::close(client);
    }
  }

  static bool send_all(int fd, std::string_view bytes) {
    while (!bytes.empty()) {
      const auto put = ::send(fd, bytes.data(), bytes.size(), MSG_NOSIGNAL);
      if (put <= 0) {
        return false;
      }
      bytes.remove_prefix(static_cast<std::size_t>(put));
    }
    return true;
  }

  void pump(int client, int daemon) const {
    std::array<pollfd, 2> polls{
        pollfd{.fd = client, .events = POLLIN, .revents = 0},
        pollfd{.fd = daemon, .events = POLLIN, .revents = 0}};
    std::array<char, 16384> chunk{};
    std::size_t replied = 0;
    while (::poll(polls.data(), polls.size(), 10000) > 0) {
      for (const auto& ready : polls) {
        if (ready.revents == 0) {
          continue;
        }
        const bool reply = ready.fd == daemon;
        const auto got = ::read(ready.fd, chunk.data(), chunk.size());
        if (got <= 0) {
          return;
        }
        replied += reply ? static_cast<std::size_t>(got) : 0U;
        if (replied > reply_limit_) {
          return;
        }
        if (!send_all(reply ? client : daemon,
                      {chunk.data(), static_cast<std::size_t>(got)})) {
          return;
        }
      }
    }
  }

  std::filesystem::path target_;
  std::size_t reply_limit_;
  int listener_ = -1;
  std::uint16_t port_ = 0;
  std::atomic<bool> stopping_{false};
  std::thread thread_;
};

}  // namespace

TEST_CASE("scope-cli runs every command and matches the wire schemas",
          "[e2e][cli]") {
  const InstalledConfig installed;
  Daemon daemon(installed);
  const EnvMap env{{"SCOPED_UNIX", installed.socket().string()}};
  const auto run = [&env](std::vector<std::string> args) {
    return cli(std::move(args), env);
  };

  const auto status = run({"status"}).ok();
  check_schema(status, "StatusResponse");
  CHECK(status.at("node_id") == "e2e");
  const auto capabilities = run({"capabilities"}).ok();
  check_schema(capabilities, "CapabilitiesResponse");
  CHECK(capabilities.at("auto_trigger_ms_max") == 60000);
  // This model has no EXT input.
  CHECK_FALSE(capabilities.at("trigger_sources").dump().contains("EXT"));
  const auto pretty = run({"status", "--pretty"});
  CHECK(pretty.exit_code == 0);
  CHECK(pretty.out.contains("\n  \"node_id\": \"e2e\""));

  // Reading, checking and changing the configuration.
  const auto before = run({"config"}).ok();
  check_schema(before, "HardwareConfigResponse");
  const auto checked =
      run({"config", "--check", "--set", "channels.A.range_mv=5000"}).ok();
  check_schema(checked, "UpdateHardwareConfigResponse");
  CHECK(checked.at("applied") == false);
  CHECK(run({"config"}).ok() == before);
  const auto applied = run({"config", "--set", "channels.A.range_mv=5000",
                            "--set", "digital_ports.PORT0.enabled=true"})
                           .ok();
  CHECK(applied.at("applied") == true);
  CHECK(applied.at("config").at("channels").at(0).at("range_mv") == 5000);
  CHECK(run({"config", "--set", "channels.A.range_mv=1"}).failed(1) ==
        "BadRequest");
  CHECK(run({"config", "--set", "nope=1"}).failed(1) == "BadRequest");
  // Refused by the oscilloscope, which names the field, also for a capture.
  for (const std::string command : {"config", "capture"}) {
    for (const auto& [setting, field] :
         {std::pair{"trigger.source=EXT", "trigger.source"},
          {"channels.B.range_mv=30", "channels[1].range_mv"}}) {
      const auto refused = run({command, "--set", setting});
      CAPTURE(command, setting);
      CHECK(refused.failed(1) == "ConfigInvalid");
      const auto error = json::parse(refused.err);
      check_schema(error, "ApiError", "common.schema.json");
      CHECK(error.value("field_path", "") == field);
    }
  }
  CHECK(run({"config", "--set", "num_samples=2048", "--expect-rev", "0"})
            .failed(1) == "ConfigRevisionMismatch");
  // The output of "config" is valid input for --file.
  const auto saved = installed.root() / "saved.json";
  std::ofstream(saved) << before.dump();
  const auto restored = run({"config", "--file", saved.string()}).ok();
  CHECK(restored.at("config") == before.at("config"));

  // Capturing. Settings given here do not change the configuration.
  const auto capture =
      run({"capture", "--samples", "8192", "--set",
           "digital_ports.PORT0.enabled=true", "--timeout-ms", "3000"})
          .ok();
  check_schema(capture, "CaptureResponse");
  CHECK(capture.at("metadata").at("num_samples") == 8192);
  CHECK(capture.at("request_id").get<std::string>().starts_with("cli-"));
  CHECK(run({"config"}).ok().at("config") == before.at("config"));
  const std::string id = capture.at("capture_id");
  const auto inline_config =
      run({"capture", "--config", before.at("config").dump(), "--request-id",
           "mine", "--no-persist"})
          .ok();
  CHECK(inline_config.at("request_id") == "mine");
  CHECK(run({"capture", "--expect-rev", "0"}).failed(1) ==
        "ConfigRevisionMismatch");
  CHECK(run({"cancel", "unknown"}).failed(1) == "CaptureNotFound");

  const auto list = run({"captures"}).ok();
  check_schema(list, "CaptureListResponse");
  CHECK(list.at("captures").size() == 2);
  for (const auto& item : list.at("captures")) {
    CHECK(item.at("source") == "agent");
    // Only the --no-persist one is temporary, even while the other is written.
    CHECK(item.at("temporary") == (item.at("capture_id") != id));
  }
  const auto metadata = run({"captures", id}).ok();
  check_schema(metadata, "CaptureMetadataResponse");
  CHECK(metadata.at("source") == "agent");
  CHECK(metadata.at("temporary") == false);
  CHECK(run({"captures", "cap-none"}).failed(1) == "CaptureNotFound");
  CHECK(run({"captures", "../x"}).failed(1) == "InvalidCaptureId");

  const auto slice =
      run({"slice", id, "--from-ns", "-1000", "--to-ns", "1000", "--bins", "8"})
          .ok();
  check_schema(slice, "EnvelopeResponse");
  CHECK(slice.at("bin_count") == 8);
  CHECK(!slice.contains("digital_rle"));
  const auto digital = run({"slice", id, "--from-ns=-1000", "--to-ns=1000",
                            "--channels", "PORT0", "--transitions"})
                           .ok();
  check_schema(digital, "EnvelopeResponse");
  CHECK(digital.at("analog").empty());
  CHECK(digital.contains("digital_rle"));
  CHECK(run({"slice", id, "--from-ns", "5", "--to-ns", "5"}).failed(1) ==
        "InvalidViewport");

  // The minimal preset builds without plugins.
  if (capabilities.at("plugins").empty()) {
    CHECK(run({"analyze", id, "--plugin", "basic_voltage"}).failed(1) ==
          "PluginNotFound");
  } else {
    const auto analysis =
        run({"analyze", id, "--plugin", "basic_voltage", "--params",
             R"({"channel":"A"})", "--from-ns", "0", "--to-ns", "100000"})
            .ok();
    check_schema(analysis, "AnalyzeResponse");
    CHECK(analysis.at("measurements").contains("v_rms"));
  }

  // A capture that cannot be written says so; one that was never to be
  // written does not.
  const auto all_written = [&run]() {
    const auto captures = run({"captures"}).ok().at("captures");
    return std::ranges::all_of(captures, [](const json& item) {
      return item.at("persisted") == true || item.at("temporary") == true;
    });
  };
  // Without this, one of the captures above could be the one that is lost.
  for (int i = 0; i < 250 && !all_written(); ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds{20});
  }
  REQUIRE(all_written());
  const auto data_dir = installed.root() / "var" / "captures";
  std::filesystem::remove_all(data_dir);
  std::ofstream(data_dir) << "a file where the folder should be";
  const std::string lost = run({"capture"}).ok().at("capture_id");
  json failed_save;
  for (int i = 0; i < 100 && !failed_save.contains("save_failed"); ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds{20});
    failed_save = run({"captures", lost}).ok();
  }
  check_schema(failed_save, "CaptureMetadataResponse");
  CHECK(failed_save.value("save_failed", false));
  CHECK(failed_save.at("temporary") == true);
  const auto after_failure = run({"captures"}).ok();
  check_schema(after_failure, "CaptureListResponse");
  for (const auto& item : after_failure.at("captures")) {
    CHECK(item.value("save_failed", false) == (item.at("capture_id") == lost));
  }
  std::filesystem::remove(data_dir);

  const auto lock = run({"lock", "status"}).ok();
  CHECK(lock.at("mode") == "observe");
  check_schema(run({"lock", "release-admin", "--reason", "test"}).ok(),
               "LockResponse");
  const auto released = run({"hardware", "release"}).ok();
  check_schema(released, "HardwareLifecycleResponse");
  CHECK(released.at("released") == true);
  CHECK(run({"capture"}).failed(1) == "HardwareReleased");
  check_schema(run({"hardware", "acquire"}).ok(), "HardwareLifecycleResponse");

  CHECK(daemon.stop() == 0);
  const auto no_daemon = run({"capture"});
  CHECK(no_daemon.failed(3) == "ConnectionFailed");
  CHECK(!no_daemon.err.contains("--request-id"));
}

TEST_CASE("scope-cli export saves the capture exactly as the daemon stored it",
          "[e2e][cli][export]") {
  InstalledConfig installed;
  installed.set("acquisition", "max_samples_per_capture", 2000000);
  Daemon daemon(installed);
  const EnvMap env{{"SCOPED_UNIX", installed.socket().string()}};
  const auto capture = cli({"capture", "--samples", "2000000"}, env).ok();
  const std::string id = capture.at("capture_id");
  const auto out = installed.root() / "new/dir";

  const auto result = cli({"export", id, "--out", out.string()}, env).ok();
  const auto bin = out / (id + ".bin");
  CHECK(result.at("bin") == bin.string());
  // The layout documented in docs/api_projection.md: a 64-byte header, then
  // one int16 plane per channel.
  CHECK(result.at("bin_bytes") == 64 + (2000000 * 2));
  const auto bytes = read_file(bin);
  CHECK(bytes.starts_with("SCOPBIN1"));
  CHECK(read_at<std::uint64_t>(bytes, 16) == 2000000);
  CHECK(read_at<std::uint64_t>(bytes, 24) == 4000000);
  CHECK(read_at<std::uint32_t>(bytes, 32) == 1);
  std::int16_t highest = std::numeric_limits<std::int16_t>::min();
  for (std::size_t i = 64; i < bytes.size(); i += 2) {
    highest = std::max(highest, read_at<std::int16_t>(bytes, i));
  }
  const auto& scale = capture.at("metadata").at("analog_scales").at(0);
  const double max_v = capture.at("analog_stats").at(0).at("max_v");
  const double volts = highest * scale.at("volts_per_count").get<double>();
  CHECK(std::abs(volts - max_v) < 1e-9);
  const auto sidecar = json::parse(read_file(out / (id + ".json")));
  check_schema(sidecar, "CaptureRawSidecar");
  CHECK(sidecar.at("source") == "agent");
  CHECK(std::ranges::distance(std::filesystem::directory_iterator(out)) == 2);

  CHECK(cli({"export", "cap-none", "--out", (out / "x").string()}, env)
            .failed(1) == "CaptureNotFound");
  CHECK(!std::filesystem::exists(out / "x"));
  CHECK(cli({"export", id, "--out", "/dev/null/x"}, env).failed(1) ==
        "FileWriteFailed");

  // A connection that breaks during the download leaves no files behind.
  const auto tunnel = installed.root() / "tunnel.sock";
  {
    const Forward broken(tunnel, installed.socket(), 100000);
    const auto cut = installed.root() / "cut";
    CHECK(cli({"export", id, "--out", cut.string(), "--unix", tunnel.string()},
              {})
              .failed(3) == "ConnectionLost");
    CHECK(std::filesystem::is_empty(cut));
  }
  // So does a target that cannot be replaced.
  const auto blocked = installed.root() / "blocked";
  std::filesystem::create_directories(blocked / (id + ".bin/x"));
  CHECK(cli({"export", id, "--out", blocked.string()}, env).failed(1) ==
        "FileWriteFailed");
  CHECK(std::ranges::distance(std::filesystem::directory_iterator(blocked)) ==
        1);

  // Stopping the daemon finishes writing its own copy.
  CHECK(daemon.stop() == 0);
  CHECK(bytes == read_file(installed.root() / "var/captures" / (id + ".bin")));
}

TEST_CASE("Only the lock holder hands the oscilloscope over",
          "[e2e][cli][lock]") {
  const InstalledConfig installed;
  Daemon daemon(installed);
  const EnvMap env{{"SCOPED_UNIX", installed.socket().string()}};
  const std::string url = "http://127.0.0.1:" + daemon.port();
  const auto run = [&env](std::vector<std::string> args) {
    return cli(std::move(args), env);
  };

  check_schema(http(daemon, "POST", "/api/v1/lock",
                    R"({"action":"acquire","holder_id":"ui"})")
                   .ok(),
               "LockResponse");

  // The same over the local socket and over HTTP.
  for (const auto& route :
       {std::vector<std::string>{}, std::vector<std::string>{"--url", url}}) {
    for (const std::string action : {"release", "acquire"}) {
      std::vector<std::string> args{"hardware", action};
      args.insert(args.end(), route.begin(), route.end());
      const auto refused = run(args);
      CHECK(refused.failed(1) == "ManualLockActive");
      CHECK(refused.err.contains("scope-cli lock release-admin"));
      args.insert(args.end(), {"--holder-id", "someone-else"});
      CHECK(run(args).failed(1) == "ManualLockActive");
      args.back() = "ui";
      const auto done = run(args).ok();
      check_schema(done, "HardwareLifecycleResponse");
      CHECK(done.at("released") == (action == "release"));
    }
  }

  // The administrator's way.
  CHECK(run({"hardware", "release"}).failed(1) == "ManualLockActive");
  check_schema(run({"lock", "release-admin"}).ok(), "LockResponse");
  check_schema(run({"hardware", "release"}).ok(), "HardwareLifecycleResponse");
  check_schema(run({"hardware", "acquire"}).ok(), "HardwareLifecycleResponse");
  CHECK(daemon.stop() == 0);
}

TEST_CASE("scope-cli finds the daemon by URL, profile and default socket",
          "[e2e][cli][connection]") {
  InstalledConfig installed;
  // Without /run/scoped the daemon falls back to XDG_RUNTIME_DIR.
  installed.set("transport", "uds_path", "/proc/scoped/scoped.sock");
  const EnvMap runtime{{"XDG_RUNTIME_DIR", installed.root().string()}};
  Daemon daemon(installed, runtime);
  const std::string url = "http://127.0.0.1:" + daemon.port();

  CHECK(cli({"status", "--url", url}, {}).ok().at("node_id") == "e2e");
  CHECK(cli({"--url=" + url, "status"}, {}).ok().at("node_id") == "e2e");
  CHECK(cli({"status"}, {{"SCOPED_URL", url}}).ok().at("node_id") == "e2e");
  if (!std::filesystem::exists("/run/scoped/scoped.sock")) {
    CHECK(cli({"status"}, runtime).ok().at("node_id") == "e2e");
  }

  const EnvMap home{{"HOME", installed.root().string()}};
  std::filesystem::create_directories(installed.root() / ".config/scoped");
  std::ofstream(installed.root() / ".config/scoped/cli.json") << json{
      {"default_profile", "bench"}, {"profiles", {{"bench", {{"url", url}}}}}};
  CHECK(cli({"status"}, home).ok().at("node_id") == "e2e");
  CHECK(cli({"status", "--profile", "bench"}, home).ok().at("node_id") ==
        "e2e");
  CHECK(daemon.stop() == 0);
}

TEST_CASE("A capture survives a tunnel that breaks before the reply",
          "[e2e][cli][tunnel]") {
  const InstalledConfig installed;
  Daemon daemon(installed);
  const auto remote_socket = installed.root() / "remote.sock";

  std::string request_id;
  {
    const Forward broken(remote_socket, installed.socket(), 0);
    const auto lost = cli({"capture", "--unix", remote_socket.string()}, {});
    CHECK(lost.failed(3) == "ConnectionLost");
    // The error says how to continue, also when no ID was chosen.
    request_id = json::parse(lost.err).at("request_id");
    CHECK(lost.err.contains("--request-id " + request_id));
  }
  std::filesystem::remove(remote_socket);

  const Forward socket(remote_socket, installed.socket());
  const auto found = cli({"capture", "--unix", remote_socket.string(),
                          "--request-id", request_id},
                         {})
                         .ok();
  CHECK(found.at("deduplicated") == true);
  const Forward tcp(std::nullopt, installed.socket());
  const std::string url = "http://127.0.0.1:" + std::to_string(tcp.port());
  const auto list = cli({"captures", "--url", url}, {}).ok();
  REQUIRE(list.at("captures").size() == 1);
  CHECK(list.at("captures").at(0).at("capture_id") == found.at("capture_id"));
  CHECK(daemon.stop() == 0);
}

TEST_CASE("LAN mode needs TLS, a token and an allowed address",
          "[e2e][cli][lan]") {
  InstalledConfig installed;
  const auto cert =
      scope_lab::test_support::generate_ephemeral_self_signed_cert(
          installed.root());
  installed.set("transport", "mode", "lan");
  installed.set("transport", "bind_host", "0.0.0.0");
  installed.set("transport", "tls_enabled", true);
  installed.set("transport", "tls_cert_path", cert.cert_path.string());
  installed.set("transport", "tls_key_path", cert.key_path.string());

  // Without a token the daemon refuses to start.
  Child refused({SCOPED_BINARY, "--config", installed.config_dir().string()},
                {});
  CHECK(refused.wait() == 1);
  CHECK(refused.err().contains("SCOPED_API_TOKEN"));

  const EnvMap secret{{"SCOPED_API_TOKEN", "lan-secret"}};
  {
    Daemon daemon(installed, secret);
    const std::string url = "https://127.0.0.1:" + daemon.port();
    const std::string ca = cert.cert_path.string();
    const EnvMap env{{"SCOPED_URL", url}, {"SCOPED_TOKEN", "lan-secret"}};

    CHECK(cli({"status", "--ca-cert", ca}, env).ok().at("transport_mode") ==
          "lan");
    const auto capture = cli({"capture", "--ca-cert", ca}, env).ok();
    const auto out = installed.root() / "export";
    CHECK(cli({"export", capture.at("capture_id"), "--out", out.string(),
               "--ca-cert", ca},
              env)
              .ok()
              .at("bin_bytes") == 64 + (4096 * 2));
    check_schema(cli({"lock", "release-admin", "--ca-cert", ca}, env).ok(),
                 "LockResponse");

    const auto profiles = installed.root() / ".config/scoped/cli.json";
    std::filesystem::create_directories(profiles.parent_path());
    std::ofstream(profiles)
        << json{{"profiles",
                 {{"lab",
                   {{"url", "https://localhost:" + daemon.port()},
                    {"token_env", "LAB_TOKEN"},
                    {"tls_ca_cert", ca}}}}}};
    CHECK(
        cli({"status", "--profile", "lab"},
            {{"HOME", installed.root().string()}, {"LAB_TOKEN", "lan-secret"}})
            .ok()
            .at("node_id") == "e2e");

    CHECK(cli({"status", "--url", url, "--ca-cert", ca}, {}).failed(1) ==
          "Unauthorized");
    CHECK(cli({"status", "--ca-cert", ca, "--token", "wrong"}, env).failed(1) ==
          "Unauthorized");
    // The certificate is not trusted by default.
    CHECK(cli({"status"}, env).failed(3) == "TlsFailed");
    CHECK(cli({"status", "--ca-cert", "/nowhere.pem"}, env).failed(2) ==
          "InvalidCliConfig");
    // The certificate does not cover this name, although it is trusted.
    CHECK(cli({"status", "--ca-cert", ca, "--url",
               "https://127.0.0.2:" + daemon.port()},
              env)
              .failed(3) == "TlsFailed");
    CHECK(daemon.stop() == 0);
  }

  installed.set("transport", "allowed_cidrs", json::array({"10.0.0.0/8"}));
  Daemon daemon(installed, secret);
  // Closed before the TLS handshake, so no error code can be sent.
  CHECK(cli({"status", "--url", "https://127.0.0.1:" + daemon.port(),
             "--ca-cert", cert.cert_path.string(), "--token", "lan-secret"},
            {})
            .failed(3) == "TlsFailed");
  // The local socket keeps working.
  CHECK(cli({"status", "--unix", installed.socket().string()}, {})
            .ok()
            .at("node_id") == "e2e");
  CHECK(daemon.stop() == 0);
}
