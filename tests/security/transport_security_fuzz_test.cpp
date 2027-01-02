#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <systems/acquisition/acquisition_system.h>
#include <systems/acquisition/acquisition_types.h>
#include <systems/analysis/analysis_system.h>
#include <systems/analysis/analysis_types.h>
#include <systems/config/config_system.h>
#include <systems/config/config_types.h>
#include <systems/hardware/hardware_system.h>
#include <systems/hardware/hardware_types.h>
#include <systems/transport/transport_system.h>
#include <systems/transport/transport_types.h>
#include <unistd.h>
#include <ws/bus/bus.h>

#include <array>
#include <atomic>
#include <boost/asio/connect.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/local/stream_protocol.hpp>
#include <boost/asio/read.hpp>
#include <boost/asio/ssl/context.hpp>
#include <boost/asio/ssl/stream.hpp>
#include <boost/asio/write.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/ssl.hpp>
#include <boost/beast/websocket.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <limits>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "details/systems/transport/api_dispatcher.h"
#include "details/systems/transport/auth_middleware.h"
#include "details/systems/transport/beast_server.h"
#include "details/systems/transport/binary_ws_codec.h"
#include "details/systems/transport/uds_server.h"
#include "ephemeral_tls_cert.h"
#include "support/json_schema_check.h"

namespace {

namespace asio = boost::asio;
namespace beast = boost::beast;
namespace http = beast::http;
namespace ssl = asio::ssl;
namespace websocket = beast::websocket;
using tcp = asio::ip::tcp;
using local_stream = asio::local::stream_protocol;

using ws::systems::Health;
using ws::systems::acquisition::AcquisitionSystem;
using ws::systems::acquisition::AcquisitionSystemOptions;
using ws::systems::acquisition::AnalogEnvelopeSeries;
using ws::systems::acquisition::ChannelScale;
using ws::systems::acquisition::DigitalEnvelopeSeries;
using ws::systems::acquisition::PreviewEnvelopeReady;
using ws::systems::analysis::AnalysisSystem;
using ws::systems::config::ConfigSystem;
using ws::systems::hardware::AcquireLease;
using ws::systems::hardware::HardwareResult;
using ws::systems::hardware::HardwareSystem;
using ws::systems::hardware::HardwareSystemOptions;
using ws::systems::hardware::LeaseChanged;
using ws::systems::hardware::LeaseOperationResult;
using ws::systems::transport::TransportClientDisconnected;
using ws::systems::transport::TransportSystem;
using ws::systems::transport::TransportSystemOptions;

class TempTestDir {
 public:
  explicit TempTestDir(std::string_view prefix = "scope_lab_sec_") {
    std::string tmpl = (std::filesystem::temp_directory_path() /
                        (std::string(prefix) + "XXXXXX"))
                           .string();
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    char* created = ::mkdtemp(buf.data());
    REQUIRE(created != nullptr);
    root_ = std::filesystem::path(created);
    std::filesystem::copy("config", root_ / "config",
                          std::filesystem::copy_options::recursive);
    std::filesystem::create_directories(root_ / "var/captures");
    std::filesystem::create_directories(root_ / "ui_dist/assets");
    {
      std::ofstream idx(root_ / "ui_dist/index.html");
      idx << "<!doctype html><html><body>scoped-spa-test</body></html>\n";
    }
    {
      std::ofstream js(root_ / "ui_dist/assets/app.js");
      js << "console.log('scoped-ui');\n";
    }
    {
      std::ofstream font(root_ / "ui_dist/assets/font.woff2");
      font << "wOF2";
    }
  }

  ~TempTestDir() {
    std::error_code ec;
    std::filesystem::remove_all(root_, ec);
  }

  TempTestDir(const TempTestDir&) = delete;
  TempTestDir& operator=(const TempTestDir&) = delete;

  [[nodiscard]] const std::filesystem::path& root() const noexcept {
    return root_;
  }
  [[nodiscard]] std::filesystem::path transport_cfg() const {
    return root_ / "config/systems/transport.json";
  }
  [[nodiscard]] std::filesystem::path data_dir() const {
    return root_ / "var/captures";
  }
  [[nodiscard]] std::filesystem::path ui_dist_dir() const {
    return root_ / "ui_dist";
  }
  [[nodiscard]] std::filesystem::path uds_sock() const {
    return root_ / "scoped.sock";
  }

 private:
  std::filesystem::path root_;
};

struct ClientHttpResponse {
  unsigned status = 0;
  std::string content_type;
  std::string correlation_id;
  std::string cache_control;
  std::string content_security_policy;
  std::string content_type_options;
  std::string body;
};

struct ClientHttpRequest {
  http::verb method = http::verb::get;
  std::string target{"/api/v1/status"};
  std::string host;
  std::string second_host;
  std::string origin;
  std::string authorization;
  std::string correlation_id;
  std::string content_type{"application/json"};
  std::string body;
};

template <typename ResultT>
void discard_result(ResultT&& res) noexcept {
  if (!res.has_value()) {
    (void)res.error();
  }
}

http::request<http::string_body> make_beast_req(const ClientHttpRequest& r,
                                                std::string_view default_host) {
  http::request<http::string_body> req{r.method, r.target, 11};
  req.set(http::field::host,
          r.host.empty() ? std::string(default_host) : r.host);
  if (!r.second_host.empty()) {
    req.insert(http::field::host, r.second_host);
  }
  req.set(http::field::connection, "close");
  if (!r.origin.empty()) {
    req.set(http::field::origin, r.origin);
  }
  if (!r.authorization.empty()) {
    req.set(http::field::authorization, r.authorization);
  }
  if (!r.correlation_id.empty()) {
    req.set("X-Correlation-Id", r.correlation_id);
  }
  if (!r.body.empty()) {
    req.set(http::field::content_type, r.content_type);
    req.body() = r.body;
    req.prepare_payload();
  }
  return req;
}

ClientHttpResponse from_beast_res(
    const http::response<http::string_body>& res) {
  ClientHttpResponse out;
  out.status = res.result_int();
  if (const auto it = res.find(http::field::content_type); it != res.end()) {
    out.content_type = std::string(it->value());
  }
  if (const auto it = res.find("X-Correlation-Id"); it != res.end()) {
    out.correlation_id = std::string(it->value());
  }
  if (const auto it = res.find(http::field::cache_control); it != res.end()) {
    out.cache_control = std::string(it->value());
  }
  out.content_security_policy = std::string(res["Content-Security-Policy"]);
  out.content_type_options = std::string(res["X-Content-Type-Options"]);
  out.body = res.body();
  return out;
}

ClientHttpResponse send_plain_http(std::uint16_t port,
                                   const ClientHttpRequest& r) {
  asio::io_context ioc;
  tcp::socket sock(ioc);
  sock.connect(tcp::endpoint(asio::ip::address_v4::loopback(), port));
  const std::string default_host = "127.0.0.1:" + std::to_string(port);
  auto req = make_beast_req(r, default_host);
  http::write(sock, req);

  beast::flat_buffer buf;
  http::response<http::string_body> res;
  beast::error_code ec;
  http::read(sock, buf, res, ec);
  if (ec && ec != http::error::end_of_stream) {
    throw boost::system::system_error(ec);
  }
  boost::system::error_code close_ec;
  close_ec = sock.shutdown(tcp::socket::shutdown_both, close_ec);
  return from_beast_res(res);
}

ClientHttpResponse send_https(std::uint16_t port, const ClientHttpRequest& r) {
  asio::io_context ioc;
  ssl::context ctx(ssl::context::tls_client);
  ctx.set_verify_mode(ssl::verify_none);

  ssl::stream<tcp::socket> stream(ioc, ctx);
  stream.lowest_layer().connect(
      tcp::endpoint(asio::ip::address_v4::loopback(), port));
  stream.handshake(ssl::stream_base::client);

  const std::string default_host = "127.0.0.1:" + std::to_string(port);
  auto req = make_beast_req(r, default_host);
  http::write(stream, req);

  beast::flat_buffer buf;
  http::response<http::string_body> res;
  beast::error_code ec;
  http::read(stream, buf, res, ec);
  if (ec && ec != http::error::end_of_stream &&
      ec != ssl::error::stream_truncated) {
    throw boost::system::system_error(ec);
  }
  beast::error_code shut_ec;
  shut_ec = stream.shutdown(shut_ec);
  return from_beast_res(res);
}

ClientHttpResponse send_uds_http(const std::filesystem::path& sock_path,
                                 const ClientHttpRequest& r) {
  asio::io_context ioc;
  local_stream::socket sock(ioc);
  sock.connect(local_stream::endpoint(sock_path.string()));
  auto req = make_beast_req(r, "localhost");
  http::write(sock, req);

  beast::flat_buffer buf;
  http::response<http::string_body> res;
  beast::error_code ec;
  http::read(sock, buf, res, ec);
  if (ec && ec != http::error::end_of_stream) {
    throw boost::system::system_error(ec);
  }
  boost::system::error_code close_ec;
  close_ec = sock.shutdown(local_stream::socket::shutdown_both, close_ec);
  return from_beast_res(res);
}

HardwareSystemOptions make_hw_opts(const TempTestDir& tmp) {
  HardwareSystemOptions opts;
  opts.tier1_overrides_json =
      nlohmann::json{
          {"driver", "mock"},
          {"profiles_dir", (tmp.root() / "config/profiles").string()},
          {"ws_disconnect_grace_s", 1},
          {"manual_lock_idle_timeout_s", 5},
      }
          .dump();
  return opts;
}

AcquisitionSystemOptions make_acq_opts(const TempTestDir& tmp) {
  AcquisitionSystemOptions opts;
  opts.tier1_overrides_json =
      nlohmann::json{
          {"data_dir", tmp.data_dir().string()},
          {"capture_ring_slabs", 4},
          {"preview_slab_count", 2},
          {"max_samples_per_capture", 65536},
      }
          .dump();
  return opts;
}

TransportSystemOptions make_tx_opts(
    const nlohmann::json& tier1_overrides,
    std::optional<std::string> token = std::string(""), bool enable_tcp = true,
    bool enable_uds = false, bool enable_portmap = false) {
  TransportSystemOptions opts;
  opts.tier1_overrides_json = tier1_overrides.dump();
  opts.auth_token_override = std::move(token);
  opts.enable_tcp = enable_tcp;
  opts.enable_uds = enable_uds;
  opts.enable_portmap = enable_portmap;
  return opts;
}

struct FiveSystemFixture {
  TempTestDir tmp;
  ws::Bus bus;
  ConfigSystem config_sys;
  HardwareSystem hardware_sys;
  AcquisitionSystem acquisition_sys;
  AnalysisSystem analysis_sys;
  std::unique_ptr<TransportSystem> transport_sys;

  FiveSystemFixture()
      : config_sys(bus),
        hardware_sys(bus, make_hw_opts(tmp)),
        acquisition_sys(bus, make_acq_opts(tmp)),
        analysis_sys(bus) {
    REQUIRE(
        config_sys.initialize(tmp.root() / "config/systems/config.json", "{}")
            .has_value());
    REQUIRE(hardware_sys
                .initialize(tmp.root() / "config/systems/hardware.json", "{}")
                .has_value());
    REQUIRE(
        acquisition_sys
            .initialize(tmp.root() / "config/systems/acquisition.json", "{}")
            .has_value());
    REQUIRE(analysis_sys
                .initialize(tmp.root() / "config/systems/analysis.json", "{}")
                .has_value());
    REQUIRE(config_sys.start().has_value());
    REQUIRE(hardware_sys.start().has_value());
    REQUIRE(acquisition_sys.start().has_value());
    REQUIRE(analysis_sys.start().has_value());
  }

  void start_transport(TransportSystemOptions opts) {
    transport_sys = std::make_unique<TransportSystem>(bus, std::move(opts));
    REQUIRE(transport_sys->initialize(tmp.transport_cfg(), "{}").has_value());
    REQUIRE(transport_sys->start().has_value());
  }

