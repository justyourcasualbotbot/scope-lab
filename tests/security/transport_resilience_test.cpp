// Regression coverage for transport behavior under hostile bytes, busy
// hardware, shutdown, and file-descriptor exhaustion.

#include <fcntl.h>
#include <sys/resource.h>
#include <systems/acquisition/acquisition_system.h>
#include <systems/acquisition/acquisition_types.h>
#include <systems/config/config_types.h>
#include <systems/hardware/hardware_system.h>
#include <systems/hardware/hardware_types.h>
#include <systems/transport/transport_system.h>
#include <unistd.h>
#include <ws/bus/bus.h>

#include <boost/asio/buffer.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/local/stream_protocol.hpp>
#include <boost/asio/read.hpp>
#include <boost/asio/write.hpp>
#include <boost/beast/core/buffers_to_string.hpp>
#include <boost/beast/core/flat_buffer.hpp>
#include <boost/beast/websocket.hpp>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "details/systems/hardware/mock_driver.h"
#include "details/systems/transport/api_dispatcher.h"
#include "details/systems/transport/auth_middleware.h"
#include "details/systems/transport/transport_config_schema.h"

namespace {

namespace asio = boost::asio;
namespace acq = ws::systems::acquisition;
namespace hw = ws::systems::hardware;
namespace tx = ws::systems::transport;
namespace dtx = ws::details::transport;
using tcp = asio::ip::tcp;
using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

[[nodiscard]] milliseconds since(Clock::time_point t0) {
  return std::chrono::duration_cast<milliseconds>(Clock::now() - t0);
}

// Polls until done() holds, for at most 5 s.
template <typename DoneFn>
[[nodiscard]] bool wait_for(const DoneFn& done) {
  const auto t0 = Clock::now();
  while (!done()) {
    if (since(t0) > milliseconds(5000)) {
      return false;
    }
    std::this_thread::sleep_for(milliseconds(5));
  }
  return true;
}

// Hardware + acquisition with a driver whose capture duration is controllable.
struct CoreFixture {
  std::filesystem::path root;
  ws::Bus bus;
  hw::detail::MockDriver* driver = nullptr;
  std::unique_ptr<hw::HardwareSystem> hardware;
  std::unique_ptr<acq::AcquisitionSystem> acquisition;

  CoreFixture() {
    std::string tmpl =
        (std::filesystem::temp_directory_path() / "scope_lab_res_XXXXXX")
            .string();
    REQUIRE(::mkdtemp(tmpl.data()) != nullptr);
    root = tmpl;
    std::filesystem::copy("config", root / "config",
                          std::filesystem::copy_options::recursive);

    hw::HardwareSystemOptions hw_opts;
    hw_opts.driver_factory = [this]() {
      hw::detail::MockDriverConfig cfg;
      cfg.profiles_dir = root / "config/profiles";
      auto created = std::make_unique<hw::detail::MockDriver>(std::move(cfg));
      driver = created.get();
      return created;
    };
    hardware = std::make_unique<hw::HardwareSystem>(bus, std::move(hw_opts));
    acq::AcquisitionSystemOptions acq_opts;
    acq_opts.tier1_overrides_json =
        nlohmann::json{{"data_dir", (root / "captures").string()},
                       {"max_samples_per_capture", 65536}}
            .dump();
    acquisition =
        std::make_unique<acq::AcquisitionSystem>(bus, std::move(acq_opts));
    REQUIRE(hardware->initialize(root / "config/systems/hardware.json", "{}")
                .has_value());
    REQUIRE(
        acquisition->initialize(root / "config/systems/acquisition.json", "{}")
            .has_value());
    REQUIRE(hardware->start().has_value());
    REQUIRE(acquisition->start().has_value());
    REQUIRE(driver != nullptr);
  }

  ~CoreFixture() {
    const bool stopped =
        acquisition->stop().has_value() && hardware->stop().has_value();
    CHECK(stopped);
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
  }

  CoreFixture(const CoreFixture&) = delete;
  CoreFixture& operator=(const CoreFixture&) = delete;

