#include "details/platform/platform.h"

#include <user_types.h>

#ifndef SCOPE_LAB_SYSTEM_SYSTEMS_TRANSPORT_TRANSPORT_TYPES_H_
#error "Generated user_types.h must expose transport_types.h verbatim."
#endif

#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <systems/transport/transport_system.h>
#include <systems/transport/transport_types.h>
#include <unistd.h>

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cerrno>
#include <chrono>
#include <concepts>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "details/common/string_helpers.h"

namespace {

namespace plat = ws::details::platform;
namespace tx = ws::systems::transport;

// Disposable temporary directory with RAII cleanup that restores writable
// permissions on nested directories before recursive removal.
class ScopedTempDir {
 public:
  ScopedTempDir() {
    std::string tmpl =
        (std::filesystem::temp_directory_path() / "scope-lab-plat-XXXXXX")
            .string();
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    char* created = ::mkdtemp(buf.data());
    REQUIRE(created != nullptr);
    path_ = std::filesystem::path(created);
  }

  ~ScopedTempDir() {
    for (const auto& dir : std::ranges::reverse_view(chmod_restore_)) {
      (void)::chmod(dir.c_str(), 0700U);
    }
    std::error_code ec;
    std::filesystem::remove_all(path_, ec);
  }

  ScopedTempDir(const ScopedTempDir&) = delete;
  ScopedTempDir& operator=(const ScopedTempDir&) = delete;

  [[nodiscard]] const std::filesystem::path& path() const noexcept {
    return path_;
  }

  void track_chmod_restore(const std::filesystem::path& dir) {
    chmod_restore_.push_back(dir);
  }

 private:
  std::filesystem::path path_;
  std::vector<std::filesystem::path> chmod_restore_;
};

class ScopedFd {
 public:
  explicit ScopedFd(int fd) noexcept : fd_(fd) {}
  ~ScopedFd() {
    if (fd_ >= 0) {
      (void)::close(fd_);
    }
  }

  ScopedFd(const ScopedFd&) = delete;
  ScopedFd& operator=(const ScopedFd&) = delete;

  [[nodiscard]] int get() const noexcept { return fd_; }

 private:
  int fd_ = -1;
};

}  // namespace

TEST_CASE("SignalWakeup supports notify, wait_for timeout, reset, and poll",
          "[platform][signal_wakeup]") {
  auto created = plat::SignalWakeup::create();
  REQUIRE(created.has_value());
  plat::SignalWakeup wakeup = std::move(*created);

  REQUIRE(wakeup.native_fd() >= 0);
  REQUIRE_FALSE(wakeup.is_notified());
  REQUIRE(wakeup.triggered_signal() == 0);

  // Timeout when nothing has notified yet.
  const auto timed_out = wakeup.wait_for(std::chrono::milliseconds{10});
  REQUIRE(timed_out.has_value());
  REQUIRE_FALSE(*timed_out);
  REQUIRE_FALSE(wakeup.is_notified());

  // Notify makes native_fd readable and wait_for returns true.
  REQUIRE(wakeup.notify().has_value());
  REQUIRE(wakeup.is_notified());

  struct pollfd pfd{};
  pfd.fd = wakeup.native_fd();
  pfd.events = POLLIN;
  REQUIRE(::poll(&pfd, 1, 0) == 1);
  REQUIRE((pfd.revents & POLLIN) != 0);

  const auto woke = wakeup.wait_for(std::chrono::milliseconds{100});
  REQUIRE(woke.has_value());
  REQUIRE(*woke);
  REQUIRE(wakeup.is_notified());
  REQUIRE(wakeup.triggered_signal() == 0);

  // eventfd was drained by wait_for; a second wait_for times out.
  const auto second_wait = wakeup.wait_for(std::chrono::milliseconds{5});
  REQUIRE(second_wait.has_value());
  REQUIRE_FALSE(*second_wait);

  // reset() clears notified flag and drains any pending unread notify.
  REQUIRE(wakeup.notify().has_value());
  wakeup.reset();
  REQUIRE_FALSE(wakeup.is_notified());
  REQUIRE(wakeup.triggered_signal() == 0);
  const auto after_reset = wakeup.wait_for(std::chrono::milliseconds{5});
  REQUIRE(after_reset.has_value());
  REQUIRE_FALSE(*after_reset);

  // Move construction and move assignment preserve active descriptor cleanly.
  const int original_fd = wakeup.native_fd();
  plat::SignalWakeup moved = std::move(wakeup);
  REQUIRE(moved.native_fd() == original_fd);
  REQUIRE(moved.notify().has_value());
  const auto moved_wait = moved.wait_for(std::chrono::milliseconds{50});
  REQUIRE(moved_wait.has_value());
  REQUIRE(*moved_wait);

  auto replacement_res = plat::SignalWakeup::create();
  REQUIRE(replacement_res.has_value());
  moved = std::move(*replacement_res);
  REQUIRE(moved.native_fd() >= 0);
  REQUIRE(moved.notify().has_value());
  const auto repl_wait = moved.wait_for(std::chrono::milliseconds{50});
  REQUIRE(repl_wait.has_value());
  REQUIRE(*repl_wait);
}