  ~FiveSystemFixture() {
    if (transport_sys != nullptr) {
      discard_result(transport_sys->stop());
    }
    discard_result(analysis_sys.stop());
    discard_result(acquisition_sys.stop());
    discard_result(hardware_sys.stop());
    discard_result(config_sys.stop());
  }
};

PreviewEnvelopeReady make_sample_preview(std::uint64_t seq,
                                         std::uint32_t bins = 4U) {
  PreviewEnvelopeReady ev;
  ev.sequence = seq;
  ev.config_revision = 1U;
  ev.trigger_fired = true;
  ev.metadata.sample_rate_hz = 10'000'000.0;
  ev.metadata.num_samples = static_cast<std::uint64_t>(bins) * 16U;
  ev.metadata.t_start_ns = -1000;
  ev.metadata.t_end_ns = 5300;
  ev.metadata.trigger_fired = true;
  ev.envelope.t_start_ns = -1000;
  ev.envelope.t_end_ns = 5300;
  ev.envelope.bin_count = bins;

  AnalogEnvelopeSeries ch_a;
  ch_a.channel = 0U;
  ch_a.scale = ChannelScale{
      .channel = 0U,
      .volts_per_count = 0.0001220703125,
      .offset_volts = 0.0,
      .range_mv = 2000U,
      .probe_attenuation = 1U,
      .clip_low = -32512,
      .clip_high = 32512,
  };
  ch_a.min_raw.assign(bins, static_cast<std::int16_t>(-1000));
  ch_a.max_raw.assign(bins, static_cast<std::int16_t>(1000));
  ev.envelope.analog.push_back(std::move(ch_a));

  DigitalEnvelopeSeries dig;
  dig.low_mask.assign(bins, 0x0001U);
  dig.high_mask.assign(bins, 0x0001U);
  dig.toggle_mask.assign(bins, 0x0001U);
  ev.envelope.digital_envelope = std::move(dig);
  ev.metadata.enabled_digital_ports = {0U};
  return ev;
}

// TCP_NODELAY of the server's end of a loopback connection, found among this
// process's descriptors by the client's port.
std::optional<bool> accepted_socket_nodelay(std::uint16_t server_port,
                                            std::uint16_t client_port) {
  for (const auto& entry :
       std::filesystem::directory_iterator("/proc/self/fd")) {
    const int fd = std::stoi(entry.path().filename().string());
    ::sockaddr_in local{};
    ::sockaddr_in peer{};
    ::socklen_t local_len = sizeof(local);
    ::socklen_t peer_len = sizeof(peer);
    if (::getsockname(fd, reinterpret_cast<::sockaddr*>(&local), &local_len) !=
            0 ||
        ::getpeername(fd, reinterpret_cast<::sockaddr*>(&peer), &peer_len) !=
            0 ||
        local.sin_family != AF_INET || ntohs(local.sin_port) != server_port ||
        ntohs(peer.sin_port) != client_port) {
      continue;
    }
    int value = 0;
    ::socklen_t value_len = sizeof(value);
    if (::getsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &value, &value_len) != 0) {
      return std::nullopt;
    }
    return value != 0;
  }
  return std::nullopt;
}

// Sends one keep-alive request so the server has accepted the connection and
// keeps it open.
template <typename StreamT>
void keep_alive_status_request(StreamT& stream) {
  http::request<http::empty_body> req{http::verb::get, "/api/v1/status", 11};
  req.set(http::field::host, "127.0.0.1");
  http::write(stream, req);
  beast::flat_buffer buf;
  http::response<http::string_body> res;
  http::read(stream, buf, res);
  REQUIRE(res.keep_alive());
}

nlohmann::json read_ws_json(websocket::stream<tcp::socket>& ws) {
  beast::flat_buffer buf;
  ws.read(buf);
  return nlohmann::json::parse(beast::buffers_to_string(buf.data()));
}

void connect_ws(websocket::stream<tcp::socket>& ws, std::uint16_t port) {
  ws.next_layer().connect(
      tcp::endpoint(asio::ip::address_v4::loopback(), port));
  ws.handshake("127.0.0.1:" + std::to_string(port), "/ws/stream");
  REQUIRE(read_ws_json(ws).at("type") == "hello");
}

void require_schema(const nlohmann::json& value, const std::string& file,
                    const std::string& definition) {
  scope_lab::test_support::SchemaChecker checker;
  const auto problems = checker.check(value, file, definition);
  CAPTURE(value, problems);
  REQUIRE(problems.empty());
}

template <typename EventT>
struct BusEventWaiter {
  std::mutex mu;
  std::condition_variable cv;
  std::vector<EventT> items;

  void push(EventT ev) {
    {
      std::scoped_lock lk(mu);
      items.push_back(std::move(ev));
    }
    cv.notify_all();
  }

  bool wait_for(std::size_t count, std::chrono::milliseconds timeout) {
    std::unique_lock lk(mu);
    return cv.wait_for(lk, timeout, [&]() { return items.size() >= count; });
  }
};

}  // namespace

TEST_CASE("Security 1: LAN fail-closed startup and relay_client rejection",
          "[security][transport]") {
  TempTestDir tmp("scope_lab_sec1_");
  const auto certs =
      scope_lab::test_support::generate_ephemeral_self_signed_cert(tmp.root());
  ws::Bus bus;

  SECTION("lan refuses startup without API token") {
    TransportSystem sys(bus, make_tx_opts({{"mode", "lan"},
                                           {"bind_host", "127.0.0.1"},
                                           {"http_port", 0},
                                           {"behind_tls_proxy", true}},
                                          std::string("")));
    auto res = sys.initialize(tmp.transport_cfg(), "{}");
    REQUIRE(!res.has_value());
    REQUIRE(sys.health().state == Health::Failed);
    REQUIRE(sys.health().detail.value_or("").find("InvalidTransportConfig") !=
            std::string::npos);
  }

  SECTION("lan refuses startup without TLS and without behind_tls_proxy") {
    TransportSystem sys(bus, make_tx_opts({{"mode", "lan"},
                                           {"bind_host", "127.0.0.1"},
                                           {"http_port", 0},
                                           {"tls_enabled", false},
                                           {"behind_tls_proxy", false}},
                                          std::string("secret-lan-token")));
    auto res = sys.initialize(tmp.transport_cfg(), "{}");
    REQUIRE(!res.has_value());
    REQUIRE(sys.health().state == Health::Failed);
    REQUIRE(sys.health().detail.value_or("").find("InvalidTransportConfig") !=
            std::string::npos);
  }

  SECTION("relay_client rejected with UnsupportedTransportMode") {
    TransportSystem sys(
        bus, make_tx_opts({{"mode", "relay_client"}, {"http_port", 0}},
                          std::string("secret-lan-token")));
    auto res = sys.initialize(tmp.transport_cfg(), "{}");
    REQUIRE(!res.has_value());
    REQUIRE(sys.health().state == Health::Failed);
    REQUIRE(sys.health().detail.value_or("").find("UnsupportedTransportMode") !=
            std::string::npos);
  }

  SECTION("lan succeeds with native OpenSSL TLS + token") {
    TransportSystem sys(
        bus, make_tx_opts({{"mode", "lan"},
                           {"bind_host", "127.0.0.1"},
                           {"http_port", 0},
                           {"tls_enabled", true},
                           {"tls_cert_path", certs.cert_path.string()},
                           {"tls_key_path", certs.key_path.string()}},
                          std::string("secret-lan-token")));
    REQUIRE(sys.initialize(tmp.transport_cfg(), "{}").has_value());
    REQUIRE(sys.start().has_value());
    REQUIRE(sys.health().state == Health::Healthy);
    const auto ep = sys.endpoint_info();
    REQUIRE(ep.tcp_listening);
    REQUIRE(ep.tls_enabled);
    REQUIRE(ep.auth_required);
    REQUIRE(ep.bound_http_port != 0U);
    REQUIRE(sys.stop().has_value());
    REQUIRE(sys.health().state == Health::Stopped);
  }

  SECTION("lan succeeds with behind_tls_proxy + token") {
    TransportSystem sys(bus, make_tx_opts({{"mode", "lan"},
                                           {"bind_host", "127.0.0.1"},
                                           {"http_port", 0},
                                           {"tls_enabled", false},
                                           {"behind_tls_proxy", true}},
                                          std::string("secret-lan-token")));
    REQUIRE(sys.initialize(tmp.transport_cfg(), "{}").has_value());
    REQUIRE(sys.start().has_value());
    REQUIRE(sys.endpoint_info().behind_tls_proxy);
    REQUIRE(sys.endpoint_info().auth_required);
    REQUIRE(sys.stop().has_value());
  }

  SECTION("native TLS fails start cleanly on missing cert/key files") {
    TransportSystem sys(
        bus,
        make_tx_opts({{"mode", "lan"},
                      {"bind_host", "127.0.0.1"},
                      {"http_port", 0},
                      {"tls_enabled", true},
                      {"tls_cert_path", (tmp.root() / "missing.pem").string()},
                      {"tls_key_path", (tmp.root() / "missing.key").string()}},
                     std::string("secret-lan-token")));
    REQUIRE(sys.initialize(tmp.transport_cfg(), "{}").has_value());
    auto start_res = sys.start();
    REQUIRE(!start_res.has_value());
    REQUIRE(sys.health().state == Health::Failed);
    REQUIRE(sys.health().detail.value_or("").find("BindFailed") !=
            std::string::npos);
  }
}

