// Settings profiles and the log of refused requests with the real scoped and
// scope-cli binaries. Replies and events are checked against schemas/.

#include <sys/stat.h>

#include <boost/asio/connect.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/websocket.hpp>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "support/daemon_process.h"
#include "support/installed_config.h"

namespace {

using scope_lab::test_support::check_schema;
using scope_lab::test_support::Child;
using scope_lab::test_support::cli;
using scope_lab::test_support::Daemon;
using scope_lab::test_support::EnvMap;
using scope_lab::test_support::http;
using scope_lab::test_support::http_unix;
using scope_lab::test_support::HttpReply;
using scope_lab::test_support::InstalledConfig;
using scope_lab::test_support::json;

const std::string kProfiles = "/api/v1/settings-profiles";

[[nodiscard]] HttpReply change(const Daemon& daemon, const std::string& action,
                               const json& body) {
  return http(daemon, "POST", kProfiles + "/" + action, body.dump());
}

[[nodiscard]] json config_of(const Daemon& daemon) {
  return http(daemon, "GET", "/api/v1/config").ok().at("config");
}

[[nodiscard]] std::string read_file(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  REQUIRE(in);
  return {std::istreambuf_iterator<char>(in), {}};
}

[[nodiscard]] json with_samples(json config, int samples) {
  config["num_samples"] = samples;
  return config;
}

// A browser that listens to /ws/stream.
class Listener {
 public:
  explicit Listener(const Daemon& daemon) : stream_(ioc_) {
    namespace beast = boost::beast;
    auto& layer = beast::get_lowest_layer(stream_);
    layer.connect({boost::asio::ip::address_v4::loopback(),
                   static_cast<std::uint16_t>(std::stoi(daemon.port()))});
    const std::string ticket =
        http(daemon, "POST", "/api/v1/auth/ws-ticket", "{}").ok().at("ticket");
    stream_.handshake("127.0.0.1:" + daemon.port(),
                      "/ws/stream?ticket=" + ticket);
  }

  // The next event of this type; CTest ends a wait that never does.
  [[nodiscard]] json next(std::string_view type) {
    while (true) {
      boost::beast::flat_buffer buffer;
      stream_.read(buffer);
      auto event = json::parse(boost::beast::buffers_to_string(buffer.data()));
      if (event.at("type") == type) {
        return event;
      }
    }
  }

 private:
  boost::asio::io_context ioc_;
  boost::beast::websocket::stream<boost::asio::ip::tcp::socket> stream_;
};

}  // namespace

