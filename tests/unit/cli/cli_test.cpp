// scope-cli without a daemon: connection choice, argument checks and --set.

#include <boost/asio/buffer.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/local/stream_protocol.hpp>
#include <boost/asio/write.hpp>
#include <boost/beast/core/flat_buffer.hpp>
#include <boost/beast/http.hpp>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include "cli/cli_client.h"
#include "cli/cli_commands.h"
#include "cli/cli_error.h"
#include "cli/cli_profile.h"

namespace {

using ws::cli::Connection;
using ws::cli::ExitCode;
using EnvMap = std::map<std::string, std::string>;

[[nodiscard]] ws::cli::EnvLookup env_of(EnvMap values) {
  return [values = std::move(values)](
             const std::string& name) -> std::optional<std::string> {
    const auto it = values.find(name);
    return it == values.end() ? std::nullopt : std::optional(it->second);
  };
}

// A home directory with an optional ~/.config/scoped/cli.json.
class Home {
 public:
  Home() {
    std::string tmpl =
        (std::filesystem::temp_directory_path() / "scope_cli_XXXXXX").string();
    REQUIRE(::mkdtemp(tmpl.data()) != nullptr);
    root_ = tmpl;
  }
  ~Home() {
    std::error_code ec;
    std::filesystem::remove_all(root_, ec);
  }
  Home(const Home&) = delete;
  Home& operator=(const Home&) = delete;
  Home(Home&&) = delete;
  Home& operator=(Home&&) = delete;

  void write_config(const std::string& text) const {
    std::filesystem::create_directories(root_ / ".config/scoped");
    std::ofstream(root_ / ".config/scoped/cli.json") << text;
  }
  [[nodiscard]] std::string path(const std::string& name) const {
    return (root_ / name).string();
  }
  [[nodiscard]] EnvMap env(EnvMap extra = {}) const {
    extra.emplace("HOME", root_.string());
    return extra;
  }

 private:
  std::filesystem::path root_;
};

[[nodiscard]] Connection resolved(const ws::cli::ConnectionFlags& flags,
                                  const EnvMap& env) {
  auto res = ws::cli::resolve_connection(flags, env_of(env));
  INFO((res.has_value() ? "" : res.error().body.dump()));
  REQUIRE(res.has_value());
  return *res;
}

// The error message, after checking that it counts as a usage error.
[[nodiscard]] std::string refused(const ws::cli::ConnectionFlags& flags,
                                  const EnvMap& env) {
  const auto res = ws::cli::resolve_connection(flags, env_of(env));
  REQUIRE(!res.has_value());
  CHECK(res.error().exit_code == ExitCode::Usage);
  return res.error().body.at("message");
}

constexpr const char* kProfiles = R"({
  "default_profile": "bench",
  "profiles": {
    "bench": {"url": "https://bench:20700", "token_env": "BENCH_TOKEN",
              "tls_ca_cert": "~/ca.pem"},
    "tunnel": {"unix": "~/scoped.sock"}
  }
})";

struct CliRun {
  int exit_code = 0;
  std::string out;
  std::string err;
};

[[nodiscard]] CliRun run_cli(std::vector<std::string> args,
                             const EnvMap& env = {}) {
  std::vector<char*> argv;
  argv.reserve(args.size());
  for (auto& arg : args) {
    argv.push_back(arg.data());
  }
  std::ostringstream out;
  std::ostringstream err;
  const int code =
      ws::cli::run(std::span<char* const>(argv), env_of(env), out, err);
  return {.exit_code = code, .out = out.str(), .err = err.str()};
}

}  // namespace

TEST_CASE("parse_url accepts hosts, ports and IPv6 and rejects the rest",
          "[cli][url]") {
  const auto parsed = [](const std::string& url) {
    const auto res = ws::cli::parse_url(url);
    REQUIRE(res.has_value());
    return *res;
  };
  CHECK(parsed("http://127.0.0.1:20700") ==
        Connection{.host = "127.0.0.1", .port = "20700"});
  CHECK(parsed("https://bench.lan/") ==
        Connection{.tls = true, .host = "bench.lan", .port = "443"});
  const auto ipv6 = parsed("http://[::1]:8080/");
  CHECK(ipv6 == Connection{.host = "::1", .port = "8080"});
  CHECK(ipv6.describe() == "http://[::1]:8080");

  for (const char* bad :
       {"", "bench:20700", "ftp://bench", "http://",
        "http://bench:", "http://bench:0", "http://bench:70000",
        "http://bench:80x", "http://bench/api", "http://user@bench",
        "http://[::1", "http://[::1]x", "http://a b", "http://::1:80"}) {
    CAPTURE(bad);
    CHECK(!ws::cli::parse_url(bad).has_value());
  }
}