TEST_CASE("SignalWakeup wakes cleanly across threads under TSan",
          "[platform][signal_wakeup]") {
  auto created = plat::SignalWakeup::create();
  REQUIRE(created.has_value());
  plat::SignalWakeup wakeup = std::move(*created);

  std::jthread notifier([&wakeup]() {
    std::this_thread::sleep_for(std::chrono::milliseconds{15});
    const auto res = wakeup.notify();
    (void)res;
  });

  const auto wait_res = wakeup.wait();
  REQUIRE(wait_res.has_value());
  REQUIRE(wakeup.is_notified());
  REQUIRE(wakeup.triggered_signal() == 0);
}

TEST_CASE("SignalWakeup delivers SIGTERM safely and enforces single-owner slot",
          "[platform][signal_wakeup]") {
  auto first_res = plat::SignalWakeup::create();
  auto second_res = plat::SignalWakeup::create();
  REQUIRE(first_res.has_value());
  REQUIRE(second_res.has_value());

  plat::SignalWakeup first = std::move(*first_res);
  plat::SignalWakeup second = std::move(*second_res);

  REQUIRE(first.install_signal_handlers().has_value());
  // Re-installing on the same owner is idempotent.
  REQUIRE(first.install_signal_handlers().has_value());

  // A second instance must be rejected cleanly with EBUSY.
  const auto dup = second.install_signal_handlers();
  REQUIRE_FALSE(dup.has_value());
  REQUIRE(dup.error().err_no == EBUSY);

  // Deliver a real SIGTERM to this process and verify eventfd wakeup.
  REQUIRE(::kill(::getpid(), SIGTERM) == 0);
  const auto woke = first.wait_for(std::chrono::milliseconds{1000});
  REQUIRE(woke.has_value());
  REQUIRE(*woke);
  REQUIRE(first.is_notified());
  REQUIRE(first.triggered_signal() == SIGTERM);

  // Reset clears both notified flag and recorded signal.
  first.reset();
  REQUIRE_FALSE(first.is_notified());
  REQUIRE(first.triggered_signal() == 0);

  // Moving an active owner transfers ownership without losing the slot.
  plat::SignalWakeup moved_owner = std::move(first);
  const auto still_busy = second.install_signal_handlers();
  REQUIRE_FALSE(still_busy.has_value());
  REQUIRE(still_busy.error().err_no == EBUSY);

  // Uninstall releases the global slot so another instance can claim it.
  moved_owner.uninstall_signal_handlers();
  REQUIRE(second.install_signal_handlers().has_value());
  second.uninstall_signal_handlers();
}