TEST_CASE("Settings profiles work from the command line and last a restart",
          "[e2e][profiles]") {
  const InstalledConfig installed;
  const auto file = installed.root() / "var/settings_profiles.json";
  const EnvMap env{{"SCOPED_UNIX", installed.socket().string()}};
  const auto run = [&env](std::vector<std::string> args) {
    args.insert(args.begin(), "settings");
    return cli(std::move(args), env);
  };
  json saved;
  {
    Daemon daemon(installed);
    auto list = run({"list"}).ok();
    CHECK(list.at("active") == "Default");
    CHECK(list.at("matches_active_settings") == true);
    CHECK(list.at("profiles") ==
          json::array(
              {{{"name", "Default"}, {"built_in", true}, {"active", true}}}));
    for (const auto& channel : config_of(daemon).at("channels")) {
      CHECK(channel.at("range_mv") == 10000);
    }

    Listener browser(daemon);
    const auto set_samples = [&env](int samples) {
      return cli({"config", "--set", "num_samples=" + std::to_string(samples)},
                 env)
          .ok();
    };
    set_samples(1000);
    CHECK(run({"list"}).ok().at("matches_active_settings") == false);
    CHECK(run({"save", "Bench"}).failed(1) == "SettingsProfileNotFound");
    const auto created = run({"save", "Bench", "--new"}).ok();
    CHECK(created.at("active") == "Bench");
    CHECK(created.at("matches_active_settings") == true);
    CHECK(created.at("profiles").size() == 2);
    const auto event = browser.next("settings_profiles.changed");
    check_schema(event, "WsSettingsProfilesChangedEvent",
                 "ws_events.schema.json");
    CHECK(event.at("payload").at("active") == "Bench");

    CHECK(run({"save", "bench", "--new"}).failed(1) == "SettingsProfileExists");
    set_samples(2000);
    CHECK(run({"save", "bench"}).ok().at("active") == "Bench");
    CHECK(run({"save", "Gone", "--new"}).ok().at("profiles").size() == 3);
    // Deleting the active profile goes back to Default.
    const auto deleted = run({"delete", "Gone"}).ok();
    CHECK(deleted.at("active") == "Default");
    CHECK(deleted.at("matches_active_settings") == true);
    CHECK(run({"use", "BENCH"}).ok().at("active") == "Bench");
    saved = config_of(daemon);
    CHECK(saved.at("num_samples") == 2000);

    // Neither of these touches a profile.
    set_samples(3000);
    CHECK(http(daemon, "PUT", "/api/v1/config?dry_run=true",
               json{{"config", with_samples(saved, 4000)}}.dump())
              .ok()
              .at("applied") == false);
    list = run({"list"}).ok();
    CHECK(list.at("active") == "Bench");
    CHECK(list.at("matches_active_settings") == false);

    CHECK(run({"use"}).failed(2) == "InvalidArgument");
    CHECK(run({"list", "x"}).failed(2) == "InvalidArgument");
    CHECK(run({"use", "x", "--new"}).failed(2) == "InvalidArgument");
    CHECK(daemon.stop() == 0);
  }
  struct ::stat info{};
  REQUIRE(::stat(file.c_str(), &info) == 0);
  CHECK((info.st_mode & 0777U) == 0600U);

  Daemon daemon(installed);
  CHECK(config_of(daemon) == saved);
  const auto list = http(daemon, "GET", kProfiles).ok();
  check_schema(list, "SettingsProfileListResponse");
  CHECK(list.at("active") == "Bench");
  CHECK(http(daemon, "GET", "/api/v1/status").ok().at("daemon_health") ==
        "healthy");
  CHECK(daemon.stop() == 0);
}

TEST_CASE("The settings profile routes refuse what they should",
          "[e2e][profiles][errors]") {
  const InstalledConfig installed;
  Daemon daemon(installed);
  const auto config = config_of(daemon);
  const auto save = [&](const std::string& name, bool create) {
    return json{{"name", name}, {"create", create}, {"config", config}};
  };
  const auto reply = change(daemon, "save", save("Bench", true)).ok();
  check_schema(reply, "SettingsProfileChangeResponse");
  CHECK(reply.at("config") == config);
  CHECK(reply.at("config_revision") ==
        http(daemon, "GET", "/api/v1/config").ok().at("config_revision"));
  check_schema(change(daemon, "save", save("Other", true)).ok(),
               "SettingsProfileChangeResponse");
  check_schema(change(daemon, "use", {{"name", "Bench"}}).ok(),
               "SettingsProfileChangeResponse");

  const auto before = http(daemon, "GET", kProfiles).ok();
  CHECK(change(daemon, "save", save("bench", true)).failed(409) ==
        "SettingsProfileExists");
  CHECK(change(daemon, "save", save("Nope", false)).failed(404) ==
        "SettingsProfileNotFound");
  CHECK(change(daemon, "save", save("default", false)).failed(409) ==
        "SettingsProfileBuiltIn");
  CHECK(change(daemon, "delete", {{"name", "Default"}}).failed(409) ==
        "SettingsProfileBuiltIn");
  CHECK(change(daemon, "save", save("a\nb", true)).failed(400) ==
        "SettingsProfileNameInvalid");
  for (const std::string action : {"use", "delete"}) {
    CHECK(change(daemon, action, {{"name", "Nope"}}).failed(404) ==
          "SettingsProfileNotFound");
    CHECK(change(daemon, action, json::object()).failed(400) == "BadRequest");
    CHECK(change(daemon, action, {{"name", "Bench"}, {"x", 1}}).failed(400) ==
          "BadRequest");
    CHECK(http(daemon, "GET", std::format("{}/{}", kProfiles, action))
              .failed(405) == "BadRequest");
  }
  auto stale = save("Bench", false);
  stale["expected_config_revision"] = 999;
  CHECK(change(daemon, "save", stale).failed(409) == "ConfigRevisionMismatch");
  for (const char* field : {"config", "create"}) {
    auto incomplete = save("New", true);
    incomplete.erase(field);
    CHECK(change(daemon, "save", incomplete).failed(400) == "BadRequest");
  }
  // Refused by the oscilloscope, which names the field.
  auto refused = save("New", true);
  refused["config"]["channels"][1]["range_mv"] = 30;
  const auto error = change(daemon, "save", refused);
  CHECK(error.failed(400) == "ConfigInvalid");
  CHECK(json::parse(error.body).at("field_path") == "channels[1].range_mv");

  // While someone holds the lock only that client may change profiles, also
  // one that is not active.
  CHECK(http(daemon, "POST", "/api/v1/lock",
             R"({"action":"acquire","holder_id":"ui"})")
            .status == 200);
  for (const std::string holder : {"", "someone-else"}) {
    for (auto [action, body] : std::vector<std::pair<std::string, json>>{
             {"use", {{"name", "Other"}}},
             {"save", save("New", true)},
             {"delete", {{"name", "Other"}}},
             {"delete", {{"name", "Bench"}}}}) {
      if (!holder.empty()) {
        body["holder_id"] = holder;
      }
      CAPTURE(action, holder);
      const auto locked = change(daemon, action, body);
      CHECK(locked.failed(409) == "ManualLockActive");
      CHECK(json::parse(locked.body).at("source") == "hardware.lease_lock");
      CHECK(locked.body.contains("scope-cli lock release-admin"));
    }
  }
  CHECK(http(daemon, "GET", kProfiles).ok() == before);
  CHECK(change(daemon, "delete", {{"name", "Other"}, {"holder_id", "ui"}})
            .ok()
            .at("active") == "Bench");
  CHECK(change(daemon, "delete", {{"name", "Bench"}, {"holder_id", "ui"}})
            .ok()
            .at("active") == "Default");
  CHECK(daemon.stop() == 0);
}