TEST_CASE(
    "Security 2 & 3: Live HTTPS Bearer, SPA traversal, and single-use WSS "
    "tickets",
    "[security][transport]") {
  FiveSystemFixture fx;
  const auto certs =
      scope_lab::test_support::generate_ephemeral_self_signed_cert(
          fx.tmp.root());
  const std::string kToken = "super-secret-lan-bearer-token-2026";

  std::atomic<std::int64_t> clock_offset_s{0};
  const auto base_tp = std::chrono::steady_clock::now();
  auto clock_fn = [&]() {
    return base_tp +
           std::chrono::seconds(clock_offset_s.load(std::memory_order_acquire));
  };

  auto opts = make_tx_opts(
      {{"node_id", "sec-bench-01"},
       {"mode", "lan"},
       {"bind_host", "127.0.0.1"},
       {"http_port", 0},
       {"uds_path", fx.tmp.uds_sock().string()},
       {"tls_enabled", true},
       {"tls_cert_path", certs.cert_path.string()},
       {"tls_key_path", certs.key_path.string()},
       {"ws_ticket_ttl_s", 10},
       {"ui_dist_dir", fx.tmp.ui_dist_dir().string()},
       {"allowed_origins", nlohmann::json::array({"https://127.0.0.1:20700"})}},
      kToken, true, true, false);
  opts.clock_now = clock_fn;
  fx.start_transport(std::move(opts));

  const std::uint16_t port = fx.transport_sys->endpoint_info().bound_http_port;
  REQUIRE(port != 0U);

  // 2a. Missing / wrong Bearer -> 401 Unauthorized (severity: recoverable)
  {
    ClientHttpRequest req_missing;
    req_missing.target = "/api/v1/status";
    const auto r_missing = send_https(port, req_missing);
    REQUIRE(r_missing.status == 401U);
    const auto j = nlohmann::json::parse(r_missing.body);
    REQUIRE(j.at("code") == "Unauthorized");
    REQUIRE(j.at("severity") == "recoverable");

    ClientHttpRequest req_wrong;
    req_wrong.target = "/api/v1/status";
    req_wrong.authorization = "Bearer wrong-token";
    const auto r_wrong = send_https(port, req_wrong);
    REQUIRE(r_wrong.status == 401U);
    REQUIRE(nlohmann::json::parse(r_wrong.body).at("code") == "Unauthorized");
  }

  // 2b. Valid Bearer -> 200 OK
  {
    ClientHttpRequest req_ok;
    req_ok.target = "/api/v1/status";
    req_ok.authorization = "Bearer " + kToken;
    req_ok.correlation_id = "corr-https-ok";
    const auto r_ok = send_https(port, req_ok);
    REQUIRE(r_ok.status == 200U);
    REQUIRE(r_ok.correlation_id == "corr-https-ok");
    const auto j = nlohmann::json::parse(r_ok.body);
    REQUIRE(j.at("node_id") == "sec-bench-01");
    REQUIRE(j.at("transport_mode") == "lan");
    REQUIRE(j.at("auth_required") == true);
  }

  // 2c. Public boot routes (ui-config & SPA assets + fallback) work without
  // Bearer
  {
    ClientHttpRequest r_ui;
    r_ui.target = "/api/v1/ui-config";
    REQUIRE(send_https(port, r_ui).status == 200U);

    ClientHttpRequest r_root;
    r_root.target = "/";
    const auto spa_root = send_https(port, r_root);
    REQUIRE(spa_root.status == 200U);
    REQUIRE(spa_root.body.find("scoped-spa-test") != std::string::npos);

    ClientHttpRequest r_spa;
    r_spa.target = "/captures/cap-1";
    const auto spa_route = send_https(port, r_spa);
    REQUIRE(spa_route.status == 200U);
    REQUIRE(spa_route.body.find("scoped-spa-test") != std::string::npos);

    ClientHttpRequest r_js;
    r_js.target = "/assets/app.js";
    const auto asset_js = send_https(port, r_js);
    REQUIRE(asset_js.status == 200U);
    REQUIRE(asset_js.content_type.find("javascript") != std::string::npos);
  }

  // 2d. SPA path traversal rejected cleanly
  {
    ClientHttpRequest t1;
    t1.target = "/../../etc/passwd";
    const auto trav1 = send_https(port, t1);
    REQUIRE(trav1.status == 400U);
    REQUIRE(nlohmann::json::parse(trav1.body).at("code") == "BadRequest");

    ClientHttpRequest t2;
    t2.target = "/%2e%2e/%2e%2e/etc/passwd";
    const auto trav2 = send_https(port, t2);
    REQUIRE(trav2.status == 400U);
    REQUIRE(nlohmann::json::parse(trav2.body).at("code") == "BadRequest");
  }

  // 3a. Issue single-use ws-ticket -> WSS connect -> hello + binary SCPF
  // preview
  ClientHttpRequest ticket_req;
  ticket_req.method = http::verb::post;
  ticket_req.target = "/api/v1/auth/ws-ticket";
  ticket_req.authorization = "Bearer " + kToken;
  ticket_req.body = "{}";
  const auto ticket_res = send_https(port, ticket_req);
  REQUIRE(ticket_res.status == 200U);
  const auto ticket_json = nlohmann::json::parse(ticket_res.body);
  REQUIRE(ticket_json.at("single_use") == true);
  const std::string ticket = ticket_json.at("ticket").get<std::string>();
  REQUIRE(ticket.size() == 64U);

  {
    asio::io_context ioc;
    ssl::context ctx(ssl::context::tls_client);
    ctx.set_verify_mode(ssl::verify_none);
    websocket::stream<ssl::stream<tcp::socket>> ws(ioc, ctx);
    ws.next_layer().lowest_layer().connect(
        tcp::endpoint(asio::ip::address_v4::loopback(), port));
    ws.next_layer().handshake(ssl::stream_base::client);
    ws.handshake("127.0.0.1:" + std::to_string(port),
                 "/ws/stream?ticket=" + ticket);

    beast::flat_buffer buf;
    ws.read(buf);
    REQUIRE(ws.got_text());
    const auto hello =
        nlohmann::json::parse(beast::buffers_to_string(buf.data()));
    REQUIRE(hello.at("type") == "hello");
    REQUIRE(hello.at("payload").at("node_id") == "sec-bench-01");
    REQUIRE(hello.at("payload").at("transport_mode") == "lan");
    buf.consume(buf.size());

    ws.text(true);
    ws.write(asio::buffer(
        std::string(R"({"type":"subscribe","preview_enabled":true})")));
    do {
      buf.consume(buf.size());
      ws.read(buf);  // Text events may arrive before the first frame.
    } while (!ws.got_binary());
    std::vector<std::byte> raw(buf.size());
    asio::buffer_copy(asio::buffer(raw), buf.data());
    auto decoded = ws::details::transport::decode_binary_envelope_frame(raw);
    REQUIRE(decoded.has_value());
    REQUIRE(decoded->bin_count > 0U);
    REQUIRE(decoded->analog_mask == 0x01U);

    beast::error_code close_ec;
    ws.close(websocket::close_code::normal, close_ec);
  }

  // 3b. Replaying the same ?ticket= fails with 401 InvalidWsTicket
  {
    asio::io_context ioc;
    ssl::context ctx(ssl::context::tls_client);
    ctx.set_verify_mode(ssl::verify_none);
    websocket::stream<ssl::stream<tcp::socket>> ws(ioc, ctx);
    ws.next_layer().lowest_layer().connect(
        tcp::endpoint(asio::ip::address_v4::loopback(), port));
    ws.next_layer().handshake(ssl::stream_base::client);
    websocket::response_type upgrade_res;
    beast::error_code ec;
    ws.handshake(upgrade_res, "127.0.0.1:" + std::to_string(port),
                 "/ws/stream?ticket=" + ticket, ec);
    REQUIRE(ec);
    REQUIRE(upgrade_res.result_int() == 401U);
    const auto j = nlohmann::json::parse(upgrade_res.body());
    REQUIRE(j.at("code") == "InvalidWsTicket");
    REQUIRE(j.at("severity") == "recoverable");
  }

  // 3c. Expired ticket returns 401 InvalidWsTicket
  {
    const auto t2_res = send_https(port, ticket_req);
    REQUIRE(t2_res.status == 200U);
    const std::string t2 =
        nlohmann::json::parse(t2_res.body).at("ticket").get<std::string>();
    clock_offset_s.store(15, std::memory_order_release);

    asio::io_context ioc;
    ssl::context ctx(ssl::context::tls_client);
    ctx.set_verify_mode(ssl::verify_none);
    websocket::stream<ssl::stream<tcp::socket>> ws(ioc, ctx);
    ws.next_layer().lowest_layer().connect(
        tcp::endpoint(asio::ip::address_v4::loopback(), port));
    ws.next_layer().handshake(ssl::stream_base::client);
    websocket::response_type upgrade_res;
    beast::error_code ec;
    ws.handshake(upgrade_res, "127.0.0.1:" + std::to_string(port),
                 "/ws/stream?ticket=" + t2, ec);
    REQUIRE(ec);
    REQUIRE(upgrade_res.result_int() == 401U);
    REQUIRE(nlohmann::json::parse(upgrade_res.body()).at("code") ==
            "InvalidWsTicket");
  }

  // 3d. ?token= query param is strictly forbidden
  {
    asio::io_context ioc;
    ssl::context ctx(ssl::context::tls_client);
    ctx.set_verify_mode(ssl::verify_none);
    websocket::stream<ssl::stream<tcp::socket>> ws(ioc, ctx);
    ws.next_layer().lowest_layer().connect(
        tcp::endpoint(asio::ip::address_v4::loopback(), port));
    ws.next_layer().handshake(ssl::stream_base::client);
    websocket::response_type upgrade_res;
    beast::error_code ec;
    ws.handshake(upgrade_res, "127.0.0.1:" + std::to_string(port),
                 "/ws/stream?token=" + kToken, ec);
    REQUIRE(ec);
    REQUIRE(upgrade_res.result_int() == 401U);
    REQUIRE(nlohmann::json::parse(upgrade_res.body()).at("code") ==
            "InvalidWsTicket");
  }
}

TEST_CASE("Security 4 & 5: Live Host, Origin, and allowed_cidrs guardrails",
          "[security][transport]") {
  FiveSystemFixture fx;
  fx.start_transport(make_tx_opts(
      {{"mode", "local"},
       {"bind_host", "127.0.0.1"},
       {"http_port", 0},
       {"allowed_cidrs", nlohmann::json::array({"127.0.0.0/8"})}}));
  const std::uint16_t port = fx.transport_sys->endpoint_info().bound_http_port;

  // 4a. Disallowed Origin -> 403 ForbiddenOrigin
  {
    ClientHttpRequest req;
    req.origin = "https://evil.example";
    const auto res = send_plain_http(port, req);
    REQUIRE(res.status == 403U);
    REQUIRE(nlohmann::json::parse(res.body).at("code") == "ForbiddenOrigin");
  }

  // 4b. Disallowed Host -> 403 ForbiddenOrigin
  {
    ClientHttpRequest req;
    req.host = "evil.example";
    const auto res = send_plain_http(port, req);
    REQUIRE(res.status == 403U);
    REQUIRE(nlohmann::json::parse(res.body).at("code") == "ForbiddenOrigin");
  }

  // 5a. Allowed CIDR 127.0.0.0/8 succeeds
  {
    ClientHttpRequest req;
    REQUIRE(send_plain_http(port, req).status == 200U);
  }

  // 5b. Restrictive CIDR 10.0.0.0/8 turns loopback 127.0.0.1 away
  {
    TempTestDir tmp2("scope_lab_cidr_");
    ws::Bus bus2;
    TransportSystem sys2(
        bus2, make_tx_opts(
                  {{"mode", "local"},
                   {"bind_host", "127.0.0.1"},
                   {"http_port", 0},
                   {"allowed_cidrs", nlohmann::json::array({"10.0.0.0/8"})}}));
    REQUIRE(sys2.initialize(tmp2.transport_cfg(), "{}").has_value());
    REQUIRE(sys2.start().has_value());
    const std::uint16_t p2 = sys2.endpoint_info().bound_http_port;
    // Closed as soon as it is accepted, before a request is read.
    asio::io_context ioc;
    tcp::socket sock(ioc);
    sock.connect(tcp::endpoint(asio::ip::address_v4::loopback(), p2));
    std::array<char, 1> byte{};
    boost::system::error_code ec;
    REQUIRE(asio::read(sock, asio::buffer(byte), ec) == 0U);
    REQUIRE(ec == asio::error::eof);
    REQUIRE(sys2.stop().has_value());
  }
}

TEST_CASE("The page works through a forwarded port, foreign pages do not",
          "[security][transport]") {
  FiveSystemFixture fx;
  fx.start_transport(
      make_tx_opts({{"mode", "local"},
                    {"bind_host", "127.0.0.1"},
                    {"http_port", 0},
                    {"ui_dist_dir", fx.tmp.ui_dist_dir().string()}}));
  const std::uint16_t port = fx.transport_sys->endpoint_info().bound_http_port;

  // What Chromium sends after `ssh -L 8080:127.0.0.1:<port>`.
  const auto status_of = [port](std::string target, std::string origin,
                                std::string second_host = "") {
    ClientHttpRequest req;
    req.target = std::move(target);
    req.host = "127.0.0.1:8080";
    req.second_host = std::move(second_host);
    req.origin = std::move(origin);
    return send_plain_http(port, req).status;
  };
  const auto ws_opens = [port](const std::string& origin) {
    asio::io_context ioc;
    websocket::stream<tcp::socket> ws(ioc);
    ws.next_layer().connect(
        tcp::endpoint(asio::ip::address_v4::loopback(), port));
    ws.set_option(websocket::stream_base::decorator(
        [&origin](websocket::request_type& req) {
          req.set(http::field::origin, origin);
        }));
    beast::error_code ec;
    ws.handshake("127.0.0.1:8080", "/ws/stream", ec);
    return !ec;
  };

  const std::string own = "http://127.0.0.1:8080";
  for (const char* target : {"/", "/assets/app.js", "/api/v1/status"}) {
    CAPTURE(target);
    CHECK(status_of(target, own) == 200U);
    CHECK(status_of(target, own, "evil.example") == 403U);
    CHECK(status_of(target, "", "127.0.0.1:8080") == 403U);
  }
  CHECK(ws_opens(own));

  for (const std::string foreign :
       {"https://evil.example", "http://evil.example:8080",
        "http://127.0.0.1:3000", "null"}) {
    CAPTURE(foreign);
    CHECK(status_of("/assets/app.js", foreign) == 403U);
    CHECK(status_of("/api/v1/status", foreign) == 403U);
    CHECK_FALSE(ws_opens(foreign));
  }
}

TEST_CASE("Clients learn that a capture could not be saved",
          "[security][transport]") {
  FiveSystemFixture fx;
  fx.start_transport(make_tx_opts(
      {{"mode", "local"}, {"bind_host", "127.0.0.1"}, {"http_port", 0}}));
  const std::uint16_t port = fx.transport_sys->endpoint_info().bound_http_port;
  // A file in place of the directory: no write can succeed, not even as root.
  std::filesystem::remove_all(fx.tmp.data_dir());
  std::ofstream(fx.tmp.data_dir()) << "not a directory";

  asio::io_context ioc;
  websocket::stream<tcp::socket> ws(ioc);
  connect_ws(ws, port);

  ClientHttpRequest req;
  req.method = http::verb::post;
  req.target = "/api/v1/capture";
  req.body = R"({"persist":true,"num_samples":1024,"request_id":"full-disk"})";
  const auto res = send_plain_http(port, req);
  REQUIRE(res.status == 200U);
  const auto capture_id = nlohmann::json::parse(res.body).at("capture_id");

  bool ready = false;
  for (;;) {
    const auto event = read_ws_json(ws);
    if (event.at("type") == "capture.ready") {
      ready = true;
    }
    if (event.at("type") != "capture.failed") {
      continue;
    }
    require_schema(event, "ws_events.schema.json", "WsCaptureFailedEvent");
    const auto& payload = event.at("payload");
    CHECK(payload.at("capture_id") == capture_id);
    CHECK(payload.at("request_id") == "full-disk");
    CHECK(payload.at("error").at("code") == "PersistenceFailed");
    CHECK(payload.at("error").dump().find(fx.tmp.root().string()) ==
          std::string::npos);
    break;
  }
  CHECK(ready);
}