  [[nodiscard]] std::unique_ptr<tx::TransportSystem> start_transport() {
    tx::TransportSystemOptions opts;
    opts.auth_token_override = std::string();
    opts.enable_portmap = false;
    opts.tier1_overrides_json =
        nlohmann::json{{"http_port", 0},
                       {"uds_path", (root / "s.sock").string()}}
            .dump();
    auto sys = std::make_unique<tx::TransportSystem>(bus, std::move(opts));
    REQUIRE(sys->initialize(root / "config/systems/transport.json", "{}")
                .has_value());
    REQUIRE(sys->start().has_value());
    return sys;
  }

  [[nodiscard]] bool wait_until_capturing() const {
    const auto t0 = Clock::now();
    while (since(t0) < milliseconds(3000)) {
      if (hardware->status_snapshot().state == hw::HardwareState::Capturing) {
        return true;
      }
      std::this_thread::sleep_for(milliseconds(2));
    }
    return false;
  }
};

// Sends raw bytes and returns whatever arrives before the peer closes (or 3 s).
[[nodiscard]] std::string send_raw(std::uint16_t port, std::string_view bytes) {
  asio::io_context ioc;
  tcp::socket sock(ioc);
  sock.connect(tcp::endpoint(asio::ip::address_v4::loopback(), port));
  asio::write(sock, asio::buffer(bytes.data(), bytes.size()));
  std::string out(4096, '\0');
  std::size_t got = 0;
  sock.async_read_some(
      asio::buffer(out),
      [&got](const boost::system::error_code&, std::size_t n) { got = n; });
  ioc.run_for(std::chrono::seconds(3));
  out.resize(got);
  return out;
}

// Reads one response until the server closes the connection (or 3 s).
template <typename SocketT>
[[nodiscard]] std::string read_until_closed(asio::io_context& ioc,
                                            SocketT& sock) {
  std::string out;
  asio::async_read(sock, asio::dynamic_buffer(out),
                   [](const boost::system::error_code&, std::size_t) {});
  ioc.restart();
  ioc.run_for(std::chrono::seconds(3));
  return out;
}

[[nodiscard]] std::string status_request() {
  return "GET /api/v1/status HTTP/1.1\r\nHost: 127.0.0.1\r\n"
         "Connection: close\r\n\r\n";
}

[[nodiscard]] double process_cpu_seconds() {
  rusage usage{};
  ::getrusage(RUSAGE_SELF, &usage);
  const auto seconds = [](const timeval& tv) {
    return static_cast<double>(tv.tv_sec) +
           (static_cast<double>(tv.tv_usec) / 1.0e6);
  };
  return seconds(usage.ru_utime) + seconds(usage.ru_stime);
}

struct DispatcherFixture {
  tx::TransportSettings settings;
  std::unique_ptr<dtx::AuthMiddleware> auth;
  std::unique_ptr<dtx::ApiDispatcher> dispatcher;

  DispatcherFixture(ws::Bus& bus, dtx::ApiDispatcherConfig cfg) {
    auto created = dtx::AuthMiddleware::create(settings, "", 0);
    REQUIRE(created.has_value());
    auth = std::make_unique<dtx::AuthMiddleware>(std::move(*created));
    cfg.node_id = "resilience";
    dispatcher =
        std::make_unique<dtx::ApiDispatcher>(bus, *auth, std::move(cfg));
  }

  [[nodiscard]] dtx::HttpResponse send(std::string method, std::string target,
                                       std::string body = {}) const {
    dtx::HttpRequest req;
    req.channel = dtx::RequestChannel::Uds;
    req.method = std::move(method);
    req.target = std::move(target);
    req.body = std::move(body);
    return dispatcher->dispatch(req);
  }
};

}  // namespace