TEST_CASE("Profiles that cannot be written or used do not stop scoped",
          "[e2e][profiles][errors]") {
  const InstalledConfig installed;
  const auto data = installed.root() / "data";
  const auto file = data / "settings/settings_profiles.json";
  const EnvMap env{{"SCOPED_DATA_DIR", data.string()}};
  json config;
  {
    Daemon daemon(installed, env);
    config = with_samples(config_of(daemon), 1000);
    CHECK(change(daemon, "save",
                 {{"name", "Bench"}, {"create", true}, {"config", config}})
              .status == 200);
    REQUIRE(std::filesystem::exists(file));
    // The file is no capture, whatever a client asks for.
    CHECK(http(daemon, "GET", "/api/v1/captures").ok().at("captures").empty());
    CHECK(
        http(daemon, "GET", "/api/v1/captures/settings_profiles/raw?part=json")
            .failed(404) == "CaptureNotFound");

    std::filesystem::rename(data / "settings", data / "moved");
    std::ofstream(data / "settings") << "a file where the folder should be";
    config["num_samples"] = 2000;
    const auto failed =
        change(daemon, "save",
               {{"name", "Bench"}, {"create", false}, {"config", config}});
    CHECK(failed.failed(500) == "SettingsProfileNotSaved");
    CHECK(failed.body.contains("settings are active now"));
    CHECK(config_of(daemon) == config);
    const auto list = http(daemon, "GET", kProfiles).ok();
    CHECK(list.at("profiles").at(1).at("config").at("num_samples") == 1000);
    CHECK(change(daemon, "delete", {{"name", "Bench"}}).failed(500) ==
          "SettingsProfileNotSaved");
    CHECK(http(daemon, "GET", kProfiles).ok().at("active") == "Bench");
    std::filesystem::remove(data / "settings");
    std::filesystem::rename(data / "moved", data / "settings");
    CHECK(daemon.stop() == 0);
  }

  // A range that this oscilloscope does not have.
  auto doc = json::parse(read_file(file));
  doc["profiles"][0]["config"]["channels"][0]["range_mv"] = 30;
  std::ofstream(file) << doc.dump();
  const auto text = read_file(file);
  const auto check_start = [&](const std::string& mentions, int profiles) {
    Daemon daemon(installed, env);
    const auto status = http(daemon, "GET", "/api/v1/status").ok();
    check_schema(status, "StatusResponse");
    CHECK(status.at("daemon_health") == "degraded");
    const auto& system = status.at("systems").at("config");
    CHECK(system.at("state") == "degraded");
    CHECK(system.at("detail").get<std::string>().contains(mentions));
    const auto list = http(daemon, "GET", kProfiles).ok();
    CHECK(list.at("active") == "Default");
    CHECK(list.at("profiles").size() == static_cast<std::size_t>(profiles));
    CHECK(config_of(daemon) == list.at("profiles").at(0).at("config"));
    CHECK(daemon.stop() == 0);
    CHECK(daemon.log().contains("[config] "));
    CHECK(daemon.log().contains(mentions));
  };
  check_start("'Bench'", 2);
  CHECK(read_file(file) == text);

  std::ofstream(file) << "{ broken";
  check_start("settings_profiles.json.broken-1", 1);
  CHECK(read_file(file.string() + ".broken-1") == "{ broken");
}