TEST_CASE("Static UI files: no token in lan mode, caching and missing assets",
          "[security][transport]") {
  FiveSystemFixture fx;
  fx.start_transport(make_tx_opts(
      {{"mode", "lan"},
       {"bind_host", "127.0.0.1"},
       {"http_port", 0},
       {"behind_tls_proxy", true},
       {"ui_dist_dir", fx.tmp.ui_dist_dir().string()},
       {"allowed_origins", nlohmann::json::array({"https://127.0.0.1:20700"})}},
      std::string("static-files-token")));
  const std::uint16_t port = fx.transport_sys->endpoint_info().bound_http_port;

  // A browser has no token yet: the dialog that asks for it is in the page.
  const auto get = [port](std::string target) {
    ClientHttpRequest req;
    req.target = std::move(target);
    req.origin = "https://127.0.0.1:20700";
    return send_plain_http(port, req);
  };
  const std::string kImmutable = "public, max-age=31536000, immutable";

  for (const char* page : {"/", "/index.html", "/captures/abc"}) {
    const auto res = get(page);
    INFO(page);
    REQUIRE(res.status == 200U);
    REQUIRE(res.body.find("scoped-spa-test") != std::string::npos);
    REQUIRE(res.cache_control == "no-cache");
    REQUIRE(res.content_security_policy == "frame-ancestors 'none'");
    REQUIRE(res.content_type_options == "nosniff");
  }

  const auto js = get("/assets/app.js");
  REQUIRE(js.status == 200U);
  REQUIRE(js.cache_control == kImmutable);
  REQUIRE(js.content_security_policy == "frame-ancestors 'none'");
  REQUIRE(js.content_type_options == "nosniff");
  const auto font = get("/assets/font.woff2");
  REQUIRE(font.status == 200U);
  REQUIRE(font.content_type == "font/woff2");
  REQUIRE(font.cache_control == kImmutable);

  for (const char* missing : {"/assets/gone-1a2b.js", "/assets/nested/gone.css",
                              "/assets%2Fgone.js", "/./assets/gone.js"}) {
    const auto res = get(missing);
    INFO(missing);
    REQUIRE(res.status == 404U);
    REQUIRE(res.cache_control == "no-store");
    REQUIRE(nlohmann::json::parse(res.body).at("code") == "NotFound");
  }

  const auto api = get("/api/v1/status");
  REQUIRE(api.status == 401U);
  REQUIRE(api.cache_control == "no-store");
  REQUIRE(api.content_type_options == "nosniff");

  ClientHttpRequest evil_origin;
  evil_origin.target = "/assets/app.js";
  evil_origin.origin = "https://evil.example";
  REQUIRE(send_plain_http(port, evil_origin).status == 403U);
  ClientHttpRequest evil_host;
  evil_host.target = "/";
  evil_host.host = "evil.example";
  REQUIRE(send_plain_http(port, evil_host).status == 403U);
}

TEST_CASE(
    "Security 6: Live 0660 UDS parity, chunked /raw streaming & lock bypass",
    "[security][transport]") {
  FiveSystemFixture fx;
  const std::string kToken = "lan-secret-uds-bypass-test";
  fx.start_transport(make_tx_opts({{"node_id", "uds-bench"},
                                   {"mode", "lan"},
                                   {"bind_host", "127.0.0.1"},
                                   {"http_port", 0},
                                   {"uds_path", fx.tmp.uds_sock().string()},
                                   {"behind_tls_proxy", true}},
                                  kToken, true, true, false));

  const std::filesystem::path sock =
      fx.transport_sys->endpoint_info().resolved_uds_path;
  REQUIRE(!sock.empty());

  struct ::stat st{};
  REQUIRE(::stat(sock.c_str(), &st) == 0);
  REQUIRE(S_ISSOCK(st.st_mode));
  REQUIRE((st.st_mode & 07777U) == 0660U);

  // UDS GET /api/v1/status works without Bearer token
  {
    ClientHttpRequest req;
    const auto st_res = send_uds_http(sock, req);
    REQUIRE(st_res.status == 200U);
    REQUIRE(nlohmann::json::parse(st_res.body).at("node_id") == "uds-bench");
  }

  // UDS POST /api/v1/capture + GET /api/v1/captures/{id}/raw?part=bin&json
  ClientHttpRequest cap_req;
  cap_req.method = http::verb::post;
  cap_req.target = "/api/v1/capture";
  cap_req.body = R"({"persist":true,"num_samples":2048})";
  const auto cap_res = send_uds_http(sock, cap_req);
  REQUIRE(cap_res.status == 200U);
  const std::string cap_id =
      nlohmann::json::parse(cap_res.body).at("capture_id").get<std::string>();
  REQUIRE(fx.acquisition_sys.flush_persistence());

  // Stream raw .bin over UDS and compare byte-for-byte with on-disk .bin
  ClientHttpRequest bin_req;
  bin_req.target = "/api/v1/captures/" + cap_id + "/raw?part=bin";
  const auto raw_bin = send_uds_http(sock, bin_req);
  REQUIRE(raw_bin.status == 200U);
  REQUIRE(raw_bin.content_type == "application/octet-stream");
  REQUIRE(raw_bin.body.size() >= 8U);
  REQUIRE(raw_bin.body.substr(0, 8) == "SCOPBIN1");

  const std::filesystem::path bin_disk = fx.tmp.data_dir() / (cap_id + ".bin");
  std::ifstream in(bin_disk, std::ios::binary);
  const std::string disk_bytes((std::istreambuf_iterator<char>(in)),
                               std::istreambuf_iterator<char>());
  REQUIRE(raw_bin.body == disk_bytes);

  ClientHttpRequest json_req;
  json_req.target = "/api/v1/captures/" + cap_id + "/raw?part=json";
  const auto raw_json = send_uds_http(sock, json_req);
  REQUIRE(raw_json.status == 200U);
  REQUIRE(nlohmann::json::parse(raw_json.body).at("capture_id") == cap_id);

  // Run analysis on live capture via UDS (works in both debug & minimal)
  ClientHttpRequest caps_req;
  caps_req.target = "/api/v1/capabilities";
  const auto caps_res = send_uds_http(sock, caps_req);
  REQUIRE(caps_res.status == 200U);
  const bool has_plugins =
      !nlohmann::json::parse(caps_res.body).at("plugins").empty();

  ClientHttpRequest an_req;
  an_req.method = http::verb::post;
  an_req.target = "/api/v1/analyze";
  an_req.body = nlohmann::json{{"capture_id", cap_id},
                               {"plugin", "basic_voltage"},
                               {"params", {{"channel", "A"}}}}
                    .dump();
  const auto an_res = send_uds_http(sock, an_req);
  if (has_plugins) {
    REQUIRE(an_res.status == 200U);
    REQUIRE(nlohmann::json::parse(an_res.body).at("plugin") == "basic_voltage");
  } else {
    REQUIRE(an_res.status == 404U);
    REQUIRE(nlohmann::json::parse(an_res.body).at("code") == "PluginNotFound");
  }

  // Acquire Manual lock, then force-release over UDS without Bearer
  ClientHttpRequest lock_req;
  lock_req.method = http::verb::post;
  lock_req.target = "/api/v1/lock";
  lock_req.body = R"({"action":"acquire","holder_id":"browser-1"})";
  const auto lock_acq = send_uds_http(sock, lock_req);
  REQUIRE(lock_acq.status == 200U);
  REQUIRE(nlohmann::json::parse(lock_acq.body).at("lease").at("mode") ==
          "manual");

  ClientHttpRequest force_req;
  force_req.method = http::verb::post;
  force_req.target = "/api/v1/lock/force-release";
  force_req.body = R"({"reason":"admin recovery via uds"})";
  const auto force_rel = send_uds_http(sock, force_req);
  REQUIRE(force_rel.status == 200U);
  REQUIRE(nlohmann::json::parse(force_rel.body).at("lease").at("mode") ==
          "observe");
}

TEST_CASE(
    "Security 7: WS 1-slot drop-oldest preview mailbox & heartbeat timeout",
    "[security][transport]") {
  FiveSystemFixture fx;
  fx.start_transport(make_tx_opts({{"mode", "local"},
                                   {"bind_host", "127.0.0.1"},
                                   {"http_port", 0},
                                   {"ws_heartbeat_interval_s", 1},
                                   {"ws_heartbeat_timeout_s", 2}}));

  BusEventWaiter<TransportClientDisconnected> disc_waiter;
  BusEventWaiter<LeaseChanged> lease_waiter;
  auto ep = fx.bus.create_endpoint(
      ws::EndpointConfig{.name = "sec7.observer", .queue_capacity = 32});
  REQUIRE(ep.has_value());
  auto h1 = fx.bus.subscribe<TransportClientDisconnected>(
      *ep,
      [&](const TransportClientDisconnected& ev) { disc_waiter.push(ev); });
  auto h2 = fx.bus.subscribe<LeaseChanged>(
      *ep, [&](const LeaseChanged& ev) { lease_waiter.push(ev); });
  REQUIRE(h1.has_value());
  REQUIRE(h2.has_value());
  REQUIRE((*ep)->start_worker().has_value());

  const std::uint16_t port = fx.transport_sys->endpoint_info().bound_http_port;

  // Connect WS client with a tiny receive buffer so the 1-slot drop-oldest
  // mailbox deterministically triggers drops when the client stops reading.
  asio::io_context ioc;
  websocket::stream<tcp::socket> ws(ioc);
  ws.next_layer().open(tcp::v4());
  ws.next_layer().set_option(asio::socket_base::receive_buffer_size(4096));
  ws.next_layer().connect(
      tcp::endpoint(asio::ip::address_v4::loopback(), port));
  ws.handshake("127.0.0.1:" + std::to_string(port), "/ws/stream");

  beast::flat_buffer buf;
  ws.read(buf);
  const auto hello =
      nlohmann::json::parse(beast::buffers_to_string(buf.data()));
  REQUIRE(hello.at("type") == "hello");
  const std::string ws_id =
      hello.at("payload").at("ws_client_id").get<std::string>();
  buf.consume(buf.size());

  ws.text(true);
  ws.write(asio::buffer(
      std::string(R"({"type":"subscribe","preview_enabled":true})")));

  // Bind Manual lease to this ws_client_id so heartbeat disconnect triggers
  // NotifyWsClientDisconnected -> LeaseLock grace expiry -> Observe.
  auto lease_res = fx.bus.send_request<HardwareResult<LeaseOperationResult>>(
      AcquireLease{.holder_id = "browser-hb", .ws_client_id = ws_id}, {},
      std::chrono::milliseconds{2000});
  REQUIRE(lease_res.has_value());
  REQUIRE(lease_res->has_value());

  // Flood rapid large preview frames while client stops reading -> publisher
  // never blocks and 1-slot drop-oldest mailbox increments frames_dropped.
  const auto large_preview = make_sample_preview(1U, 4096U);
  const auto t0 = std::chrono::steady_clock::now();
  for (std::uint64_t seq = 1U; seq <= 300U; ++seq) {
    discard_result(fx.bus.publish(large_preview));
  }
  const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                              std::chrono::steady_clock::now() - t0)
                              .count();
  REQUIRE(elapsed_ms < 1000);

  // Give preview endpoint a brief moment to push frames into the session
  // mailbox and verify drops occurred without blocking publisher.
  bool saw_drops = false;
  for (int attempt = 0; attempt < 20; ++attempt) {
    std::this_thread::sleep_for(std::chrono::milliseconds(25));
    const auto snap = fx.transport_sys->status_snapshot();
    if (snap.clients.size() == 1U && snap.clients[0].frames_dropped > 0U) {
      saw_drops = true;
      break;
    }
  }
  REQUIRE(saw_drops);

  // Client stops reading so RFC 6455 pings go unanswered -> heartbeat timeout
  // closes client and emits TransportClientDisconnected +
  // NotifyWsClientDisconnected.
  REQUIRE(disc_waiter.wait_for(1U, std::chrono::milliseconds{5000}));
  {
    std::scoped_lock lk(disc_waiter.mu);
    REQUIRE(disc_waiter.items.front().ws_client_id == ws_id);
    REQUIRE(disc_waiter.items.front().reason == "heartbeat_timeout");
  }

  // Wait for LeaseLock grace timer (1s) to revert Manual -> Observe
  bool reverted = false;
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(4);
  while (std::chrono::steady_clock::now() < deadline) {
    {
      std::scoped_lock lk(lease_waiter.mu);
      for (const auto& ev : lease_waiter.items) {
        if (ev.lease.mode == ws::systems::hardware::ControlMode::Observe) {
          reverted = true;
          break;
        }
      }
    }
    if (reverted) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  REQUIRE(reverted);

  h1->unsubscribe();
  h2->unsubscribe();
  discard_result((*ep)->stop_and_drain());
}