TEST_CASE("The daemon address comes from flags, environment, then profile",
          "[cli][connection]") {
  const Home home;
  home.write_config(kProfiles);
  const auto env = home.env({{"BENCH_TOKEN", "bench-secret"}});

  const Connection bench{.tls = true,
                         .host = "bench",
                         .port = "20700",
                         .token = "bench-secret",
                         .ca_cert = home.path("ca.pem")};
  CHECK(resolved({}, env) == bench);
  CHECK(resolved({.profile = "tunnel"}, env) ==
        Connection{.unix_path = home.path("scoped.sock")});

  auto with_env = env;
  with_env["SCOPED_URL"] = "http://127.0.0.1:1";
  with_env["SCOPED_UNIX"] = "";  // Empty counts as unset.
  CHECK(resolved({}, with_env) == Connection{.host = "127.0.0.1", .port = "1"});
  CHECK(resolved({.profile = "bench"}, with_env) == bench);
  CHECK(resolved({.unix_path = "/a.sock"}, with_env) ==
        Connection{.unix_path = "/a.sock"});

  with_env["SCOPED_UNIX"] = "/b.sock";
  CHECK(refused({}, with_env).contains("SCOPED_UNIX and SCOPED_URL"));
  CHECK(refused({.unix_path = "/a", .url = "http://b"}, env)
            .contains("--unix and --url"));
  CHECK(refused({.url = "http://b", .profile = "bench"}, env)
            .contains("--profile"));
}

TEST_CASE("Tokens follow the address and never travel unencrypted",
          "[cli][connection][security]") {
  const Home home;
  home.write_config(kProfiles);
  const auto env =
      home.env({{"BENCH_TOKEN", "bench-secret"}, {"SCOPED_TOKEN", "general"}});

  CHECK(resolved({.token = "flag"}, env).token == "flag");
  CHECK(resolved({}, env).token == "general");
  CHECK(resolved({.profile = "bench"}, env).token == "bench-secret");
  // A profile's secret is not sent to another address.
  CHECK(resolved({.url = "https://other"}, home.env({{"BENCH_TOKEN", "b"}}))
            .token.empty());
  CHECK(refused({}, home.env()).contains("BENCH_TOKEN"));
  // SCOPED_TOKEN may belong to another daemon.
  CHECK(refused({.profile = "bench"}, home.env({{"SCOPED_TOKEN", "general"}}))
            .contains("BENCH_TOKEN"));
  CHECK(resolved({.profile = "tunnel"}, env).token == "general");

  std::ofstream(home.path("token")) << "from-file\n";
  CHECK(resolved({.token_file = home.path("token")}, env).token == "from-file");
  CHECK(refused({.token_file = home.path("none")}, env).contains("none"));
  CHECK(
      refused({.token = "a", .token_file = "b"}, env).contains("--token-file"));
  CHECK(refused({.token = "a\r\nX-Evil: 1"}, env).contains("invalid"));

  CHECK(refused({.url = "http://bench:20700"}, env).contains("unencrypted"));
  CHECK(refused({.url = "http://127.evil.com"}, env).contains("unencrypted"));
  CHECK(resolved({.url = "http://127.0.0.1:20700"}, env).token == "general");
  CHECK(resolved({.url = "http://bench:20700"}, home.env()).token.empty());
  CHECK(refused({.url = "http://b", .ca_cert = "c"}, {}).contains("https"));
}