TEST_CASE("Resilience 1: non-UTF-8 request bytes get an error response",
          "[security][transport]") {
  CoreFixture core;
  auto transport = core.start_transport();
  const std::uint16_t port = transport->endpoint_info().bound_http_port;

  const std::string host = "Host: 127.0.0.1\r\n";
  const std::string upgrade =
      "Connection: Upgrade\r\nUpgrade: websocket\r\n"
      "Sec-WebSocket-Version: 13\r\n"
      "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n";
  const std::string empty = "Content-Length: 0\r\n\r\n";

  struct Probe {
    std::string request;
    std::string_view expected;
  };
  const std::vector<Probe> probes{
      {"GET /ws/stream HTTP/1.1\r\n" + host + upgrade +
           "Origin: http://\xff\r\n\r\n",
       "HTTP/1.1 403"},
      {"GET /ws/stream HTTP/1.1\r\nHost: \xff\xfe\r\n" + upgrade + "\r\n",
       "HTTP/1.1 403"},
      {"POST /\xff HTTP/1.1\r\n" + host + empty, "HTTP/1.1 404"},
      {"POST /x HTTP/1.1\r\nHost: a\xff\r\n" + empty, "HTTP/1.1 403"},
      {"GET /api/v1/\xff HTTP/1.1\r\n" + host + "\r\n", "HTTP/1.1 404"},
      {"GET /api/v1/captures/a/envelope?%ff=1 HTTP/1.1\r\n" + host + "\r\n",
       "HTTP/1.1 400"},
  };
  for (const auto& probe : probes) {
    CAPTURE(probe.expected);
    CHECK(send_raw(port, probe.request).starts_with(probe.expected));
  }
  CHECK(send_raw(port, status_request()).starts_with("HTTP/1.1 200"));
  REQUIRE(transport->stop().has_value());
}

TEST_CASE(
    "Resilience 2: stop() aborts waiting captures and tells their clients",
    "[security][transport]") {
  CoreFixture core;
  core.driver->set_inject_timeout(true);
  auto transport = core.start_transport();
  const std::uint16_t port = transport->endpoint_info().bound_http_port;

  const std::string body = R"({"timeout_ms":30000})";
  const std::string request =
      "POST /api/v1/capture HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: " +
      std::to_string(body.size()) + "\r\n\r\n" + body;
  asio::io_context ioc;
  std::vector<tcp::socket> clients;
  for (int i = 0; i < 2; ++i) {
    auto& sock = clients.emplace_back(ioc);
    sock.connect(tcp::endpoint(asio::ip::address_v4::loopback(), port));
    asio::write(sock, asio::buffer(request));
  }
  asio::local::stream_protocol::socket uds_client(ioc);
  uds_client.connect(
      asio::local::stream_protocol::endpoint((core.root / "s.sock").string()));
  asio::write(uds_client, asio::buffer(request));
  REQUIRE(core.wait_until_capturing());
  REQUIRE(wait_for([&]() {
    const auto status = transport->status_snapshot();
    return status.total_http_requests >= 2U && status.total_uds_requests >= 1U;
  }));
  // Counted just before a worker picks the request up.
  std::this_thread::sleep_for(milliseconds(100));

  const auto t0 = Clock::now();
  REQUIRE(transport->stop().has_value());
  CHECK(since(t0) < milliseconds(2000));
  std::vector<std::string> replies;
  replies.reserve(clients.size() + 1U);
  for (auto& sock : clients) {
    replies.push_back(read_until_closed(ioc, sock));
  }
  replies.push_back(read_until_closed(ioc, uds_client));
  for (const auto& reply : replies) {
    CAPTURE(reply);
    CHECK(reply.starts_with("HTTP/1.1 499"));
    CHECK(reply.contains("CaptureAborted"));
  }

  // The same instance must serve captures again after a restart.
  core.driver->set_inject_timeout(false);
  REQUIRE(transport->start().has_value());
  const std::uint16_t new_port = transport->endpoint_info().bound_http_port;
  CHECK(send_raw(new_port, request).starts_with("HTTP/1.1 200"));
  REQUIRE(transport->stop().has_value());
}

