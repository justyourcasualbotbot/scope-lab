#include "cli/cli_profile.h"

#include <unistd.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "cli/cli_error.h"
#include "details/common/string_helpers.h"

namespace ws::cli {

namespace {

namespace fs = std::filesystem;

[[nodiscard]] std::unexpected<CliError> config_error(std::string message) {
  return cli_error(ExitCode::Usage, "InvalidCliConfig", std::move(message));
}

[[nodiscard]] std::unexpected<CliError> unknown_key(
    const std::string& where, const std::string& key,
    const std::string& allowed) {
  return config_error(where + " has unknown key '" + key +
                      "' (allowed: " + allowed + ")");
}

[[nodiscard]] std::optional<std::string> non_empty(
    std::optional<std::string> value) {
  return value.has_value() && value->empty() ? std::nullopt : std::move(value);
}

[[nodiscard]] bool is_loopback(std::string_view host) {
  const bool numeric =
      host.find_first_not_of("0123456789.") == std::string_view::npos;
  return host == "localhost" || host == "::1" ||
         (numeric && host.starts_with("127."));
}

struct Authority {
  std::string_view host;  // Without IPv6 brackets.
  std::optional<std::string_view> port = std::nullopt;
};

// Splits host[:port] or [ipv6][:port]. nullopt when the host is malformed.
[[nodiscard]] std::optional<Authority> split_authority(std::string_view text) {
  Authority out;
  std::string_view after;
  if (text.starts_with('[')) {
    const auto close = text.find(']');
    if (close == std::string_view::npos) {
      return std::nullopt;
    }
    out.host = text.substr(1, close - 1);
    after = text.substr(close + 1);
  } else {
    out.host = text.substr(0, text.find(':'));
    after = text.substr(out.host.size());
  }
  const bool host_ok = std::ranges::all_of(out.host, [](char ch) {
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
           (ch >= '0' && ch <= '9') || std::string_view("-._:").contains(ch);
  });
  if (out.host.empty() || !host_ok ||
      (!after.empty() && !after.starts_with(':'))) {
    return std::nullopt;
  }
  if (!after.empty()) {
    out.port = after.substr(1);
  }
  return out;
}

[[nodiscard]] std::optional<std::uint16_t> parse_port(const std::string& text) {
  std::uint16_t number = 0;
  const char* end = text.data() + text.size();
  const auto [ptr, ec] = std::from_chars(text.data(), end, number);
  const bool ok = ec == std::errc{} && ptr == end && number != 0U;
  return ok ? std::optional(number) : std::nullopt;
}

[[nodiscard]] CliResult<std::string> checked_token(std::string_view raw,
                                                   const std::string& origin) {
  const auto token = ws::details::common::trim_ascii(raw);
  const bool printable =
      std::ranges::all_of(token, [](char ch) { return ch > ' ' && ch <= '~'; });
  if (token.empty() || !printable) {
    return config_error("The token from " + origin +
                        " is empty or contains invalid characters");
  }
  return std::string(token);
}

[[nodiscard]] CliResult<std::string> read_token_file(const std::string& path) {
  std::ifstream in(path);
  if (!in) {
    return config_error("Cannot read token file " + path);
  }
  const std::string text{std::istreambuf_iterator<char>(in), {}};
  return checked_token(text, path);
}

struct Profile {
  Connection connection;
  std::string token_env;
};

[[nodiscard]] CliResult<Profile> parse_profile(const nlohmann::json& entry,
                                               const std::string& where,
                                               const std::string& home) {
  if (!entry.is_object()) {
    return config_error(where + " must be an object");
  }
  std::optional<std::string> unix_path;
  std::optional<std::string> url;
  std::optional<std::string> ca_cert;
  std::optional<std::string> token_env;
  const std::string prefix = where + ".";
  for (const auto& [key, value] : entry.items()) {
    std::optional<std::string>* slot = nullptr;
    if (key == "unix") {
      slot = &unix_path;
    } else if (key == "url") {
      slot = &url;
    } else if (key == "tls_ca_cert") {
      slot = &ca_cert;
    } else if (key == "token_env") {
      slot = &token_env;
    } else {
      return unknown_key(where, key, "unix, url, token_env, tls_ca_cert");
    }
    if (!value.is_string() || value.get_ref<const std::string&>().empty()) {
      return config_error(prefix + key + " must be a non-empty string");
    }
    *slot = value.get<std::string>();
  }
  if (unix_path.has_value() == url.has_value()) {
    return config_error(where + " needs exactly one of 'unix' and 'url'");
  }

  const auto expand = [&home](const std::string& path) {
    return path.starts_with("~/") ? home + path.substr(1) : path;
  };
  Profile out;
  if (url.has_value()) {
    auto parsed = parse_url(*url);
    if (!parsed.has_value()) {
      return config_error(where +
                          ".url: " + parsed.error().body.value("message", ""));
    }
    out.connection = *std::move(parsed);
  } else {
    out.connection.unix_path = expand(*unix_path);
  }
  out.connection.ca_cert = expand(ca_cert.value_or(""));
  out.token_env = token_env.value_or("");
  return out;
}

// The named profile, or the default one. nullopt when there is no default.
[[nodiscard]] CliResult<std::optional<Profile>> load_profile(
    const std::optional<std::string>& name, const EnvLookup& env) {
  const auto home = non_empty(env("HOME")).value_or("");
  const std::string path =
      home.empty() ? "" : home + "/.config/scoped/cli.json";
  std::error_code ec;
  if (path.empty() || !fs::exists(path, ec)) {
    if (name.has_value()) {
      return config_error("Profile '" + *name + "' needs " +
                          (path.empty() ? "HOME to be set" : path));
    }
    return std::nullopt;
  }
  std::ifstream in(path);
  const auto doc = nlohmann::json::parse(in, nullptr, false);
  if (!doc.is_object()) {
    return config_error(path + " is not a readable JSON object");
  }
  for (const auto& [key, _] : doc.items()) {
    if (key != "default_profile" && key != "profiles") {
      return unknown_key(path, key, "default_profile, profiles");
    }
  }
  std::optional<std::string> wanted = name;
  if (const auto it = doc.find("default_profile");
      !wanted.has_value() && it != doc.end()) {
    if (!it->is_string()) {
      return config_error(path + ": default_profile must be a string");
    }
    wanted = it->get<std::string>();
  }
  if (!wanted.has_value()) {
    return std::nullopt;
  }
  const auto profiles = doc.value("profiles", nlohmann::json::object());
  if (!profiles.is_object() || !profiles.contains(*wanted)) {
    return config_error(path + " has no profile '" + *wanted + "'");
  }
  auto profile =
      parse_profile(profiles.at(*wanted), path + ": profiles." + *wanted, home);
  if (!profile.has_value()) {
    return std::unexpected(std::move(profile.error()));
  }
  return *std::move(profile);
}

// The same fallback chain the daemon uses when it picks its socket.
[[nodiscard]] CliResult<Connection> default_socket(const EnvLookup& env) {
  std::vector<std::string> candidates{"/run/scoped/scoped.sock"};
  if (const auto runtime = non_empty(env("XDG_RUNTIME_DIR"));
      runtime.has_value()) {
    candidates.push_back(*runtime + "/scoped/scoped.sock");
  }
  candidates.push_back("/tmp/scoped-" + std::to_string(::geteuid()) +
                       "/scoped.sock");
  std::string tried;
  for (const auto& candidate : candidates) {
    std::error_code ec;
    if (fs::is_socket(candidate, ec)) {
      return Connection{.unix_path = candidate};
    }
    tried += (tried.empty() ? "" : ", ") + candidate;
  }
  return cli_error(ExitCode::Unreachable, "ConnectionFailed",
                   "No scoped socket found at " + tried +
                       ". Start scoped, or name it with --unix or --url");
}

[[nodiscard]] CliResult<Connection> address_from(
    const std::optional<std::string>& unix_path,
    const std::optional<std::string>& url, std::string_view names) {
  if (unix_path.has_value() && url.has_value()) {
    return usage_error("Use only one of " + std::string(names));
  }
  return url.has_value() ? parse_url(*url)
                         : Connection{.unix_path = unix_path.value_or("")};
}

struct Address {
  Connection connection;
  std::string token_env;  // Set by a profile.
};

[[nodiscard]] CliResult<Address> resolve_address(const ConnectionFlags& flags,
                                                 const EnvLookup& env) {
  const bool has_flag = flags.unix_path.has_value() || flags.url.has_value();
  if (has_flag && flags.profile.has_value()) {
    return usage_error("--profile cannot be combined with --unix or --url");
  }
  const auto env_unix = non_empty(env("SCOPED_UNIX"));
  const auto env_url = non_empty(env("SCOPED_URL"));

  CliResult<Connection> found;
  if (has_flag) {
    found = address_from(flags.unix_path, flags.url, "--unix and --url");
  } else if (!flags.profile.has_value() &&
             (env_unix.has_value() || env_url.has_value())) {
    found = address_from(env_unix, env_url, "SCOPED_UNIX and SCOPED_URL");
  } else {
    auto profile = load_profile(flags.profile, env);
    if (!profile.has_value()) {
      return std::unexpected(std::move(profile.error()));
    }
    if (profile->has_value()) {
      return Address{.connection = std::move((*profile)->connection),
                     .token_env = std::move((*profile)->token_env)};
    }
    found = default_socket(env);
  }
  if (!found.has_value()) {
    return std::unexpected(std::move(found.error()));
  }
  return Address{.connection = *std::move(found), .token_env = {}};
}

// Empty when no token is configured.
[[nodiscard]] CliResult<std::string> resolve_token(const ConnectionFlags& flags,
                                                   const std::string& token_env,
                                                   const EnvLookup& env) {
  if (flags.token.has_value() && flags.token_file.has_value()) {
    return usage_error("Use only one of --token and --token-file");
  }
  if (flags.token.has_value()) {
    return checked_token(*flags.token, "--token");
  }
  if (flags.token_file.has_value()) {
    return read_token_file(*flags.token_file);
  }
  // SCOPED_TOKEN may belong to another daemon, so it never stands in for the
  // token of a profile named on the command line.
  std::vector<std::string> names;
  if (!flags.profile.has_value() || token_env.empty()) {
    names.emplace_back("SCOPED_TOKEN");
  }
  if (!token_env.empty()) {
    names.push_back(token_env);
  }
  for (const auto& name : names) {
    if (const auto value = non_empty(env(name)); value.has_value()) {
      return checked_token(*value, name);
    }
  }
  if (!token_env.empty()) {
    return config_error("The profile reads its token from " + token_env +
                        ", which is not set");
  }
  return std::string{};
}

}  // namespace

std::string Connection::describe() const {
  if (!unix_path.empty()) {
    return "unix:" + unix_path;
  }
  const bool ipv6 = host.contains(':');
  return (tls ? "https://" : "http://") + (ipv6 ? "[" + host + "]" : host) +
         ":" + port;
}

CliResult<Connection> parse_url(std::string_view url) {
  const auto invalid = [url](std::string_view why) {
    return usage_error("Invalid URL '" + std::string(url) +
                       "': " + std::string(why) +
                       ". Expected http://HOST:PORT or https://HOST:PORT");
  };
  Connection out;
  std::string_view rest = url;
  if (rest.starts_with("https://")) {
    out.tls = true;
    rest.remove_prefix(8);
  } else if (rest.starts_with("http://")) {
    rest.remove_prefix(7);
  } else {
    return invalid("unknown scheme");
  }
  if (rest.ends_with('/')) {
    rest.remove_suffix(1);
  }

  const auto authority = split_authority(rest);
  if (!authority.has_value()) {
    return invalid("bad host");
  }
  out.host = authority->host;
  if (!authority->port.has_value()) {
    out.port = out.tls ? "443" : "80";
    return out;
  }
  const auto port = parse_port(std::string(*authority->port));
  if (!port.has_value()) {
    return invalid("bad port");
  }
  out.port = std::to_string(*port);
  return out;
}

CliResult<Connection> resolve_connection(const ConnectionFlags& flags,
                                         const EnvLookup& env) {
  auto address = resolve_address(flags, env);
  if (!address.has_value()) {
    return std::unexpected(std::move(address.error()));
  }
  Connection out = std::move(address->connection);
  auto token = resolve_token(flags, address->token_env, env);
  if (!token.has_value()) {
    return std::unexpected(std::move(token.error()));
  }
  out.token = *std::move(token);
  if (flags.ca_cert.has_value()) {
    out.ca_cert = *flags.ca_cert;
  }
  if (!out.ca_cert.empty() && !out.tls) {
    return usage_error("A CA certificate needs an https:// URL");
  }
  if (!out.token.empty() && out.unix_path.empty() && !out.tls &&
      !is_loopback(out.host)) {
    return usage_error("Refusing to send the token unencrypted to " +
                       out.describe() + ". Use https:// or an SSH tunnel");
  }
  return out;
}

}  // namespace ws::cli