TEST_CASE("Mistakes in cli.json name the file and the key",
          "[cli][connection]") {
  const Home home;
  const auto env = home.env();
  CHECK(refused({.profile = "bench"}, env).contains("cli.json"));

  home.write_config(kProfiles);
  CHECK(refused({.profile = "nope"}, env).contains("no profile 'nope'"));
  for (const auto& [text, mentions] : std::map<std::string, std::string>{
           {"{ broken", "JSON"},
           {R"({"profile":{}})", "'profile'"},
           {R"({"default_profile":1})", "default_profile"},
           {R"({"default_profile":"a","profiles":{"a":{"token":"x"}}})",
            "'token'"},
           {R"({"default_profile":"a","profiles":{"a":{}}})", "exactly one"},
           {R"({"default_profile":"a","profiles":{"a":{"unix":7}}})", "a.unix"},
           {R"({"default_profile":"a","profiles":{"a":{"url":"b"}}})",
            "a.url"}}) {
    CAPTURE(text);
    home.write_config(text);
    CHECK(refused({}, env).contains(mentions));
  }
}

TEST_CASE("Without settings the first existing default socket is used",
          "[cli][connection]") {
  const Home home;
  const auto res = ws::cli::resolve_connection(
      {}, env_of(home.env({{"XDG_RUNTIME_DIR", home.path("run")}})));
  // A daemon may be running on this machine; both answers are right then.
  if (!res.has_value()) {
    CHECK(res.error().exit_code == ExitCode::Unreachable);
    CHECK(res.error().body.at("message").get<std::string>().contains(
        home.path("run/scoped/scoped.sock")));
  }
}

TEST_CASE("Option --set edits objects and channel or port entries",
          "[cli][set]") {
  const auto original = nlohmann::json::parse(R"({
    "num_samples": 4096,
    "channels": [{"channel": "A", "range_mv": 2000}, {"channel": "B"}],
    "digital_ports": [{"port": "PORT0", "enabled": false}],
    "trigger": {"mode": "auto", "digital_pin": 3}
  })");
  auto config = original;
  for (const char* setting :
       {"num_samples=100", "channels.A.range_mv=5000",
        "digital_ports.PORT0.enabled=true", "trigger.mode=single",
        "trigger.digital_pin=null", "trigger.threshold_v=-0.5"}) {
    CAPTURE(setting);
    CHECK(ws::cli::apply_setting(config, setting).has_value());
  }
  CHECK(config == nlohmann::json::parse(R"({
    "num_samples": 100,
    "channels": [{"channel": "A", "range_mv": 5000}, {"channel": "B"}],
    "digital_ports": [{"port": "PORT0", "enabled": true}],
    "trigger": {"mode": "single", "threshold_v": -0.5}
  })"));

  for (const char* bad : {"num_samples", "=1", "channels.E.range_mv=1",
                          "channels.A=1", "nope.x=1", "num_samples.x=1"}) {
    CAPTURE(bad);
    auto copy = original;
    CHECK(!ws::cli::apply_setting(copy, bad).has_value());
    CHECK(copy == original);
  }
}

TEST_CASE("Bad command lines exit 2 with a JSON error", "[cli][args]") {
  for (const auto& args : std::vector<std::vector<std::string>>{
           {},
           {"nope"},
           {"--nope", "status"},
           {"status", "extra"},
           {"status", "--set", "a=1"},
           {"status", "--pretty=1"},
           {"status", "--unix"},
           {"status", "--unix", "--pretty"},
           {"status", "--unix", "--", "/x"},
           {"status", "--", "--version"},
           {"--"},
           {"status", "--unix=/x", "--unix=/y"},
           {"cancel"},
           {"captures", ""},
           {"lock"},
           {"lock", "steal"},
           {"lock", "status", "--reason=x", "--unix=/x"},
           {"export", "../x", "--out=/tmp", "--unix=/x"},
           {"export", "/x", "--out=/tmp", "--unix=/x"},
           {"export", "..", "--out=/tmp", "--unix=/x"},
           {"lock", "status|release-admin"},
           {"analyze", "cap-1", "--unix=/x"},
           {"analyze", "cap-1", "--plugin=p", "--params=[]", "--unix=/x"},
           {"slice", "cap-1", "--from-ns=0", "--unix=/x"},
           {"slice", "cap-1", "--from-ns=0", "--to-ns=1ms", "--unix=/x"},
           {"export", "cap-1", "--unix=/x"},
           {"config", "--check", "--unix=/x"},
           {"config", "--set=a=1", "--file=b", "--unix=/x"},
           {"config", "--file=/nowhere.json", "--unix=/x"},
           {"capture", "--samples=-1", "--unix=/x"},
           {"capture", "--config={", "--unix=/x"},
           {"status", "--unix", std::string(200, 'x')}}) {
    CAPTURE(args);
    const auto res = run_cli(args);
    CHECK(res.exit_code == 2);
    CHECK(res.out.empty());
    const auto error = nlohmann::json::parse(res.err);
    CHECK(error.at("source") == "cli");
    CHECK(error.at("code") == "InvalidArgument");
    CHECK(error.contains("correlation_id"));
  }
  const auto help = run_cli({"capture", "--help"});
  CHECK(help.exit_code == 0);
  CHECK(help.out.contains("--request-id"));
  CHECK(run_cli({"--version"}).out.starts_with("scope-cli "));
}