TEST_CASE(
    "Security 8 & 9: Traversal, body limits & deterministic malformed fuzz "
    "corpus",
    "[security][fuzz][transport]") {
  FiveSystemFixture fx;
  fx.start_transport(make_tx_opts({{"mode", "local"},
                                   {"bind_host", "127.0.0.1"},
                                   {"http_port", 0},
                                   {"max_request_body_bytes", 2048}}));
  const std::uint16_t port = fx.transport_sys->endpoint_info().bound_http_port;

  // 8a. capture_id path traversal -> 400 InvalidCaptureId
  for (const std::string& bad_path : std::vector<std::string>{
           "/api/v1/captures/..%2fetc%2fpasswd",
           "/api/v1/captures/cap%5cbad",
           "/api/v1/captures/cap%00null",
           "/api/v1/captures/..",
       }) {
    ClientHttpRequest req;
    req.target = bad_path;
    const auto r = send_plain_http(port, req);
    REQUIRE(r.status == 400U);
    REQUIRE(nlohmann::json::parse(r.body).at("code") == "InvalidCaptureId");
  }

  // 8b. Oversized body (> max_request_body_bytes) -> 400 BadRequest
  {
    ClientHttpRequest req;
    req.method = http::verb::post;
    req.target = "/api/v1/capture";
    req.body = std::string(4096U, 'A');
    const auto r = send_plain_http(port, req);
    REQUIRE(r.status == 400U);
    const auto j = nlohmann::json::parse(r.body);
    REQUIRE(j.at("code") == "BadRequest");
    REQUIRE(j.at("severity") == "recoverable");
  }

  // 9a. Deterministic malformed JSON corpus across REST write endpoints
  std::mt19937_64 rng(0x5C09E1AB2026ULL);
  const std::vector<std::string> fixed_bad_bodies{
      "",
      "{",
      "[]",
      "null",
      "42",
      "\"string\"",
      R"({"unknown_field":123})",
      R"({"capture_id":"../escape","plugin":"basic_voltage"})",
      R"({"action":"invalid_action","holder_id":"x"})",
      R"({"timeout_ms":-5,"num_samples":"nan"})",
      R"({"config":{"resolution_bits":999,"channels":"bad"}})",
      std::string(R"({"a":")") + std::string(512U, '\\') + R"("})",
  };
  const std::vector<std::pair<http::verb, std::string>> routes{
      {http::verb::put, "/api/v1/config"},
      {http::verb::post, "/api/v1/capture"},
      {http::verb::post, "/api/v1/analyze"},
      {http::verb::post, "/api/v1/lock"},
  };

  for (const auto& [verb, target] : routes) {
    for (const auto& body : fixed_bad_bodies) {
      ClientHttpRequest req;
      req.method = verb;
      req.target = target;
      req.body = body;
      const auto r = send_plain_http(port, req);
      REQUIRE((r.status == 200U || r.status == 400U || r.status == 404U ||
               r.status == 409U));
      REQUIRE(nlohmann::json::accept(r.body));
    }
    for (int i = 0; i < 20; ++i) {
      const std::size_t len = 1U + static_cast<std::size_t>(rng() % 192U);
      std::string fuzz_body(len, '\0');
      for (char& ch : fuzz_body) {
        ch = static_cast<char>(rng() & 0xFFU);
      }
      ClientHttpRequest req;
      req.method = verb;
      req.target = target;
      req.body = fuzz_body;
      const auto r = send_plain_http(port, req);
      REQUIRE(r.status >= 400U);
      REQUIRE(r.status < 500U);
      REQUIRE(nlohmann::json::accept(r.body));
    }
  }

  // 9b. Deterministic malformed WS client text & binary messages
  {
    asio::io_context ioc;
    websocket::stream<tcp::socket> ws(ioc);
    ws.next_layer().connect(
        tcp::endpoint(asio::ip::address_v4::loopback(), port));
    ws.handshake("127.0.0.1:" + std::to_string(port), "/ws/stream");

    beast::flat_buffer buf;
    ws.read(buf);
    buf.consume(buf.size());

    const std::vector<std::string> bad_ws_msgs{
        "not json",
        "{",
        "[]",
        "{}",
        R"({"type":123})",
        R"({"type":"unknown_cmd"})",
        R"({"type":"subscribe","preview_bins":128})",
        R"({"type":"subscribe","extra":true})",
        R"({"type":"ping"})",
        R"({"type":"ping","client_ts_ms":-1})",
        R"({"type":"ping","extra":1})",
    };
    for (const auto& msg : bad_ws_msgs) {
      ws.text(true);
      ws.write(asio::buffer(msg));
      // Events of the captures that 9a started may still arrive in between.
      nlohmann::json j;
      do {
        buf.consume(buf.size());
        ws.read(buf);
        REQUIRE(ws.got_text());
        j = nlohmann::json::parse(beast::buffers_to_string(buf.data()));
      } while (j.at("type").get<std::string>().starts_with("capture."));
      REQUIRE(j.at("type") == "error");
      REQUIRE(j.at("payload").at("error").at("code") == "BadRequest");
      REQUIRE(j.at("payload").at("error").at("severity") == "recoverable");
      buf.consume(buf.size());
    }

    // Binary client message -> structured WS error, connection stays healthy
    ws.binary(true);
    const std::array<std::uint8_t, 8> bin_payload{1, 2, 3, 4, 5, 6, 7, 8};
    ws.write(asio::buffer(bin_payload));
    ws.read(buf);
    REQUIRE(ws.got_text());
    REQUIRE(nlohmann::json::parse(beast::buffers_to_string(buf.data()))
                .at("type") == "error");
    buf.consume(buf.size());

    // Valid client ping & subscribe still succeed afterward
    ws.text(true);
    ws.write(asio::buffer(std::string(R"({"type":"ping","client_ts_ms":42})")));
    ws.write(asio::buffer(
        std::string(R"({"type":"subscribe","preview_enabled":true})")));

    beast::error_code close_ec;
    ws.close(websocket::close_code::normal, close_ec);
  }

  // 9c. Deterministic binary SCPF decoder fuzz corpus (0..512 B, bit flips,
  // integer overflow bin_count, NaN/Inf floats)
  std::vector<std::byte> valid_frame;
  REQUIRE(ws::details::transport::encode_binary_envelope_frame(
              make_sample_preview(7U), valid_frame)
              .has_value());
  REQUIRE(ws::details::transport::decode_binary_envelope_frame(valid_frame)
              .has_value());

  for (std::size_t n = 0; n < valid_frame.size(); ++n) {
    auto res = ws::details::transport::decode_binary_envelope_frame(
        std::span<const std::byte>(valid_frame.data(), n));
    REQUIRE(!res.has_value());
  }

  for (std::size_t idx = 0; idx < valid_frame.size(); ++idx) {
    auto mutated = valid_frame;
    mutated[idx] ^= std::byte{0x80};
    discard_result(
        ws::details::transport::decode_binary_envelope_frame(mutated));
  }

  {
    auto overflow_frame = valid_frame;
    overflow_frame[7] = std::byte{0xFF};
    overflow_frame[12] = std::byte{0xFF};
    overflow_frame[13] = std::byte{0xFF};
    overflow_frame[14] = std::byte{0xFF};
    overflow_frame[15] = std::byte{0xFF};
    REQUIRE(
        !ws::details::transport::decode_binary_envelope_frame(overflow_frame)
             .has_value());

    auto nan_frame = valid_frame;
    const float nan_val = std::numeric_limits<float>::quiet_NaN();
    std::memcpy(nan_frame.data() + 40, &nan_val, sizeof(nan_val));
    REQUIRE(!ws::details::transport::decode_binary_envelope_frame(nan_frame)
                 .has_value());

    auto inf_frame = valid_frame;
    const float inf_val = std::numeric_limits<float>::infinity();
    std::memcpy(inf_frame.data() + 44, &inf_val, sizeof(inf_val));
    REQUIRE(!ws::details::transport::decode_binary_envelope_frame(inf_frame)
                 .has_value());
  }

  for (int i = 0; i < 400; ++i) {
    const auto len = static_cast<std::size_t>(rng() % 513U);
    std::vector<std::byte> fuzz(len);
    for (auto& b : fuzz) {
      b = static_cast<std::byte>(rng() & 0xFFU);
    }
    if (len >= 4U && (i % 3 == 0)) {
      fuzz[0] = std::byte{'S'};
      fuzz[1] = std::byte{'C'};
      fuzz[2] = std::byte{'P'};
      fuzz[3] = std::byte{'F'};
    }
    discard_result(ws::details::transport::decode_binary_envelope_frame(fuzz));
  }
}

TEST_CASE("Security 10: Isolated PORTMAP_HOME claim, collision & release",
          "[security][transport]") {
  TempTestDir tmp("scope_lab_pm_");
  const std::filesystem::path pm_home = tmp.root() / "portmap_home";
  std::filesystem::create_directories(pm_home);

  // Pick a free ephemeral port first, then release it so TransportSystem can
  // claim a concrete non-zero port via portmap.
  std::uint16_t free_port = 0U;
  {
    asio::io_context ioc;
    tcp::acceptor probe(ioc,
                        tcp::endpoint(asio::ip::address_v4::loopback(), 0));
    free_port = probe.local_endpoint().port();
  }
  REQUIRE(free_port != 0U);

  // 10a. Deterministic isolated claim / collision / release via fake portmap
  const std::filesystem::path fake_pm = tmp.root() / "isolated_portmap.sh";
  {
    std::ofstream out(fake_pm);
    out << "#!/usr/bin/env bash\n"
        << "set -euo pipefail\n"
        << "STATE_FILE=\"" << (pm_home / "claims.txt").string() << "\"\n"
        << "CMD=\"${1:-}\"\n"
        << "if [ \"$CMD\" = \"claim\" ]; then\n"
        << "  if [ -f \"$STATE_FILE\" ]; then\n"
        << "    echo \"port already claimed by owner-app (pid 99999)\" >&2\n"
        << "    exit 1\n"
        << "  fi\n"
        << "  echo \"$*\" > \"$STATE_FILE\"\n"
        << "  exit 0\n"
        << "elif [ \"$CMD\" = \"release\" ]; then\n"
        << "  rm -f \"$STATE_FILE\"\n"
        << "  exit 0\n"
        << "fi\n"
        << "exit 3\n";
  }
  ::chmod(fake_pm.c_str(), 0700U);

  ws::Bus bus1;
  auto opts1 = make_tx_opts(
      {{"mode", "local"}, {"bind_host", "127.0.0.1"}, {"http_port", free_port}},
      std::string(""), true, false, true);
  opts1.portmap_script_path = fake_pm;
  TransportSystem sys1(bus1, std::move(opts1));
  REQUIRE(sys1.initialize(tmp.transport_cfg(), "{}").has_value());
  REQUIRE(sys1.start().has_value());
  REQUIRE(sys1.endpoint_info().portmap_claimed);
  REQUIRE(std::filesystem::exists(pm_home / "claims.txt"));

  ws::Bus bus2;
  auto opts2 = make_tx_opts(
      {{"mode", "local"}, {"bind_host", "127.0.0.1"}, {"http_port", free_port}},
      std::string(""), true, false, true);
  opts2.portmap_script_path = fake_pm;
  TransportSystem sys2(bus2, std::move(opts2));
  REQUIRE(sys2.initialize(tmp.transport_cfg(), "{}").has_value());
  // A second daemon on a running one's port must leave its claim alone.
  REQUIRE(!sys2.start().has_value());
  REQUIRE(sys2.health().detail.value_or("").contains("BindFailed"));
  REQUIRE(std::filesystem::exists(pm_home / "claims.txt"));

  // A free port claimed by another application is a collision.
  REQUIRE(sys1.stop().has_value());
  REQUIRE(!std::filesystem::exists(pm_home / "claims.txt"));
  std::ofstream(pm_home / "claims.txt") << "owner-app";
  auto col_res = sys2.start();
  REQUIRE(!col_res.has_value());
  REQUIRE(sys2.health().state == Health::Failed);
  REQUIRE(sys2.health().detail.value_or("").find("PortmapCollision") !=
          std::string::npos);
  REQUIRE(sys2.health().detail.value_or("").find("owner-app") !=
          std::string::npos);

  REQUIRE(std::filesystem::exists(pm_home / "claims.txt"));

  // 10b. Real scripts/portmap.sh wrapper with isolated PORTMAP_HOME (handles
  // both installed exit 0 and container-uninstalled exit 3 non-fatally)
  const std::filesystem::path real_pm_wrap =
      tmp.root() / "real_portmap_wrap.sh";
  {
    std::ofstream out(real_pm_wrap);
    out << "#!/usr/bin/env bash\n"
        << "export PORTMAP_HOME=\"" << (pm_home / "real").string() << "\"\n"
        << "mkdir -p \"$PORTMAP_HOME\"\n"
        << "exec \"" << std::filesystem::absolute("scripts/portmap.sh").string()
        << "\" \"$@\"\n";
  }
  ::chmod(real_pm_wrap.c_str(), 0700U);

  ws::Bus bus3;
  auto opts3 = make_tx_opts(
      {{"mode", "local"}, {"bind_host", "127.0.0.1"}, {"http_port", free_port}},
      std::string(""), true, false, true);
  opts3.portmap_script_path = real_pm_wrap;
  TransportSystem sys3(bus3, std::move(opts3));
  REQUIRE(sys3.initialize(tmp.transport_cfg(), "{}").has_value());
  REQUIRE(sys3.start().has_value());
  REQUIRE(sys3.stop().has_value());
}

TEST_CASE(
    "Security 11: WS event bridge, ConfigChanged hot-reload & UDS bind safety",
    "[security][transport]") {
  FiveSystemFixture fx;
  fx.start_transport(make_tx_opts({{"mode", "local"},
                                   {"bind_host", "127.0.0.1"},
                                   {"http_port", 0},
                                   {"uds_path", fx.tmp.uds_sock().string()}},
                                  std::string(""), true, true, false));

  const std::uint16_t port = fx.transport_sys->endpoint_info().bound_http_port;

  // Connect WS client to observe bridged JSON events
  asio::io_context ioc;
  websocket::stream<tcp::socket> ws(ioc);
  ws.next_layer().connect(
      tcp::endpoint(asio::ip::address_v4::loopback(), port));
  ws.handshake("127.0.0.1:" + std::to_string(port), "/ws/stream");

  beast::flat_buffer buf;
  ws.read(buf);
  REQUIRE(
      nlohmann::json::parse(beast::buffers_to_string(buf.data())).at("type") ==
      "hello");
  buf.consume(buf.size());

  // Trigger a capture + agent envelope slice -> expect capture.ready and
  // agent.inspection_recorded bridged onto /ws/stream.
  ClientHttpRequest cap_req;
  cap_req.method = http::verb::post;
  cap_req.target = "/api/v1/capture";
  cap_req.body = R"({"persist":false,"num_samples":1024,"source":"ui"})";
  const auto cap_res = send_plain_http(port, cap_req);
  REQUIRE(cap_res.status == 200U);
  const std::string cap_id =
      nlohmann::json::parse(cap_res.body).at("capture_id").get<std::string>();

  ClientHttpRequest analyze_req;
  analyze_req.method = http::verb::post;
  analyze_req.target = "/api/v1/analyze";
  analyze_req.body = R"({"capture_id":")" + cap_id +
                     R"(","plugin":"basic_voltage","source":"agent"})";
  const auto analyze_res = send_plain_http(port, analyze_req);
  const bool has_plugins = analyze_res.status == 200U;
  analyze_req.body = R"({"capture_id":")" + cap_id +
                     R"(","plugin":"basic_voltage","source":"robot"})";
  REQUIRE(send_plain_http(port, analyze_req).status == 400U);
  cap_req.body = R"({"source":1})";
  REQUIRE(send_plain_http(port, cap_req).status == 400U);

  ClientHttpRequest slice_req;
  slice_req.target = "/api/v1/captures/" + cap_id +
                     "/envelope?bins=64&source=agent&source_tool=sec-test";
  REQUIRE(send_plain_http(port, slice_req).status == 200U);

  // Publish ConfigChanged hot-reload lowering max_request_body_bytes to 1024
  ws::systems::config::ConfigChanged cfg_ev;
  cfg_ev.target = ws::systems::config::ConfigTarget::System;
  cfg_ev.system = "transport";
  cfg_ev.diffs.push_back(ws::systems::config::ConfigFieldDiff{
      .system = "transport",
      .field_path = "max_request_body_bytes",
      .old_value_json = "1048576",
      .new_value_json = "1024",
      .requires_restart = false,
  });
  const auto cfg_pub = fx.bus.publish(std::move(cfg_ev));
  REQUIRE(cfg_pub.has_value());

  bool saw_capture_ready = false;
  bool saw_inspection = false;
  bool saw_config_changed = false;
  bool saw_analysis = !has_plugins;  // The minimal preset has none.
  const auto check_event = [](const nlohmann::json& event,
                              const std::string& definition) {
    scope_lab::test_support::SchemaChecker checker;
    const auto problems =
        checker.check(event, "ws_events.schema.json", definition);
    CAPTURE(event, problems);
    REQUIRE(problems.empty());
  };
  for (int i = 0; i < 12 && !(saw_capture_ready && saw_inspection &&
                              saw_config_changed && saw_analysis);
       ++i) {
    ws.read(buf);
    const auto j = nlohmann::json::parse(beast::buffers_to_string(buf.data()));
    buf.consume(buf.size());
    const std::string type = j.at("type").get<std::string>();
    if (type == "capture.ready") {
      check_event(j, "WsCaptureReadyEvent");
      REQUIRE(j.at("payload").at("temporary") == true);
      REQUIRE(j.at("payload").at("source") == "ui");
      saw_capture_ready = true;
    } else if (type == "analysis.completed") {
      check_event(j, "WsAnalysisCompletedEvent");
      const auto& payload = j.at("payload");
      REQUIRE(payload.at("source") == "agent");
      REQUIRE(payload.at("channels") == nlohmann::json::array({"A"}));
      REQUIRE(payload.at("t_start_ns").get<std::int64_t>() < 0);
      REQUIRE(payload.at("t_end_ns").get<std::int64_t>() > 0);
      saw_analysis = true;
    } else if (type == "agent.inspection_recorded") {
      saw_inspection = true;
    } else if (type == "config.changed") {
      saw_config_changed = true;
    }
  }
  REQUIRE(saw_capture_ready);
  REQUIRE(saw_inspection);
  REQUIRE(saw_config_changed);
  REQUIRE(saw_analysis);

  // Verify hot-reloaded max_request_body_bytes = 1024 is now enforced live
  ClientHttpRequest big_req;
  big_req.method = http::verb::post;
  big_req.target = "/api/v1/capture";
  big_req.body = std::string(2048U, 'X');
  REQUIRE(send_plain_http(port, big_req).status == 400U);

  beast::error_code close_ec;
  ws.close(websocket::close_code::normal, close_ec);

  // UDS bind safety: refuse to overwrite an existing regular file
  const std::filesystem::path regular_file = fx.tmp.root() / "not_a_socket";
  {
    std::ofstream out(regular_file);
    out << "do-not-delete\n";
  }
  ws::Bus bus_uds;
  TransportSystem uds_bad(bus_uds,
                          make_tx_opts({{"mode", "local"},
                                        {"bind_host", "127.0.0.1"},
                                        {"http_port", 0},
                                        {"uds_path", regular_file.string()}},
                                       std::string(""), false, true, false));
  REQUIRE(uds_bad.initialize(fx.tmp.transport_cfg(), "{}").has_value());
  REQUIRE(!uds_bad.start().has_value());
  REQUIRE(std::filesystem::is_regular_file(regular_file));
}