TEST_CASE("The log names refused requests by their ID and keeps secrets",
          "[e2e][log]") {
  InstalledConfig installed;
  installed.set("transport", "max_request_body_bytes", 2048);
  const EnvMap env{{"SCOPED_API_TOKEN", "the-token"}};
  Daemon daemon(installed, env);
  const auto begin = std::chrono::steady_clock::now();
  const auto id = [](const std::string& value) {
    return "X-Correlation-Id: " + value + "\r\n";
  };
  const std::string token = "Authorization: Bearer the-token\r\n";

  // A page that was just opened has no token yet.
  for (int i = 0; i < 30; ++i) {
    CHECK(http(daemon, "GET", "/api/v1/status", "", id("no-token")).status ==
          401);
  }
  CHECK(http(daemon, "GET", "/api/v1/status", "",
             id("bad-token") + "Authorization: Bearer hunter2\r\n")
            .status == 401);
  CHECK(http(daemon, "GET", "/api/v1/nope?key=hunter2", "", token + id("lost"))
            .status == 404);
  CHECK(http(daemon, "PUT", "/api/v1/config", R"({"hunter2":1})",
             token + id("body"))
            .status == 400);
  // Refused before they reach the API.
  const auto large = http(daemon, "POST", "/api/v1/capture?hunter2",
                          std::string(5000, 'x'), token + id("large"));
  CHECK(large.status == 400);
  CHECK(large.head.contains("large"));
  CHECK(http(daemon, "GET", "/ws/stream?ticket=hunter2", "",
             id("socket") + "Upgrade: websocket\r\nConnection: Upgrade\r\n"
                            "Sec-WebSocket-Version: 13\r\n"
                            "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n")
            .status == 401);
  CHECK(http(daemon, "GET", "/api/v1/status", "", token + id("fine")).status ==
        200);
  // The same limit for the Unix socket.
  CHECK(
      cli({"captures", "none"}, {{"SCOPED_UNIX", installed.socket().string()}})
          .exit_code == 1);
  for (int i = 0; i < 19; ++i) {
    CHECK(
        http_unix(installed.socket(), "GET", "/api/v1/captures/none").status ==
        404);
  }
  const bool within_one_window =
      std::chrono::steady_clock::now() - begin < std::chrono::seconds(10);
  CHECK(daemon.stop() == 0);

  const auto& log = daemon.log();
  CAPTURE(log);
  for (const std::string_view line :
       {"refused GET /api/v1/status: 401 Unauthorized (bad-token)\n",
        "refused GET /api/v1/nope: 404 NotFound (lost)\n",
        "refused PUT /api/v1/config: 400 BadRequest (body)\n",
        "refused POST /api/v1/capture: 400 BadRequest (large)\n",
        "refused GET /ws/stream: 401 InvalidWsTicket (socket)\n",
        "refused GET /api/v1/captures/none: 404 CaptureNotFound (cli-"}) {
    CAPTURE(line);
    CHECK(log.contains(line));
  }
  // Every one of the 25 is shown or counted, however long they took.
  int shown = 0;
  int counted = 0;
  std::istringstream lines(log);
  for (std::string line; std::getline(lines, line);) {
    constexpr std::string_view kTag = "[transport] ";
    if (line.contains(" more refused requests are not shown")) {
      counted += std::stoi(line.substr(kTag.size()));
    } else if (line.starts_with("[transport] refused ")) {
      ++shown;
    }
  }
  CHECK(shown + counted == 25);
  if (within_one_window) {
    CHECK(shown == 20);
  }
  for (const std::string_view absent :
       {"hunter2", "the-token", "no-token", "fine"}) {
    CAPTURE(absent);
    CHECK(!log.contains(absent));
  }
}