TEST_CASE("resolve_default_uds_path follows preferred -> XDG -> tmp fallback",
          "[platform][uds]") {
  ScopedTempDir tmp;

  // (a) Writable preferred path is selected directly (creating missing parent).
  {
    const auto preferred = tmp.path() / "preferred_dir" / "scoped.sock";
    const plat::UdsPathResolutionEnv env{
        .xdg_runtime_dir = tmp.path() / "xdg",
        .tmp_root = tmp.path() / "tmp_root",
        .uid = 12345U,
    };
    const auto resolved = plat::resolve_default_uds_path(preferred, env);
    REQUIRE(resolved.has_value());
    REQUIRE(*resolved == preferred);
    REQUIRE(std::filesystem::is_directory(preferred.parent_path()));
  }

  // (b) Unwritable preferred path falls back to
  // XDG_RUNTIME_DIR/scoped/scoped.sock.
  {
    const auto readonly_root = tmp.path() / "readonly_pref";
    REQUIRE(std::filesystem::create_directory(readonly_root));
    REQUIRE(::chmod(readonly_root.c_str(), 0555U) == 0);
    tmp.track_chmod_restore(readonly_root);

    const auto xdg_root = tmp.path() / "xdg_ok";
    REQUIRE(std::filesystem::create_directory(xdg_root));

    const auto tmp_root = tmp.path() / "tmp_ok";
    REQUIRE(std::filesystem::create_directory(tmp_root));

    const auto preferred = readonly_root / "scoped" / "scoped.sock";
    const plat::UdsPathResolutionEnv env{
        .xdg_runtime_dir = xdg_root,
        .tmp_root = tmp_root,
        .uid = 4242U,
    };
    const auto resolved = plat::resolve_default_uds_path(preferred, env);
    REQUIRE(resolved.has_value());
    REQUIRE(*resolved == xdg_root / "scoped" / "scoped.sock");
    REQUIRE(std::filesystem::is_directory(xdg_root / "scoped"));
  }

  // (c) Unwritable preferred and empty/unwritable XDG fall back to
  //     <tmp_root>/scoped-<uid>/scoped.sock with mode 0700.
  {
    const auto file_blocker = tmp.path() / "not_a_dir";
    {
      std::ofstream out(file_blocker);
      out << "blocker";
    }

    const auto readonly_xdg = tmp.path() / "readonly_xdg";
    REQUIRE(std::filesystem::create_directory(readonly_xdg));
    REQUIRE(::chmod(readonly_xdg.c_str(), 0555U) == 0);
    tmp.track_chmod_restore(readonly_xdg);

    const auto tmp_root = tmp.path() / "tmp_fallback";
    REQUIRE(std::filesystem::create_directory(tmp_root));

    const plat::UdsPathResolutionEnv env{
        .xdg_runtime_dir = readonly_xdg,
        .tmp_root = tmp_root,
        .uid = 7777U,
    };
    const auto resolved =
        plat::resolve_default_uds_path(file_blocker / "scoped.sock", env);
    REQUIRE(resolved.has_value());
    const auto expected_dir = tmp_root / "scoped-7777";
    REQUIRE(*resolved == expected_dir / "scoped.sock");

    struct stat st{};
    REQUIRE(::lstat(expected_dir.c_str(), &st) == 0);
    REQUIRE(S_ISDIR(st.st_mode));
    REQUIRE((st.st_mode & 07777U) == 0700U);
  }

  // (d) Relative XDG_RUNTIME_DIR is ignored and falls back to tmp_root.
  {
    const auto file_blocker = tmp.path() / "not_a_dir_rel";
    {
      std::ofstream out(file_blocker);
      out << "blocker";
    }
    const auto tmp_root = tmp.path() / "tmp_rel_fallback";
    REQUIRE(std::filesystem::create_directory(tmp_root));

    const plat::UdsPathResolutionEnv env{
        .xdg_runtime_dir = std::filesystem::path("relative/xdg"),
        .tmp_root = tmp_root,
        .uid = 8888U,
    };
    const auto resolved =
        plat::resolve_default_uds_path(file_blocker / "scoped.sock", env);
    REQUIRE(resolved.has_value());
    REQUIRE(*resolved == tmp_root / "scoped-8888" / "scoped.sock");
  }
}