TEST_CASE(
    "Security 12: Live HTTP 499 CaptureAborted wire status & single ui.json "
    "config.changed",
    "[security][transport]") {
  // 12a. Live HTTP wire status line for CaptureAborted must be valid
  // "HTTP/1.1 499 Client Closed Request" (never "HTTP/1.1 000").
  {
    ws::Bus bus;
    auto ep_res = bus.create_endpoint(
        ws::EndpointConfig{.name = "abort.acq", .queue_capacity = 8});
    REQUIRE(ep_res.has_value());
    auto ep = std::move(*ep_res);
    auto reg = bus.register_request_handler<
        ws::systems::acquisition::RequestCapture>(
        ep,
        [](const ws::systems::acquisition::RequestCapture&)
            -> ws::systems::acquisition::AcquisitionResult<
                ws::systems::acquisition::CaptureSubmission> {
          std::promise<ws::systems::acquisition::CaptureResult> prom;
          prom.set_value(std::unexpected(ws::systems::acquisition::CaptureError{
              .error = ws::make_error(
                  ws::systems::acquisition::AcquisitionErrorCode::QueueFull,
                  "Capture aborted by peer", "hardware"),
              .upstream_domain = "hardware",
              .upstream_code = "CaptureAborted",
          }));
          return ws::systems::acquisition::CaptureSubmission{
              .future = prom.get_future().share(),
              .deduplicated = false,
          };
        });
    REQUIRE(reg.has_value());
    REQUIRE(ep->start_worker().has_value());

    ws::systems::transport::TransportSettings settings;
    settings.mode = ws::systems::transport::TransportMode::Local;
    settings.bind_host = "127.0.0.1";
    settings.http_port = 0;
    auto auth_res =
        ws::details::transport::AuthMiddleware::create(settings, "", 0);
    REQUIRE(auth_res.has_value());
    ws::details::transport::ApiDispatcherConfig disp_cfg;
    disp_cfg.node_id = "wire-499-node";
    ws::details::transport::ApiDispatcher dispatcher(bus, *auth_res, disp_cfg);

    ws::details::transport::BeastServerConfig srv_cfg;
    srv_cfg.node_id = "wire-499-node";
    srv_cfg.bind_host = "127.0.0.1";
    srv_cfg.http_port = 0;
    ws::details::transport::BeastServer server(dispatcher, *auth_res, srv_cfg);
    REQUIRE(server.start().has_value());
    const std::uint16_t port = server.bound_port();
    auth_res->set_bound_http_port(port);

    asio::io_context ioc;
    tcp::socket sock(ioc);
    sock.connect(tcp::endpoint(asio::ip::address_v4::loopback(), port));
    const std::string raw_req =
        "POST /api/v1/capture HTTP/1.1\r\n"
        "Host: 127.0.0.1:" +
        std::to_string(port) +
        "\r\n"
        "Content-Type: application/json\r\n"
        "Content-Length: 2\r\n"
        "Connection: close\r\n"
        "\r\n"
        "{}";
    asio::write(sock, asio::buffer(raw_req));

    std::string raw_resp;
    boost::system::error_code read_ec;
    asio::read(sock, asio::dynamic_buffer(raw_resp), read_ec);
    const std::size_t line_end = raw_resp.find("\r\n");
    REQUIRE(line_end != std::string::npos);
    REQUIRE(raw_resp.substr(0, line_end) ==
            "HTTP/1.1 499 Client Closed Request");
    const std::size_t body_sep = raw_resp.find("\r\n\r\n");
    REQUIRE(body_sep != std::string::npos);
    const auto err_json = nlohmann::json::parse(raw_resp.substr(body_sep + 4U));
    REQUIRE(err_json.at("code") == "CaptureAborted");
    REQUIRE(err_json.at("severity") == "recoverable");
    REQUIRE(err_json.at("source") == "hardware");

    server.stop();
    reg->unsubscribe();
    discard_result(ep->stop_and_drain());
  }

  // 12b. Hot-reloading config/ui.json emits exactly ONE config.changed WS
  // frame (never duplicated by UiConfigUpdated + ConfigChanged).
  {
    FiveSystemFixture fx;
    fx.start_transport(make_tx_opts(
        {{"mode", "local"}, {"bind_host", "127.0.0.1"}, {"http_port", 0}},
        std::string(""), true, false, false));
    const std::uint16_t port =
        fx.transport_sys->endpoint_info().bound_http_port;

    asio::io_context ioc;
    websocket::stream<tcp::socket> ws(ioc);
    ws.next_layer().connect(
        tcp::endpoint(asio::ip::address_v4::loopback(), port));
    ws.handshake("127.0.0.1:" + std::to_string(port), "/ws/stream");

    beast::flat_buffer buf;
    ws.read(buf);
    REQUIRE(nlohmann::json::parse(beast::buffers_to_string(buf.data()))
                .at("type") == "hello");
    buf.consume(buf.size());

    const std::filesystem::path ui_cfg_path = fx.tmp.root() / "config/ui.json";
    nlohmann::json ui_json;
    {
      std::ifstream in(ui_cfg_path);
      REQUIRE(in.is_open());
      in >> ui_json;
    }
    const std::string cur_theme = ui_json.at("theme").get<std::string>();
    ui_json["theme"] = (cur_theme == "dark") ? "light" : "dark";
    {
      std::ofstream out(ui_cfg_path, std::ios::trunc);
      REQUIRE(out.is_open());
      out << ui_json.dump(2) << '\n';
    }
    REQUIRE(fx.config_sys.poll_watched_files() >= 1U);

    // Trigger a subsequent capture.ready event on the same FIFO control
    // endpoint as a deterministic fence after the ui.json reload events.
    ClientHttpRequest cap_req;
    cap_req.method = http::verb::post;
    cap_req.target = "/api/v1/capture";
    cap_req.body = R"({"persist":false,"num_samples":512})";
    REQUIRE(send_plain_http(port, cap_req).status == 200U);

    int ui_config_changed_count = 0;
    bool saw_capture_ready = false;
    for (int i = 0; i < 16 && !saw_capture_ready; ++i) {
      ws.read(buf);
      const auto j =
          nlohmann::json::parse(beast::buffers_to_string(buf.data()));
      buf.consume(buf.size());
      const std::string type = j.at("type").get<std::string>();
      if (type == "config.changed" && j.at("payload").at("target") == "ui") {
        ++ui_config_changed_count;
      } else if (type == "capture.ready") {
        saw_capture_ready = true;
      }
    }
    REQUIRE(saw_capture_ready);
    REQUIRE(ui_config_changed_count == 1);

    beast::error_code close_ec;
    ws.close(websocket::close_code::normal, close_ec);
  }
}

