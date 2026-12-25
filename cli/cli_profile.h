#ifndef SCOPE_LAB_CLI_CLI_PROFILE_H_
#define SCOPE_LAB_CLI_CLI_PROFILE_H_

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

#include "cli/cli_error.h"

namespace ws::cli {

// Where the daemon listens: a Unix socket when unix_path is set, else TCP.
struct Connection {
  // NOLINTBEGIN(readability-redundant-member-init): lets callers omit fields.
  std::string unix_path = {};
  bool tls = false;
  std::string host = {};  // Without IPv6 brackets.
  std::string port = {};
  std::string token = {};  // Empty: no Authorization header.
  std::string ca_cert = {};
  // NOLINTEND(readability-redundant-member-init)

  [[nodiscard]] bool operator==(const Connection&) const = default;

  // For messages, for example "https://bench:20700". Never holds the token.
  [[nodiscard]] std::string describe() const;
};

struct ConnectionFlags {
  std::optional<std::string> unix_path = std::nullopt;
  std::optional<std::string> url = std::nullopt;
  std::optional<std::string> token = std::nullopt;
  std::optional<std::string> token_file = std::nullopt;
  std::optional<std::string> ca_cert = std::nullopt;
  std::optional<std::string> profile = std::nullopt;
};

// Returns an environment variable, or nullopt when unset.
using EnvLookup =
    std::function<std::optional<std::string>(const std::string& name)>;

// Picks the daemon from, highest first: flags (including --profile),
// SCOPED_UNIX / SCOPED_URL, the default profile in ~/.config/scoped/cli.json
// and the first default socket that exists. A profile's token and CA are only
// ever used with that profile's address.
[[nodiscard]] CliResult<Connection> resolve_connection(
    const ConnectionFlags& flags, const EnvLookup& env);

// Accepts http(s)://host[:port][/].
[[nodiscard]] CliResult<Connection> parse_url(std::string_view url);

}  // namespace ws::cli

#endif  // SCOPE_LAB_CLI_CLI_PROFILE_H_