TEST_CASE("parse_octal_mode and apply_uds_permissions_0660 enforce safety",
          "[platform][uds]") {
  // Valid octal modes.
  REQUIRE(plat::parse_octal_mode("0660").value() == 0660U);
  REQUIRE(plat::parse_octal_mode("660").value() == 0660U);
  REQUIRE(plat::parse_octal_mode("0750").value() == 0750U);
  REQUIRE(plat::parse_octal_mode("07777").value() == 07777U);
  REQUIRE(plat::parse_octal_mode("0").value() == 0U);

  // Invalid octal modes.
  REQUIRE_FALSE(plat::parse_octal_mode("").has_value());
  REQUIRE_FALSE(plat::parse_octal_mode("0880").has_value());
  REQUIRE_FALSE(plat::parse_octal_mode("0669").has_value());
  REQUIRE_FALSE(plat::parse_octal_mode("010000").has_value());
  REQUIRE_FALSE(plat::parse_octal_mode("-0660").has_value());
  REQUIRE_FALSE(plat::parse_octal_mode("0660 ").has_value());
  REQUIRE_FALSE(plat::parse_octal_mode("rwx").has_value());

  ScopedTempDir tmp;

  // Real bound AF_UNIX socket receives exact 0660 permissions.
  const auto sock_path = tmp.path() / "test.sock";
  const ScopedFd sock_fd(::socket(AF_UNIX, SOCK_STREAM, 0));
  REQUIRE(sock_fd.get() >= 0);

  struct sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  const std::string sock_str = sock_path.string();
  REQUIRE(sock_str.size() < sizeof(addr.sun_path));
  std::memcpy(addr.sun_path, sock_str.c_str(), sock_str.size() + 1U);
  REQUIRE(::bind(sock_fd.get(), reinterpret_cast<const struct sockaddr*>(&addr),
                 sizeof(addr)) == 0);

  REQUIRE(plat::apply_uds_permissions_0660(sock_path).has_value());

  struct stat st{};
  REQUIRE(::lstat(sock_path.c_str(), &st) == 0);
  REQUIRE(S_ISSOCK(st.st_mode));
  REQUIRE((st.st_mode & 07777U) == 0660U);

  // Symlink is refused with ELOOP and target permissions stay untouched.
  const auto target_file = tmp.path() / "target.txt";
  {
    std::ofstream out(target_file);
    out << "secret";
  }
  REQUIRE(::chmod(target_file.c_str(), 0600U) == 0);
  const auto link_path = tmp.path() / "link.sock";
  std::filesystem::create_symlink(target_file, link_path);

  const auto link_res = plat::apply_uds_permissions_0660(link_path);
  REQUIRE_FALSE(link_res.has_value());
  REQUIRE(link_res.error().err_no == ELOOP);

  struct stat target_st{};
  REQUIRE(::lstat(target_file.c_str(), &target_st) == 0);
  REQUIRE((target_st.st_mode & 07777U) == 0600U);

  // Missing path returns ENOENT.
  const auto missing_res =
      plat::apply_uds_permissions_0660(tmp.path() / "does_not_exist.sock");
  REQUIRE_FALSE(missing_res.has_value());
  REQUIRE(missing_res.error().err_no == ENOENT);
}

TEST_CASE("default_node_id returns a non-empty trimmed host identifier",
          "[platform]") {
  const std::string node_id = plat::default_node_id();
  REQUIRE_FALSE(node_id.empty());
  REQUIRE(ws::details::common::trim_ascii(node_id) == node_id);
}