TEST_CASE("Accepted TCP connections have TCP_NODELAY set",
          "[security][transport]") {
  const bool tls = GENERATE(false, true);
  CAPTURE(tls);

  FiveSystemFixture fx;
  nlohmann::json overrides{
      {"mode", "local"}, {"bind_host", "127.0.0.1"}, {"http_port", 0}};
  if (tls) {
    const auto certs =
        scope_lab::test_support::generate_ephemeral_self_signed_cert(
            fx.tmp.root());
    overrides["tls_enabled"] = true;
    overrides["tls_cert_path"] = certs.cert_path.string();
    overrides["tls_key_path"] = certs.key_path.string();
  }
  fx.start_transport(make_tx_opts(overrides));
  const std::uint16_t port = fx.transport_sys->endpoint_info().bound_http_port;

  asio::io_context ioc;
  ssl::context ctx(ssl::context::tls_client);
  ctx.set_verify_mode(ssl::verify_none);
  ssl::stream<tcp::socket> stream(ioc, ctx);
  stream.lowest_layer().connect(
      tcp::endpoint(asio::ip::address_v4::loopback(), port));
  if (tls) {
    stream.handshake(ssl::stream_base::client);
    keep_alive_status_request(stream);
  } else {
    keep_alive_status_request(stream.next_layer());
  }

  const auto nodelay = accepted_socket_nodelay(
      port, stream.lowest_layer().local_endpoint().port());
  REQUIRE(nodelay == std::optional<bool>(true));
}

TEST_CASE("WebSocket ping is answered with pong to that client only",
          "[security][transport]") {
  FiveSystemFixture fx;
  fx.start_transport(make_tx_opts(
      {{"mode", "local"}, {"bind_host", "127.0.0.1"}, {"http_port", 0}}));
  const std::uint16_t port = fx.transport_sys->endpoint_info().bound_http_port;

  asio::io_context ioc;
  websocket::stream<tcp::socket> first(ioc);
  websocket::stream<tcp::socket> second(ioc);
  connect_ws(first, port);
  connect_ws(second, port);

  const auto ping = [](websocket::stream<tcp::socket>& ws,
                       std::uint64_t client_ts_ms) {
    ws.write(asio::buffer(nlohmann::json{
        {"type", "ping"},
        {"client_ts_ms",
         client_ts_ms}}.dump()));
  };
  const auto next_pong = [](websocket::stream<tcp::socket>& ws) {
    for (;;) {
      auto event = read_ws_json(ws);
      if (event.at("type") == "pong" || event.at("type") == "error") {
        return event;
      }
    }
  };

  ping(first, 1798000000123U);
  const auto pong = next_pong(first);
  require_schema(pong, "ws_events.schema.json", "WsPongEvent");
  REQUIRE(pong.at("source") == "transport");
  REQUIRE(pong.at("payload").at("client_ts_ms") == 1798000000123U);

  // Had the first pong gone to everyone, it would be queued ahead of this one.
  ping(second, 0U);
  REQUIRE(next_pong(second).at("payload").at("client_ts_ms") == 0U);

  beast::error_code close_ec;
  first.close(websocket::close_code::normal, close_ec);
  second.close(websocket::close_code::normal, close_ec);
}

TEST_CASE("A ping flood from a client that does not read stays bounded",
          "[security][transport]") {
  FiveSystemFixture fx;
  fx.start_transport(make_tx_opts(
      {{"mode", "local"}, {"bind_host", "127.0.0.1"}, {"http_port", 0}}));
  const std::uint16_t port = fx.transport_sys->endpoint_info().bound_http_port;

  asio::io_context ioc;
  websocket::stream<tcp::socket> ws(ioc);
  ws.next_layer().open(tcp::v4());
  ws.next_layer().set_option(asio::socket_base::receive_buffer_size(4096));
  connect_ws(ws, port);

  const auto dropped = [&] {
    const auto snapshot = fx.transport_sys->status_snapshot();
    return snapshot.clients.empty() ? std::uint64_t{0}
                                    : snapshot.clients.front().frames_dropped;
  };
  // Ping without reading until the server has to drop answers. How soon that is
  // depends on the size of the kernel's socket buffers.
  std::uint64_t sent = 0;
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(30);
  while (dropped() == 0U && std::chrono::steady_clock::now() < deadline) {
    for (int i = 0; i < 1000; ++i) {
      ws.write(asio::buffer(R"({"type":"ping","client_ts_ms":)" +
                            std::to_string(sent++) + "}"));
    }
  }
  REQUIRE(dropped() > 0U);

  // The queue drops the oldest answers, so the last one always arrives.
  std::uint64_t pongs = 0;
  for (;;) {
    const auto event = read_ws_json(ws);
    REQUIRE(event.at("type") == "pong");
    ++pongs;
    if (event.at("payload").at("client_ts_ms") == sent - 1U) {
      break;
    }
  }
  REQUIRE(pongs < sent);

  beast::error_code close_ec;
  ws.close(websocket::close_code::normal, close_ec);
}

TEST_CASE("Unknown keys in ui.json reach the API and connected clients",
          "[security][transport]") {
  FiveSystemFixture fx;
  fx.start_transport(make_tx_opts(
      {{"mode", "local"}, {"bind_host", "127.0.0.1"}, {"http_port", 0}}));
  const std::uint16_t port = fx.transport_sys->endpoint_info().bound_http_port;

  asio::io_context ioc;
  websocket::stream<tcp::socket> ws(ioc);
  connect_ws(ws, port);

  const auto unknown_keys = [port] {
    ClientHttpRequest req;
    req.target = "/api/v1/ui-config";
    const auto res = send_plain_http(port, req);
    REQUIRE(res.status == 200U);
    const auto body = nlohmann::json::parse(res.body);
    require_schema(body, "api.schema.json", "UiConfigResponse");
    return body.at("unknown_keys");
  };
  REQUIRE(unknown_keys() == nlohmann::json::array());

  const std::filesystem::path ui_cfg_path = fx.tmp.root() / "config/ui.json";
  const auto original = nlohmann::json::parse(std::ifstream(ui_cfg_path));
  // Saves ui.json, then returns how many config.changed events arrived before
  // the capture.ready of a capture requested afterwards.
  const auto save = [&](const nlohmann::json& doc) {
    const auto staged = fx.tmp.root() / "ui.json.new";
    std::ofstream(staged) << doc.dump(2) << '\n';
    std::filesystem::rename(staged, ui_cfg_path);
    (void)fx.config_sys.poll_watched_files();
    ClientHttpRequest capture;
    capture.method = http::verb::post;
    capture.target = "/api/v1/capture";
    capture.body = R"({"persist":false,"num_samples":512})";
    REQUIRE(send_plain_http(port, capture).status == 200U);
    int changed = 0;
    for (;;) {
      const auto event = read_ws_json(ws);
      if (event.at("type") == "capture.ready") {
        return changed;
      }
      if (event.at("type") == "config.changed") {
        require_schema(event, "ws_events.schema.json", "WsConfigChangedEvent");
        REQUIRE(event.at("payload").at("target") == "ui");
        REQUIRE(event.at("payload").at("diffs") == nlohmann::json::array());
        ++changed;
      }
    }
  };

  auto edited = original;
  edited["not_a_ui_key"] = true;
  REQUIRE(save(edited) == 1);
  REQUIRE(unknown_keys() == nlohmann::json::array({"not_a_ui_key"}));
  REQUIRE(save(original) == 1);
  REQUIRE(unknown_keys() == nlohmann::json::array());

  beast::error_code close_ec;
  ws.close(websocket::close_code::normal, close_ec);
}