TEST_CASE("The client gives up on a silent server and refuses odd replies",
          "[cli][client]") {
  const Home home;
  const std::string path = home.path("server.sock");
  boost::asio::io_context io;
  boost::asio::local::stream_protocol::acceptor server(io, path);
  const ws::cli::ApiClient client({.unix_path = path}, "test");

  // The kernel accepts the connection, but nobody answers.
  const auto silent =
      client.send({.target = "/x", .timeout = std::chrono::milliseconds(50)});
  REQUIRE(!silent.has_value());
  CHECK(silent.error().exit_code == ExitCode::Unreachable);
  CHECK(silent.error().body.at("code") == "RequestTimeout");
  server.accept();

  const auto download = [&](const std::string& reply) {
    // Stays open until the client is done, as its request is never read.
    boost::asio::local::stream_protocol::socket socket(io);
    std::jthread peer([&]() {
      server.accept(socket);
      boost::asio::write(socket, boost::asio::buffer(reply));
      socket.shutdown(boost::asio::socket_base::shutdown_send);
    });
    const auto res = client.download("/x", home.path("file"));
    peer.join();
    REQUIRE(!res.has_value());
    return res.error().body.at("code").get<std::string>();
  };
  CHECK(download("HTTP/1.1 200 OK\r\nContent-Length: 9\r\n\r\nhalf") ==
        "ConnectionLost");
  CHECK(download("HTTP/1.1 200 OK\r\n\r\nno length") == "InvalidResponse");
  CHECK(download("HTTP/1.1 204 No Content\r\n\r\n") == "InvalidResponse");
  CHECK(download("HTTP/1.1 502 Bad Gateway\r\nContent-Length: 0\r\n\r\n") ==
        "InvalidResponse");
}

TEST_CASE("An unreachable daemon exits 3", "[cli][args]") {
  const Home home;
  const auto res = run_cli({"status", "--unix", home.path("none.sock")});
  CHECK(res.exit_code == 3);
  CHECK(nlohmann::json::parse(res.err).at("code") == "ConnectionFailed");
  CHECK(res.err.contains("none.sock"));
}

TEST_CASE("Commands send what was given on the command line", "[cli][source]") {
  const Home home;
  const std::string path = home.path("server.sock");
  boost::asio::io_context io;
  boost::asio::local::stream_protocol::acceptor server(io, path);

  // The body of the one request a command sends.
  const auto sent_by = [&](std::vector<std::string> args) {
    args.insert(args.begin(), {"--unix", path});
    nlohmann::json body;
    std::jthread peer([&]() {
      boost::asio::local::stream_protocol::socket socket(io);
      server.accept(socket);
      boost::beast::flat_buffer buffer;
      boost::beast::http::request<boost::beast::http::string_body> request;
      boost::beast::http::read(socket, buffer, request);
      body = nlohmann::json::parse(request.body(), nullptr, false);
      boost::asio::write(
          socket, boost::asio::buffer(std::string(
                      "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\n{}")));
    });
    const CliRun res = run_cli(std::move(args));
    CHECK(res.exit_code == 0);
    peer.join();
    return body;
  };

  // Captures and analyses are labelled as made by an agent.
  CHECK(sent_by({"capture"}).at("source") == "agent");
  CHECK(sent_by({"analyze", "cap-1", "--plugin", "p"}).at("source") == "agent");

  // Nothing after "--" is an option.
  for (const std::string id :
       {"--help", "-h", "--pretty", "--holder-id", "--"}) {
    CAPTURE(id);
    const auto body = sent_by({"cancel", "--holder-id", "me", "--", id});
    CHECK(body == nlohmann::json{{"request_id", id}, {"holder_id", "me"}});
  }
}