TEST_CASE("Resilience 3: requests reported as failed never run later",
          "[security][transport]") {
  CoreFixture core;
  core.driver->set_simulated_delay_ms(1500);
  dtx::ApiDispatcherConfig cfg;
  cfg.capture_start_timeout = milliseconds(200);
  cfg.metadata_timeout = milliseconds(400);
  const DispatcherFixture api(core.bus, cfg);
  const auto baseline =
      nlohmann::json::parse(api.send("GET", "/api/v1/config").body);

  // No timeout_ms: the wait must follow the hardware default, not a constant.
  auto running = std::async(std::launch::async, [&api]() {
    return api.send("POST", "/api/v1/capture", R"({"persist":false})");
  });
  REQUIRE(core.wait_until_capturing());

  const auto t0 = Clock::now();
  const auto queued = api.send("POST", "/api/v1/capture",
                               R"({"persist":false,"request_id":"q-1"})");
  CHECK(queued.status == 503);
  CHECK(nlohmann::json::parse(queued.body).at("code") == "QueueFull");
  CHECK(since(t0) < milliseconds(1000));

  auto changed = baseline.at("config");
  changed["pre_trigger_ratio"] = 0.75;
  const auto put = api.send("PUT", "/api/v1/config",
                            nlohmann::json{{"config", changed}}.dump());
  CHECK(put.status == 504);
  CHECK(nlohmann::json::parse(put.body).at("code") == "RequestTimeout");

  CHECK(running.get().status == 200);
  // Another round trip through hardware.work proves the expired PUT was
  // consumed; the withdrawn request_id must also be free to retry.
  core.driver->set_simulated_delay_ms(0);
  CHECK(api.send("POST", "/api/v1/capture",
                 R"({"persist":false,"request_id":"q-1"})")
            .status == 200);
  // Settings sent with a capture apply to that capture only.
  const auto own_size =
      api.send("POST", "/api/v1/capture", R"({"num_samples":777})");
  REQUIRE(own_size.status == 200);
  CHECK(nlohmann::json::parse(own_size.body).at("metadata").at("num_samples") ==
        777);

  const auto after =
      nlohmann::json::parse(api.send("GET", "/api/v1/config").body);
  CHECK(after == baseline);
  const auto list =
      nlohmann::json::parse(api.send("GET", "/api/v1/captures").body);
  CHECK(list.at("captures").size() == 3U);
}

TEST_CASE("Resilience 4: accept loop idles and recovers when fds run out",
          "[security][transport]") {
  CoreFixture core;
  auto transport = core.start_transport();
  const std::uint16_t port = transport->endpoint_info().bound_http_port;

  asio::io_context ioc;
  std::vector<tcp::socket> clients;
  for (int i = 0; i < 4; ++i) {
    clients.emplace_back(ioc).open(tcp::v4());
  }
  rlimit original{};
  REQUIRE(::getrlimit(RLIMIT_NOFILE, &original) == 0);
  const int next_fd = ::fcntl(STDERR_FILENO, F_DUPFD_CLOEXEC, 0);
  REQUIRE(next_fd >= 0);
  ::close(next_fd);
  rlimit exhausted = original;
  exhausted.rlim_cur = static_cast<rlim_t>(next_fd);
  REQUIRE(::setrlimit(RLIMIT_NOFILE, &exhausted) == 0);

  for (auto& sock : clients) {
    sock.connect(tcp::endpoint(asio::ip::address_v4::loopback(), port));
  }
  std::this_thread::sleep_for(milliseconds(50));
  const double cpu_before = process_cpu_seconds();
  std::this_thread::sleep_for(milliseconds(500));
  const double cpu_used = process_cpu_seconds() - cpu_before;
  REQUIRE(::setrlimit(RLIMIT_NOFILE, &original) == 0);
  // A spinning acceptor burns at least the full 0.5 s.
  CHECK(cpu_used < 0.25);

  CHECK(send_raw(port, status_request()).starts_with("HTTP/1.1 200"));
  REQUIRE(transport->stop().has_value());
}