TEST_CASE(
    "Security 13: Non-blocking io_context under slow captures & stalled-client "
    "stop()",
    "[security][transport]") {
  // 13a. >4 concurrent delayed captures must NOT starve /api/v1/status or
  // /ws/stream events.
  {
    ws::Bus bus;
    auto ep_res = bus.create_endpoint(
        ws::EndpointConfig{.name = "slow.cap", .queue_capacity = 32});
    REQUIRE(ep_res.has_value());
    auto ep = std::move(*ep_res);

    std::promise<ws::systems::acquisition::CaptureResult> gate_prom;
    auto gate_fut = gate_prom.get_future().share();
    std::atomic<int> entered_captures{0};

    auto reg_status =
        bus.register_request_handler<ws::systems::hardware::GetHardwareStatus>(
            ep,
            [](const ws::systems::hardware::GetHardwareStatus&)
                -> ws::systems::hardware::HardwareStatusSnapshot {
              ws::systems::hardware::HardwareStatusSnapshot snap;
              snap.profile_id = "mock";
              snap.variant = "5444D MSO";
              return snap;
            });
    REQUIRE(reg_status.has_value());

    auto reg_cap =
        bus.register_request_handler<ws::systems::acquisition::RequestCapture>(
            ep,
            [&](const ws::systems::acquisition::RequestCapture&)
                -> ws::systems::acquisition::AcquisitionResult<
                    ws::systems::acquisition::CaptureSubmission> {
              entered_captures.fetch_add(1, std::memory_order_release);
              return ws::systems::acquisition::CaptureSubmission{
                  .future = gate_fut,
                  .deduplicated = false,
              };
            });
    REQUIRE(reg_cap.has_value());
    REQUIRE(ep->start_worker().has_value());

    ws::systems::transport::TransportSettings settings;
    settings.mode = ws::systems::transport::TransportMode::Local;
    settings.bind_host = "127.0.0.1";
    settings.http_port = 0;
    auto auth_res =
        ws::details::transport::AuthMiddleware::create(settings, "", 0);
    REQUIRE(auth_res.has_value());
    ws::details::transport::ApiDispatcherConfig disp_cfg;
    disp_cfg.node_id = "nonblock-node";
    // More captures than io_context threads, beyond the default limit.
    constexpr int kSlowCaptures = 6;
    disp_cfg.max_waiting_captures = kSlowCaptures;
    ws::details::transport::ApiDispatcher dispatcher(bus, *auth_res, disp_cfg);

    ws::details::transport::BeastServerConfig srv_cfg;
    srv_cfg.node_id = "nonblock-node";
    srv_cfg.bind_host = "127.0.0.1";
    srv_cfg.http_port = 0;
    ws::details::transport::BeastServer server(dispatcher, *auth_res, srv_cfg);
    REQUIRE(server.start().has_value());
    const std::uint16_t port = server.bound_port();
    auth_res->set_bound_http_port(port);

    // Connect a WS client before launching 6 slow captures (>4 io_context
    // threads).
    asio::io_context ws_ioc;
    websocket::stream<tcp::socket> ws(ws_ioc);
    ws.next_layer().connect(
        tcp::endpoint(asio::ip::address_v4::loopback(), port));
    ws.handshake("127.0.0.1:" + std::to_string(port), "/ws/stream");
    beast::flat_buffer ws_buf;
    ws.read(ws_buf);
    ws_buf.consume(ws_buf.size());

    std::vector<std::thread> slow_clients;
    std::atomic<int> completed_captures{0};
    slow_clients.reserve(kSlowCaptures);
    for (int i = 0; i < kSlowCaptures; ++i) {
      slow_clients.emplace_back([port, &completed_captures]() {
        ClientHttpRequest req;
        req.method = http::verb::post;
        req.target = "/api/v1/capture";
        req.body = R"({"timeout_ms":5000})";
        const auto r = send_plain_http(port, req);
        if (r.status == 499U) {
          completed_captures.fetch_add(1, std::memory_order_release);
        }
      });
    }

    const auto wait_deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (entered_captures.load(std::memory_order_acquire) < kSlowCaptures &&
           std::chrono::steady_clock::now() < wait_deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    REQUIRE(entered_captures.load(std::memory_order_acquire) == kSlowCaptures);

    // While all 6 captures are blocked in dispatch workers, fast /api/v1/status
    // AND /ws/stream broadcasts must complete promptly.
    const auto t_fast = std::chrono::steady_clock::now();
    const auto status_res = send_plain_http(port, ClientHttpRequest{});
    REQUIRE(status_res.status == 200U);
    server.broadcast_text_event(std::make_shared<const std::string>(
        R"({"type":"ping.probe","ok":true})"));
    ws.read(ws_buf);
    REQUIRE(nlohmann::json::parse(beast::buffers_to_string(ws_buf.data()))
                .at("ok") == true);
    ws_buf.consume(ws_buf.size());
    const auto fast_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - t_fast)
                             .count();
    REQUIRE(fast_ms < 1000);

    // Release all 6 slow captures cleanly.
    gate_prom.set_value(std::unexpected(ws::systems::acquisition::CaptureError{
        .error = ws::make_error(
            ws::systems::acquisition::AcquisitionErrorCode::QueueFull,
            "Released test capture", "hardware"),
        .upstream_domain = "hardware",
        .upstream_code = "CaptureAborted",
    }));
    for (auto& t : slow_clients) {
      t.join();
    }
    REQUIRE(completed_captures.load(std::memory_order_acquire) ==
            kSlowCaptures);

    beast::error_code close_ec;
    ws.close(websocket::close_code::normal, close_ec);
    server.stop();
    reg_cap->unsubscribe();
    reg_status->unsubscribe();
    discard_result(ep->stop_and_drain());
  }

  // 13b. Stalled clients that stop reading mid-/raw download must NOT hang
  // BeastServer::stop() or UdsServer::stop() (< 2 s) and must release raw
  // streams via RAII.
  {
    TempTestDir tmp("scope_lab_stall_");
    ws::Bus bus;
    auto ep_res = bus.create_endpoint(
        ws::EndpointConfig{.name = "raw.stall", .queue_capacity = 16});
    REQUIRE(ep_res.has_value());
    auto ep = std::move(*ep_res);

    std::atomic<int> open_streams{0};
    std::atomic<int> chunks_read{0};
    constexpr std::uint64_t kLargeRawBytes = 32ULL * 1024ULL * 1024ULL;

    auto reg_raw = bus.register_request_handler<
        ws::systems::acquisition::OpenCaptureRawStream>(
        ep,
        [&](const ws::systems::acquisition::OpenCaptureRawStream& req)
            -> ws::systems::acquisition::AcquisitionResult<
                ws::systems::acquisition::RawCaptureStreamInfo> {
          open_streams.fetch_add(1, std::memory_order_release);
          auto guard = std::shared_ptr<void>(nullptr, [&open_streams](void*) {
            open_streams.fetch_sub(1, std::memory_order_release);
          });
          ws::systems::acquisition::RawCaptureStreamInfo info;
          info.capture_id = req.capture_id;
          info.part = req.part;
          info.content_type = "application/octet-stream";
          info.total_bytes = kLargeRawBytes;
          info.read_chunk = [guard = std::move(guard), &chunks_read](
                                std::uint64_t offset, std::size_t max_bytes)
              -> ws::systems::acquisition::AcquisitionResult<
                  ws::systems::acquisition::RawCaptureChunk> {
            chunks_read.fetch_add(1, std::memory_order_release);
            const std::uint64_t rem =
                (offset < kLargeRawBytes) ? (kLargeRawBytes - offset) : 0ULL;
            const auto sz = static_cast<std::size_t>(
                rem < max_bytes ? rem : static_cast<std::uint64_t>(max_bytes));
            return ws::systems::acquisition::RawCaptureChunk{
                .offset_bytes = offset,
                .data = std::vector<std::uint8_t>(sz, 0x5AU),
                .eof = (offset + sz >= kLargeRawBytes),
            };
          };
          return info;
        });
    REQUIRE(reg_raw.has_value());
    REQUIRE(ep->start_worker().has_value());

    ws::systems::transport::TransportSettings settings;
    settings.mode = ws::systems::transport::TransportMode::Local;
    settings.bind_host = "127.0.0.1";
    settings.http_port = 0;
    auto auth_res =
        ws::details::transport::AuthMiddleware::create(settings, "", 0);
    REQUIRE(auth_res.has_value());
    ws::details::transport::ApiDispatcherConfig disp_cfg;
    disp_cfg.node_id = "stall-node";
    ws::details::transport::ApiDispatcher dispatcher(bus, *auth_res, disp_cfg);

    // TCP stalled reader -> BeastServer::stop() completes in < 2 s
    {
      ws::details::transport::BeastServerConfig srv_cfg;
      srv_cfg.node_id = "stall-node";
      srv_cfg.bind_host = "127.0.0.1";
      srv_cfg.http_port = 0;
      ws::details::transport::BeastServer server(dispatcher, *auth_res,
                                                 srv_cfg);
      REQUIRE(server.start().has_value());
      const std::uint16_t port = server.bound_port();
      auth_res->set_bound_http_port(port);

      asio::io_context ioc;
      tcp::socket stalled(ioc);
      stalled.connect(tcp::endpoint(asio::ip::address_v4::loopback(), port));
      boost::system::error_code opt_ec;
      opt_ec = stalled.set_option(asio::socket_base::receive_buffer_size(4096),
                                  opt_ec);
      const std::string req =
          "GET /api/v1/captures/cap-big/raw?part=bin HTTP/1.1\r\n"
          "Host: 127.0.0.1:" +
          std::to_string(port) + "\r\n\r\n";
      asio::write(stalled, asio::buffer(req));

      const auto deadline =
          std::chrono::steady_clock::now() + std::chrono::seconds(2);
      while (chunks_read.load(std::memory_order_acquire) < 2 &&
             std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
      REQUIRE(chunks_read.load(std::memory_order_acquire) >= 1);

      const auto t0 = std::chrono::steady_clock::now();
      server.stop();
      const auto stop_ms =
          std::chrono::duration_cast<std::chrono::milliseconds>(
              std::chrono::steady_clock::now() - t0)
              .count();
      REQUIRE(stop_ms < 2000);
      REQUIRE(open_streams.load(std::memory_order_acquire) == 0);
    }

    // UDS stalled reader -> UdsServer::stop() completes in < 2 s
    chunks_read.store(0, std::memory_order_release);
    {
      ws::details::transport::UdsServerConfig uds_cfg;
      uds_cfg.preferred_uds_path = tmp.uds_sock();
      uds_cfg.uds_mode = "0660";
      ws::details::transport::UdsServer uds(dispatcher, uds_cfg);
      REQUIRE(uds.start().has_value());

      asio::io_context ioc;
      local_stream::socket stalled(ioc);
      stalled.connect(local_stream::endpoint(uds.resolved_path().string()));
      boost::system::error_code opt_ec;
      opt_ec = stalled.set_option(asio::socket_base::receive_buffer_size(4096),
                                  opt_ec);
      const std::string req =
          "GET /api/v1/captures/cap-big/raw?part=bin HTTP/1.1\r\n"
          "Host: localhost\r\n\r\n";
      asio::write(stalled, asio::buffer(req));

      const auto deadline =
          std::chrono::steady_clock::now() + std::chrono::seconds(2);
      while (chunks_read.load(std::memory_order_acquire) < 2 &&
             std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
      REQUIRE(chunks_read.load(std::memory_order_acquire) >= 1);

      const auto t0 = std::chrono::steady_clock::now();
      uds.stop();
      const auto stop_ms =
          std::chrono::duration_cast<std::chrono::milliseconds>(
              std::chrono::steady_clock::now() - t0)
              .count();
      REQUIRE(stop_ms < 2000);
      REQUIRE(open_streams.load(std::memory_order_acquire) == 0);
    }

    reg_raw->unsubscribe();
    discard_result(ep->stop_and_drain());
  }
}

TEST_CASE("Security 14: Concurrent WS upgrade + BeastServer::stop() stress",
          "[security][transport]") {
  ws::Bus bus;
  ws::systems::transport::TransportSettings settings;
  settings.mode = ws::systems::transport::TransportMode::Local;
  settings.bind_host = "127.0.0.1";
  settings.http_port = 0;
  auto auth_res =
      ws::details::transport::AuthMiddleware::create(settings, "", 0);
  REQUIRE(auth_res.has_value());
  ws::details::transport::ApiDispatcherConfig disp_cfg;
  disp_cfg.node_id = "ws-race-node";
  ws::details::transport::ApiDispatcher dispatcher(bus, *auth_res, disp_cfg);

  for (int round = 0; round < 8; ++round) {
    ws::details::transport::BeastServerConfig srv_cfg;
    srv_cfg.node_id = "ws-race-node";
    srv_cfg.bind_host = "127.0.0.1";
    srv_cfg.http_port = 0;
    ws::details::transport::BeastServer server(dispatcher, *auth_res, srv_cfg);
    REQUIRE(server.start().has_value());
    const std::uint16_t port = server.bound_port();
    auth_res->set_bound_http_port(port);

    std::atomic<bool> go{false};
    std::atomic<int> attempted{0};
    constexpr int kClients = 8;
    std::vector<std::thread> threads;
    threads.reserve(kClients);
    for (int i = 0; i < kClients; ++i) {
      threads.emplace_back([port, &go, &attempted]() {
        while (!go.load(std::memory_order_acquire)) {
          std::this_thread::yield();
        }
        attempted.fetch_add(1, std::memory_order_release);
        // Any step may fail: BeastServer::stop() closes sockets mid-upgrade.
        beast::error_code ec;
        asio::io_context ioc;
        websocket::stream<tcp::socket> ws(ioc);
        if (!ws.next_layer().connect(
                tcp::endpoint(asio::ip::address_v4::loopback(), port), ec)) {
          ws.handshake("127.0.0.1:" + std::to_string(port), "/ws/stream", ec);
        }
        if (!ec) {
          beast::flat_buffer buf;
          ws.read(buf, ec);
          ws.close(websocket::close_code::normal, ec);
        }
      });
    }

    go.store(true, std::memory_order_release);
    const auto wait_start = std::chrono::steady_clock::now();
    while (attempted.load(std::memory_order_acquire) < kClients / 2 &&
           std::chrono::steady_clock::now() - wait_start <
               std::chrono::milliseconds(200)) {
      std::this_thread::yield();
    }
    if (round % 3 != 0) {
      std::this_thread::sleep_for(std::chrono::milliseconds(round % 4));
    }

    const auto t0 = std::chrono::steady_clock::now();
    server.stop();
    const auto stop_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - t0)
                             .count();
    REQUIRE(stop_ms < 2000);

    for (auto& t : threads) {
      t.join();
    }
  }
}
