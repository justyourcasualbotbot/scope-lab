#include "details/systems/transport/transport_config_schema.h"

#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "details/common/json_helpers.h"
#include "details/common/string_helpers.h"

namespace ws::details::transport {

namespace {

using ws::details::common::trim_ascii;
using ws::systems::transport::parse_transport_mode;
using ws::systems::transport::TransportSettings;

constexpr std::string_view kSystemName = "transport";
constexpr std::int64_t kMinHttpPort = 0;
constexpr std::int64_t kMaxHttpPort = 65535;
constexpr std::int64_t kMinWsTicketTtlS = 5;
constexpr std::int64_t kMaxWsTicketTtlS = 300;
constexpr std::int64_t kMinHeartbeatIntervalS = 1;
constexpr std::int64_t kMaxHeartbeatIntervalS = 300;
constexpr std::int64_t kMinHeartbeatTimeoutS = 2;
constexpr std::int64_t kMaxHeartbeatTimeoutS = 600;
constexpr std::int64_t kMinMaxRequestBodyBytes = 1024;
constexpr std::int64_t kMaxMaxRequestBodyBytes = 67108864;

[[nodiscard]] std::optional<std::string> validate_int_range(
    const nlohmann::json& val, std::string_view field, std::int64_t lo,
    std::int64_t hi) {
  const auto n = val.get<std::int64_t>();
  if (n >= lo && n <= hi) {
    return std::nullopt;
  }
  return std::string(field) + " must be in range [" + std::to_string(lo) +
         ", " + std::to_string(hi) + "]";
}

[[nodiscard]] std::optional<std::string> validate_string_array(
    const nlohmann::json& val) {
  if (!val.is_array()) {
    return std::string("Field must be an array of strings");
  }
  for (const auto& item : val) {
    if (!item.is_string() ||
        trim_ascii(item.get_ref<const std::string&>()).empty()) {
      return std::string("Array items must be non-empty strings");
    }
  }
  return std::nullopt;
}

[[nodiscard]] std::vector<std::string> read_string_vector(
    const ws::Config& cfg, std::string_view key,
    std::vector<std::string> fallback) {
  if (const auto arr = cfg.get_array(key); arr.has_value()) {
    std::vector<std::string> out;
    out.reserve(arr->size());
    for (const auto& item : *arr) {
      if (item.is_string()) {
        out.push_back(item.get<std::string>());
      }
    }
    return out;
  }
  return fallback;
}

}  // namespace

ws::ConfigSchema make_transport_config_schema() {
  ws::ConfigSchema schema;
  schema.add_field(ws::FieldSpec{
      .key = "node_id",
      .type = ws::ValueType::String,
      .default_value = "",
      .user_whitelisted = true,
      .requires_restart = true,
  });
  schema.add_field(ws::FieldSpec{
      .key = "mode",
      .type = ws::ValueType::String,
      .default_value = "local",
      .user_whitelisted = true,
      .requires_restart = true,
      .validator = [](const nlohmann::json& v) -> std::optional<std::string> {
        if (parse_transport_mode(v.get_ref<const std::string&>()).has_value()) {
          return std::nullopt;
        }
        return "mode must be one of 'local', 'lan', or 'relay_client'";
      },
  });
  schema.add_field(ws::FieldSpec{
      .key = "bind_host",
      .type = ws::ValueType::String,
      .default_value = "127.0.0.1",
      .user_whitelisted = true,
      .requires_restart = true,
  });
  schema.add_field(ws::FieldSpec{
      .key = "http_port",
      .type = ws::ValueType::Int,
      .default_value = 20700,
      .user_whitelisted = true,
      .requires_restart = true,
      .validator =
          [](const nlohmann::json& v) {
            return validate_int_range(v, "http_port", kMinHttpPort,
                                      kMaxHttpPort);
          },
  });
  schema.add_field(ws::FieldSpec{
      .key = "uds_path",
      .type = ws::ValueType::String,
      .default_value = "/run/scoped/scoped.sock",
      .user_whitelisted = true,
      .requires_restart = true,
  });
  schema.add_field(ws::FieldSpec{
      .key = "uds_mode",
      .type = ws::ValueType::String,
      .default_value = "0660",
      .user_whitelisted = false,
      .requires_restart = true,
  });
  schema.add_field(ws::FieldSpec{
      .key = "tls_enabled",
      .type = ws::ValueType::Bool,
      .default_value = false,
      .user_whitelisted = true,
      .requires_restart = true,
  });
  schema.add_field(ws::FieldSpec{
      .key = "tls_cert_path",
      .type = ws::ValueType::String,
      .default_value = "",
      .user_whitelisted = true,
      .requires_restart = true,
  });
  schema.add_field(ws::FieldSpec{
      .key = "tls_key_path",
      .type = ws::ValueType::String,
      .default_value = "",
      .user_whitelisted = true,
      .requires_restart = true,
  });
  schema.add_field(ws::FieldSpec{
      .key = "behind_tls_proxy",
      .type = ws::ValueType::Bool,
      .default_value = false,
      .user_whitelisted = true,
      .requires_restart = true,
  });
  schema.add_field(ws::FieldSpec{
      .key = "auth_token_env",
      .type = ws::ValueType::String,
      .default_value = "SCOPED_API_TOKEN",
      .user_whitelisted = false,
      .requires_restart = true,
  });
  schema.add_field(ws::FieldSpec{
      .key = "ws_ticket_ttl_s",
      .type = ws::ValueType::Int,
      .default_value = 30,
      .user_whitelisted = false,
      .requires_restart = false,
      .validator =
          [](const nlohmann::json& v) {
            return validate_int_range(v, "ws_ticket_ttl_s", kMinWsTicketTtlS,
                                      kMaxWsTicketTtlS);
          },
  });
  schema.add_field(ws::FieldSpec{
      .key = "allowed_cidrs",
      .type = ws::ValueType::Array,
      .default_value = nlohmann::json::array(),
      .user_whitelisted = true,
      .requires_restart = false,
      .validator = &validate_string_array,
  });
  schema.add_field(ws::FieldSpec{
      .key = "allowed_origins",
      .type = ws::ValueType::Array,
      .default_value = nlohmann::json::array(
          {"http://127.0.0.1:20700", "http://localhost:20700",
           "http://127.0.0.1:20710", "http://localhost:20710"}),
      .user_whitelisted = true,
      .requires_restart = false,
      .validator = &validate_string_array,
  });
  schema.add_field(ws::FieldSpec{
      .key = "ws_heartbeat_interval_s",
      .type = ws::ValueType::Int,
      .default_value = 15,
      .user_whitelisted = false,
      .requires_restart = false,
      .validator =
          [](const nlohmann::json& v) {
            return validate_int_range(v, "ws_heartbeat_interval_s",
                                      kMinHeartbeatIntervalS,
                                      kMaxHeartbeatIntervalS);
          },
  });
  schema.add_field(ws::FieldSpec{
      .key = "ws_heartbeat_timeout_s",
      .type = ws::ValueType::Int,
      .default_value = 30,
      .user_whitelisted = false,
      .requires_restart = false,
      .validator =
          [](const nlohmann::json& v) {
            return validate_int_range(v, "ws_heartbeat_timeout_s",
                                      kMinHeartbeatTimeoutS,
                                      kMaxHeartbeatTimeoutS);
          },
  });
  schema.add_field(ws::FieldSpec{
      .key = "ui_dist_dir",
      .type = ws::ValueType::String,
      .default_value = "ui/dist",
      .user_whitelisted = true,
      .requires_restart = true,
  });
  schema.add_field(ws::FieldSpec{
      .key = "max_request_body_bytes",
      .type = ws::ValueType::Int,
      .default_value = 1048576,
      .user_whitelisted = false,
      .requires_restart = false,
      .validator =
          [](const nlohmann::json& v) {
            return validate_int_range(v, "max_request_body_bytes",
                                      kMinMaxRequestBodyBytes,
                                      kMaxMaxRequestBodyBytes);
          },
  });
  return schema;
}

TransportSettings extract_transport_settings(const ws::Config& cfg) {
  TransportSettings out;
  if (const auto s = cfg.get_string("node_id"); s.has_value()) {
    out.node_id = std::string(trim_ascii(*s));
  }
  if (const auto m = cfg.get_string("mode"); m.has_value()) {
    if (const auto parsed = parse_transport_mode(*m); parsed.has_value()) {
      out.mode = *parsed;
    }
  }
  if (const auto s = cfg.get_string("bind_host"); s.has_value()) {
    out.bind_host = std::string(trim_ascii(*s));
  }
  if (const auto v = cfg.get_int("http_port"); v.has_value()) {
    out.http_port = static_cast<std::uint16_t>(*v);
  }
  if (const auto s = cfg.get_string("uds_path"); s.has_value()) {
    out.uds_path = std::string(trim_ascii(*s));
  }
  if (const auto s = cfg.get_string("uds_mode"); s.has_value()) {
    out.uds_mode = std::string(trim_ascii(*s));
  }
  if (const auto b = cfg.get_bool("tls_enabled"); b.has_value()) {
    out.tls_enabled = *b;
  }
  if (const auto s = cfg.get_string("tls_cert_path"); s.has_value()) {
    out.tls_cert_path = std::string(trim_ascii(*s));
  }
  if (const auto s = cfg.get_string("tls_key_path"); s.has_value()) {
    out.tls_key_path = std::string(trim_ascii(*s));
  }
  if (const auto b = cfg.get_bool("behind_tls_proxy"); b.has_value()) {
    out.behind_tls_proxy = *b;
  }
  if (const auto s = cfg.get_string("auth_token_env"); s.has_value()) {
    out.auth_token_env = std::string(trim_ascii(*s));
  }
  if (const auto v = cfg.get_int("ws_ticket_ttl_s"); v.has_value()) {
    out.ws_ticket_ttl_s = static_cast<std::uint32_t>(*v);
  }
  out.allowed_cidrs = read_string_vector(cfg, "allowed_cidrs", {});
  out.allowed_origins =
      read_string_vector(cfg, "allowed_origins", out.allowed_origins);
  if (const auto v = cfg.get_int("ws_heartbeat_interval_s"); v.has_value()) {
    out.ws_heartbeat_interval_s = static_cast<std::uint32_t>(*v);
  }
  if (const auto v = cfg.get_int("ws_heartbeat_timeout_s"); v.has_value()) {
    out.ws_heartbeat_timeout_s = static_cast<std::uint32_t>(*v);
  }
  if (const auto s = cfg.get_string("ui_dist_dir"); s.has_value()) {
    out.ui_dist_dir = std::string(trim_ascii(*s));
  }
  if (const auto v = cfg.get_int("max_request_body_bytes"); v.has_value()) {
    out.max_request_body_bytes = static_cast<std::uint64_t>(*v);
  }
  return out;
}

std::string resolve_transport_api_token(
    const TransportSettings& settings,
    const std::optional<std::string>& override_token) {
  if (override_token.has_value()) {
    return *override_token;
  }
  if (settings.auth_token_env.empty()) {
    return {};
  }
  // NOLINTNEXTLINE(concurrency-mt-unsafe)
  const char* env_val = std::getenv(settings.auth_token_env.c_str());
  return env_val != nullptr ? std::string(env_val) : std::string{};
}

std::optional<HotConfigRejection> apply_transport_hot_config_diff_item(
    const ws::systems::config::ConfigFieldDiff& diff, TransportSettings& next,
    bool& changed) {
  if (diff.requires_restart) {
    return std::nullopt;
  }
  auto reject = [&](std::string reason) -> HotConfigRejection {
    return HotConfigRejection{
        .field_path = std::string(kSystemName) + "." + diff.field_path,
        .reason = std::move(reason),
    };
  };

  if (diff.field_path == "allowed_cidrs") {
    auto parsed = ws::details::common::parse_json_non_empty_string_array(
        diff.new_value_json);
    if (!parsed.has_value()) {
      return reject("allowed_cidrs must be an array of non-empty strings");
    }
    next.allowed_cidrs = std::move(*parsed);
    changed = true;
    return std::nullopt;
  }
  if (diff.field_path == "allowed_origins") {
    auto parsed = ws::details::common::parse_json_non_empty_string_array(
        diff.new_value_json);
    if (!parsed.has_value()) {
      return reject("allowed_origins must be an array of non-empty strings");
    }
    next.allowed_origins = std::move(*parsed);
    changed = true;
    return std::nullopt;
  }
  if (diff.field_path == "ws_ticket_ttl_s") {
    const auto parsed =
        ws::details::common::parse_json_int(diff.new_value_json);
    if (!parsed.has_value() || *parsed < kMinWsTicketTtlS ||
        *parsed > kMaxWsTicketTtlS) {
      return reject("ws_ticket_ttl_s must be an integer in [5, 300]");
    }
    next.ws_ticket_ttl_s = static_cast<std::uint32_t>(*parsed);
    changed = true;
    return std::nullopt;
  }
  if (diff.field_path == "ws_heartbeat_interval_s") {
    const auto parsed =
        ws::details::common::parse_json_int(diff.new_value_json);
    if (!parsed.has_value() || *parsed < kMinHeartbeatIntervalS ||
        *parsed > kMaxHeartbeatIntervalS) {
      return reject("ws_heartbeat_interval_s must be an integer in [1, 300]");
    }
    next.ws_heartbeat_interval_s = static_cast<std::uint32_t>(*parsed);
    changed = true;
    return std::nullopt;
  }
  if (diff.field_path == "ws_heartbeat_timeout_s") {
    const auto parsed =
        ws::details::common::parse_json_int(diff.new_value_json);
    if (!parsed.has_value() || *parsed < kMinHeartbeatTimeoutS ||
        *parsed > kMaxHeartbeatTimeoutS) {
      return reject("ws_heartbeat_timeout_s must be an integer in [2, 600]");
    }
    next.ws_heartbeat_timeout_s = static_cast<std::uint32_t>(*parsed);
    changed = true;
    return std::nullopt;
  }
  if (diff.field_path == "max_request_body_bytes") {
    const auto parsed =
        ws::details::common::parse_json_int(diff.new_value_json);
    if (!parsed.has_value() || *parsed < kMinMaxRequestBodyBytes ||
        *parsed > kMaxMaxRequestBodyBytes) {
      return reject(
          "max_request_body_bytes must be an integer in [1024, 67108864]");
    }
    next.max_request_body_bytes = static_cast<std::uint64_t>(*parsed);
    changed = true;
    return std::nullopt;
  }
  return reject("Unsupported hot-reload field '" + diff.field_path + "'");
}

namespace {

[[nodiscard]] std::string drain_pipe_bounded(int fd, std::size_t max_bytes) {
  std::string captured;
  std::array<char, 512> buf{};
  while (true) {
    const ssize_t n = ::read(fd, buf.data(), buf.size());
    if (n > 0) {
      const auto count = static_cast<std::size_t>(n);
      if (captured.size() < max_bytes) {
        const std::size_t avail = max_bytes - captured.size();
        captured.append(buf.data(), std::min(count, avail));
      }
      continue;
    }
    if (n < 0 && errno == EINTR) {
      continue;
    }
    break;
  }
  return captured;
}

[[nodiscard]] int wait_for_child(pid_t pid) {
  int status = 0;
  while (::waitpid(pid, &status, 0) < 0) {
    if (errno == EINTR) {
      continue;
    }
    return -1;
  }
  return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

}  // namespace

PortmapExecResult run_portmap_execv(const std::filesystem::path& script_path,
                                    const std::vector<std::string>& args) {
  constexpr std::size_t kMaxPortmapOutputBytes = 4096U;
  std::error_code ec;
  if (script_path.empty() ||
      !std::filesystem::is_regular_file(script_path, ec)) {
    return PortmapExecResult{
        .exit_code = kPortmapExitNotInstalled,
        .output = "portmap script not found",
    };
  }

  std::vector<std::string> storage;
  storage.reserve(args.size() + 2U);
  storage.emplace_back("/bin/bash");
  storage.push_back(script_path.string());
  for (const auto& a : args) {
    storage.push_back(a);
  }

  std::vector<char*> argv;
  argv.reserve(storage.size() + 1U);
  for (auto& s : storage) {
    argv.push_back(s.data());
  }
  argv.push_back(nullptr);

  std::array<int, 2> pipe_fds{-1, -1};
  if (::pipe2(pipe_fds.data(), O_CLOEXEC) != 0) {
    return PortmapExecResult{.exit_code = -1, .output = {}};
  }

  const pid_t pid = ::fork();
  if (pid < 0) {
    ::close(pipe_fds[0]);
    ::close(pipe_fds[1]);
    return PortmapExecResult{.exit_code = -1, .output = {}};
  }
  if (pid == 0) {
    ::close(pipe_fds[0]);
    const int dev_null = ::open("/dev/null", O_RDONLY);
    if (dev_null >= 0) {
      ::dup2(dev_null, STDIN_FILENO);
      if (dev_null > STDERR_FILENO) {
        ::close(dev_null);
      }
    }
    ::dup2(pipe_fds[1], STDOUT_FILENO);
    ::dup2(pipe_fds[1], STDERR_FILENO);
    if (pipe_fds[1] > STDERR_FILENO) {
      ::close(pipe_fds[1]);
    }
    (void)std::signal(SIGPIPE, SIG_DFL);  // scoped ignores it.
    ::execv("/bin/bash", argv.data());
    ::_exit(127);
  }

  ::close(pipe_fds[1]);
  const std::string captured =
      drain_pipe_bounded(pipe_fds[0], kMaxPortmapOutputBytes);
  ::close(pipe_fds[0]);

  return PortmapExecResult{
      .exit_code = wait_for_child(pid),
      .output = std::string(trim_ascii(captured)),
  };
}

}  // namespace ws::details::transport