TEST_CASE("Resilience 5: waiting captures are limited and cancellable",
          "[security][transport]") {
  CoreFixture core;
  core.driver->set_inject_timeout(true);
  const DispatcherFixture api(core.bus, {});
  const auto capture_async = [&api](const std::string& id) {
    return std::async(std::launch::async, [&api, id]() {
      return api.send("POST", "/api/v1/capture",
                      nlohmann::json{{"timeout_ms", 20000},
                                     {"persist", false},
                                     {"request_id", id},
                                     {"holder_id", "alice"}}
                          .dump());
    });
  };
  const auto cancel = [&api](const std::string& body) {
    return api.send("POST", "/api/v1/capture/cancel", body).status;
  };
  const auto cancel_as = [&cancel](const std::string& id,
                                   const std::string& holder) {
    return cancel(
        nlohmann::json{{"request_id", id}, {"holder_id", holder}}.dump());
  };
  const auto code_of = [](const dtx::HttpResponse& res) {
    return nlohmann::json::parse(res.body).at("code").get<std::string>();
  };

  auto running = capture_async("run");
  REQUIRE(core.wait_until_capturing());
  std::vector<std::future<dtx::HttpResponse>> queued;
  for (const std::string id : {"q-0", "q-1", "q-2"}) {
    queued.push_back(capture_async(id));
    // Another holder is refused (403) once the capture is admitted.
    REQUIRE(wait_for([&]() { return cancel_as(id, "bob") == 403; }));
  }

  // Four captures are admitted, so the fifth is refused at once.
  const auto t0 = Clock::now();
  const auto refused =
      api.send("POST", "/api/v1/capture", R"({"persist":false})");
  CHECK(refused.status == 503);
  CHECK(code_of(refused) == "QueueFull");
  CHECK(api.send("GET", "/api/v1/status").status == 200);
  CHECK(since(t0) < milliseconds(2000));

  CHECK(cancel("{}") == 400);
  CHECK(cancel(R"({"request_id":"nope"})") == 404);
  CHECK(cancel(R"({"request_id":"q-0"})") == 403);
  CHECK(cancel_as("q-0", "alice") == 200);
  CHECK(cancel_as("q-1", "alice") == 200);
  for (auto* fut : {queued.data(), &queued[1]}) {
    const auto res = fut->get();
    CHECK(res.status == 499);
    CHECK(code_of(res) == "CaptureAborted");
  }

  // Cancelling the running capture must leave the queued one untouched.
  CHECK(cancel_as("run", "alice") == 200);
  const auto aborted = running.get();
  CHECK(aborted.status == 499);
  CHECK(code_of(aborted) == "CaptureAborted");
  REQUIRE(core.wait_until_capturing());
  std::this_thread::sleep_for(milliseconds(100));
  CHECK(queued[2].wait_for(milliseconds(0)) == std::future_status::timeout);
  CHECK(cancel_as("q-2", "alice") == 200);
  CHECK(queued[2].get().status == 499);

  // A request that already waited too long for a worker is not started.
  core.driver->set_inject_timeout(false);
  dtx::HttpRequest late;
  late.channel = dtx::RequestChannel::Uds;
  late.method = "POST";
  late.target = "/api/v1/capture";
  late.body = "{}";
  late.received_at = Clock::now() - std::chrono::seconds(6);
  CHECK(api.dispatcher->dispatch(late).status == 503);
  CHECK(api.send("POST", "/api/v1/capture", R"({"request_id":"run"})").status ==
        200);
}

TEST_CASE("Resilience 6: live preview runs only while a client subscribes",
          "[security][transport]") {
  namespace websocket = boost::beast::websocket;
  CoreFixture core;
  auto transport = core.start_transport();
  const std::uint16_t port = transport->endpoint_info().bound_http_port;
  asio::io_context ioc;
  using Client = websocket::stream<tcp::socket>;

  const auto connect = [&]() {
    auto client = std::make_unique<Client>(ioc);
    client->next_layer().connect(
        tcp::endpoint(asio::ip::address_v4::loopback(), port));
    client->handshake("127.0.0.1:" + std::to_string(port), "/ws/stream");
    return client;
  };
  const auto subscribe = [](Client& client, bool enabled) {
    client.text(true);
    client.write(asio::buffer(nlohmann::json{
        {"type", "subscribe"},
        {"preview_enabled",
         enabled}}.dump()));
  };
  const auto read_frames = [](Client& client, int count) {
    while (count > 0) {
      boost::beast::flat_buffer buf;
      client.read(buf);
      count -= client.got_binary() ? 1 : 0;
    }
  };
  const auto wait_for_state = [&core](hw::HardwareState wanted) {
    const auto t0 = Clock::now();
    while (since(t0) < milliseconds(4000)) {
      if (core.hardware->status_snapshot().state == wanted) {
        return true;
      }
      std::this_thread::sleep_for(milliseconds(5));
    }
    return false;
  };

  // Connecting alone must not start the oscilloscope.
  auto first = connect();
  auto second = connect();
  std::this_thread::sleep_for(milliseconds(150));
  CHECK(core.hardware->status_snapshot().state == hw::HardwareState::Idle);

  subscribe(*first, true);
  subscribe(*first, true);  // Repeating it must not count twice.
  read_frames(*first, 3);
  subscribe(*second, true);
  read_frames(*second, 1);

  // The stream survives one of two clients leaving, in either way.
  subscribe(*first, false);
  read_frames(*second, 60);
  CHECK(core.hardware->status_snapshot().state ==
        hw::HardwareState::Previewing);
  second.reset();  // Drops the connection without a close handshake.
  CHECK(wait_for_state(hw::HardwareState::Idle));

  subscribe(*first, true);
  read_frames(*first, 2);
  REQUIRE(transport->stop().has_value());
  CHECK(wait_for_state(hw::HardwareState::Idle));
}