TEST_CASE("transport_types.h and transport_system.h match wire & config specs",
          "[transport][types]") {
  // Compile-time contract checks for TransportSystem & user_types.h exposure.
  static_assert(std::derived_from<tx::TransportSystem, ws::systems::ISystem>);
  static_assert(std::same_as<tx::GetTransportStatus::Response,
                             tx::TransportStatusSnapshot>);

  // All 11 TransportErrorCode values, severities, and HTTP statuses.
  struct ExpectedErr {
    tx::TransportErrorCode code;
    std::string_view wire_name;
    tx::ApiErrorSeverity severity;
    std::uint16_t http_status;
  };
  constexpr std::array<ExpectedErr, 11> kExpectedErrors{{
      {.code = tx::TransportErrorCode::PortmapCollision,
       .wire_name = "PortmapCollision",
       .severity = tx::ApiErrorSeverity::Fatal,
       .http_status = 0},
      {.code = tx::TransportErrorCode::InvalidTransportConfig,
       .wire_name = "InvalidTransportConfig",
       .severity = tx::ApiErrorSeverity::Fatal,
       .http_status = 0},
      {.code = tx::TransportErrorCode::UnsupportedTransportMode,
       .wire_name = "UnsupportedTransportMode",
       .severity = tx::ApiErrorSeverity::Fatal,
       .http_status = 0},
      {.code = tx::TransportErrorCode::BindFailed,
       .wire_name = "BindFailed",
       .severity = tx::ApiErrorSeverity::Fatal,
       .http_status = 0},
      {.code = tx::TransportErrorCode::Unauthorized,
       .wire_name = "Unauthorized",
       .severity = tx::ApiErrorSeverity::Recoverable,
       .http_status = 401},
      {.code = tx::TransportErrorCode::InvalidWsTicket,
       .wire_name = "InvalidWsTicket",
       .severity = tx::ApiErrorSeverity::Recoverable,
       .http_status = 401},
      {.code = tx::TransportErrorCode::ForbiddenCidr,
       .wire_name = "ForbiddenCidr",
       .severity = tx::ApiErrorSeverity::Recoverable,
       .http_status = 403},
      {.code = tx::TransportErrorCode::ForbiddenOrigin,
       .wire_name = "ForbiddenOrigin",
       .severity = tx::ApiErrorSeverity::Recoverable,
       .http_status = 403},
      {.code = tx::TransportErrorCode::BadRequest,
       .wire_name = "BadRequest",
       .severity = tx::ApiErrorSeverity::Recoverable,
       .http_status = 400},
      {.code = tx::TransportErrorCode::RequestTimeout,
       .wire_name = "RequestTimeout",
       .severity = tx::ApiErrorSeverity::Recoverable,
       .http_status = 504},
      {.code = tx::TransportErrorCode::NotFound,
       .wire_name = "NotFound",
       .severity = tx::ApiErrorSeverity::Recoverable,
       .http_status = 404},
  }};

  for (const auto& entry : kExpectedErrors) {
    REQUIRE(tx::to_string(entry.code) == entry.wire_name);
    REQUIRE(tx::transport_error_severity(entry.code) == entry.severity);
    REQUIRE(tx::transport_error_http_status(entry.code) == entry.http_status);
  }

  REQUIRE(tx::to_string(tx::ApiErrorSeverity::Recoverable) == "recoverable");
  REQUIRE(tx::to_string(tx::ApiErrorSeverity::Degraded) == "degraded");
  REQUIRE(tx::to_string(tx::ApiErrorSeverity::Fatal) == "fatal");

  const auto err =
      ws::make_error(tx::TransportErrorCode::ForbiddenOrigin,
                     "disallowed Origin header", std::string("transport"));
  REQUIRE(tx::format_transport_error(err) ==
          "ForbiddenOrigin: disallowed Origin header [transport]");

  // TransportMode round-trip.
  REQUIRE(tx::to_string(tx::TransportMode::Local) == "local");
  REQUIRE(tx::to_string(tx::TransportMode::Lan) == "lan");
  REQUIRE(tx::to_string(tx::TransportMode::RelayClient) == "relay_client");
  REQUIRE(tx::parse_transport_mode("local") == tx::TransportMode::Local);
  REQUIRE(tx::parse_transport_mode("lan") == tx::TransportMode::Lan);
  REQUIRE(tx::parse_transport_mode("relay_client") ==
          tx::TransportMode::RelayClient);
  REQUIRE_FALSE(tx::parse_transport_mode("wan").has_value());

  // Verify TransportSettings defaults match all 18 values in
  // config/systems/transport.json verbatim.
  std::ifstream cfg_file("config/systems/transport.json");
  REQUIRE(cfg_file.is_open());
  const auto cfg_json = nlohmann::json::parse(cfg_file);
  const auto& vals = cfg_json.at("values");
  REQUIRE(vals.size() == 18U);

  const tx::TransportSettings defaults{};
  REQUIRE(defaults.node_id == vals.at("node_id").get<std::string>());
  REQUIRE(tx::to_string(defaults.mode) == vals.at("mode").get<std::string>());
  REQUIRE(defaults.bind_host == vals.at("bind_host").get<std::string>());
  REQUIRE(defaults.http_port == vals.at("http_port").get<std::uint16_t>());
  REQUIRE(defaults.uds_path == vals.at("uds_path").get<std::string>());
  REQUIRE(defaults.uds_mode == vals.at("uds_mode").get<std::string>());
  REQUIRE(defaults.tls_enabled == vals.at("tls_enabled").get<bool>());
  REQUIRE(defaults.tls_cert_path ==
          vals.at("tls_cert_path").get<std::string>());
  REQUIRE(defaults.tls_key_path == vals.at("tls_key_path").get<std::string>());
  REQUIRE(defaults.behind_tls_proxy == vals.at("behind_tls_proxy").get<bool>());
  REQUIRE(defaults.auth_token_env ==
          vals.at("auth_token_env").get<std::string>());
  REQUIRE(defaults.ws_ticket_ttl_s ==
          vals.at("ws_ticket_ttl_s").get<std::uint32_t>());
  REQUIRE(defaults.allowed_cidrs ==
          vals.at("allowed_cidrs").get<std::vector<std::string>>());
  REQUIRE(defaults.allowed_origins ==
          vals.at("allowed_origins").get<std::vector<std::string>>());
  REQUIRE(defaults.ws_heartbeat_interval_s ==
          vals.at("ws_heartbeat_interval_s").get<std::uint32_t>());
  REQUIRE(defaults.ws_heartbeat_timeout_s ==
          vals.at("ws_heartbeat_timeout_s").get<std::uint32_t>());
  REQUIRE(defaults.ui_dist_dir == vals.at("ui_dist_dir").get<std::string>());
  REQUIRE(defaults.max_request_body_bytes ==
          vals.at("max_request_body_bytes").get<std::uint64_t>());

  // DTO and bus message value semantics.
  const tx::TransportEndpointInfo ep{
      .node_id = "lab-bench-1",
      .mode = tx::TransportMode::Local,
      .bind_host = "127.0.0.1",
      .bound_http_port = 20700,
      .tcp_listening = true,
      .uds_listening = true,
      .resolved_uds_path = "/tmp/scoped-1000/scoped.sock",
  };
  const tx::TransportStarted started{.endpoint = ep, .timestamp_ns = 123456};
  REQUIRE(started.endpoint == ep);
  REQUIRE(started.timestamp_ns == 123456);

  const tx::TransportClientConnected conn{
      .ws_client_id = "ws-1",
      .remote_address = "127.0.0.1",
      .timestamp_ns = 200,
  };
  const tx::TransportClientDisconnected disc{
      .ws_client_id = "ws-1",
      .reason = "heartbeat_timeout",
      .timestamp_ns = 300,
  };
  REQUIRE(conn.ws_client_id == disc.ws_client_id);

  const tx::TransportSystemOptions opts{};
  REQUIRE_FALSE(opts.auth_token_override.has_value());
  REQUIRE(opts.portmap_script_path == "scripts/portmap.sh");
  REQUIRE(opts.enable_portmap);
  REQUIRE(opts.enable_tcp);
  REQUIRE(opts.enable_uds);
}