TEST_CASE("Answer, header and log name a request by the same ID",
          "[e2e][log]") {
  const InstalledConfig installed;
  Daemon daemon(installed);
  std::vector<std::string> ids;
  for (const std::string header : {"", "X-Correlation-Id: not valid\r\n"}) {
    for (const auto& reply :
         {http(daemon, "GET", "/api/v1/nope", "", header),
          http_unix(installed.socket(), "GET", "/api/v1/nope", header)}) {
      const std::string id = json::parse(reply.body).at("correlation_id");
      CAPTURE(id, reply.head);
      CHECK((reply.head + "\r\n").contains("X-Correlation-Id: " + id + "\r\n"));
      ids.push_back(id);
    }
  }
  CHECK(daemon.stop() == 0);
  CAPTURE(daemon.log());
  for (const auto& id : ids) {
    CAPTURE(id);
    CHECK(daemon.log().contains("404 NotFound (" + id + ")\n"));
  }
}

TEST_CASE("scoped works on when nobody reads its output", "[e2e][log]") {
  const InstalledConfig installed;
  // Gives scoped something to report before it is ready.
  const auto file = installed.root() / "var/settings_profiles.json";
  std::filesystem::create_directories(file.parent_path());
  std::ofstream(file) << "{ broken";
  Child daemon({SCOPED_BINARY, "--driver", "mock", "--config",
                installed.config_dir().string()},
               {{"PORTMAP_HOME", (installed.root() / "portmap").string()}},
               /*readers=*/false);
  const EnvMap env{{"SCOPED_UNIX", installed.socket().string()}};
  // CTest ends a wait that never does.
  while (!daemon.exited() && cli({"status"}, env).exit_code != 0) {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  REQUIRE(!daemon.exited());
  CHECK(std::filesystem::exists(file.string() + ".broken-1"));
  CHECK(cli({"captures", "none"}, env).failed(1) == "CaptureNotFound");
  CHECK(cli({"status"}, env).exit_code == 0);
  daemon.signal(SIGTERM);
  CHECK(daemon.wait() == 0);
}

TEST_CASE("The status says what needs a restart and that profiles were lost",
          "[e2e][profiles][restart]") {
  const InstalledConfig installed;
  std::filesystem::create_directories(installed.root() / "var");
  std::ofstream(installed.root() / "var/settings_profiles.json") << "broken";
  Daemon daemon(installed);
  const auto status = [&daemon]() {
    auto reply = http(daemon, "GET", "/api/v1/status").ok();
    check_schema(reply, "StatusResponse");
    return reply;
  };
  const auto at_start = status();
  CHECK(at_start.at("restart_required") == json::array());
  CHECK(at_start.at("settings_profiles_unread")
            .at("message")
            .get<std::string>()
            .contains("settings_profiles.json.broken-1"));

  Listener browser(daemon);
  const auto write_user = [&installed](std::string_view text) {
    std::ofstream(installed.config_dir() / "user.config.json") << text;
  };
  const auto next_list = [&browser]() {
    const auto event = browser.next("config.requires_restart");
    check_schema(event, "WsConfigRequiresRestartEvent",
                 "ws_events.schema.json");
    return event.at("payload").at("fields");
  };
  const auto list = json::array({"transport.http_port"});
  write_user(R"({"transport": {"http_port": 20999}})");
  CHECK(next_list() == list);
  CHECK(status().at("restart_required") == list);
  write_user("{}");
  CHECK(next_list() == json::array());
  CHECK(status().at("restart_required") == json::array());
  CHECK(daemon.stop() == 0);
}