TEST_CASE("Resilience 7: a WebSocket ends when allowed_cidrs drops its address",
          "[security][transport]") {
  namespace websocket = boost::beast::websocket;
  namespace cfg = ws::systems::config;
  CoreFixture core;
  auto transport = core.start_transport();
  const std::uint16_t port = transport->endpoint_info().bound_http_port;
  asio::io_context ioc;
  using Client = websocket::stream<tcp::socket>;
  const auto connect = [&](const char* from) {
    auto client = std::make_unique<Client>(ioc);
    client->next_layer().open(tcp::v4());
    client->next_layer().bind({asio::ip::make_address_v4(from), 0});
    client->next_layer().connect(
        tcp::endpoint(asio::ip::address_v4::loopback(), port));
    client->handshake("127.0.0.1:" + std::to_string(port), "/ws/stream");
    boost::beast::flat_buffer hello;
    client->read(hello);
    return client;
  };
  auto kept = connect("127.0.0.1");
  auto dropped = connect("127.0.0.2");

  cfg::ConfigChanged change;
  change.target = cfg::ConfigTarget::System;
  change.system = "transport";
  change.diffs.push_back(cfg::ConfigFieldDiff{
      .system = "transport",
      .field_path = "allowed_cidrs",
      .old_value_json = "[]",
      .new_value_json = R"(["127.0.0.1/32"])",
      .requires_restart = false,
  });
  const auto published = core.bus.publish(std::move(change));
  REQUIRE(published.has_value());

  // Events may arrive first; the connection has to end.
  bool ended = false;
  boost::beast::flat_buffer buffer;
  std::function<void()> read_on = [&]() {
    dropped->async_read(buffer,
                        [&](const boost::system::error_code& ec, std::size_t) {
                          if (ec) {
                            ended = true;
                            return;
                          }
                          buffer.clear();
                          read_on();
                        });
  };
  read_on();
  ioc.run_for(std::chrono::seconds(3));
  CHECK(ended);
  CHECK(wait_for(
      [&]() { return transport->status_snapshot().active_ws_clients == 1U; }));

  // The other client still gets its answers.
  kept->text(true);
  kept->write(asio::buffer(std::string(R"({"type":"ping","client_ts_ms":7})")));
  bool answered = false;
  for (int i = 0; i < 4 && !answered; ++i) {
    boost::beast::flat_buffer reply;
    kept->read(reply);
    answered = boost::beast::buffers_to_string(reply.data()).contains("pong");
  }
  CHECK(answered);
  if (!ended) {
    dropped->next_layer().close();
    ioc.restart();
    ioc.run();
  }
  REQUIRE(transport->stop().has_value());
}

TEST_CASE("Resilience: portmap does not inherit that scoped ignores SIGPIPE",
          "[security][transport]") {
  std::string path =
      (std::filesystem::temp_directory_path() / "scope_lab_pm_XXXXXX").string();
  const int fd = ::mkstemp(path.data());
  REQUIRE(fd >= 0);
  ::close(fd);
  std::ofstream(path) << "while read -r key value; do\n"
                         "  [ \"$key\" = SigIgn: ] && echo \"$value\"\n"
                         "done < /proc/$$/status\nexit 0\n";
  auto* const before = std::signal(SIGPIPE, SIG_IGN);
  const auto result = dtx::run_portmap_execv(path, {});
  (void)std::signal(SIGPIPE, before);
  std::filesystem::remove(path);
  REQUIRE(result.exit_code == 0);
  const auto ignored = std::stoull(result.output, nullptr, 16);
  CHECK((ignored & (1ULL << (SIGPIPE - 1U))) == 0U);
}
