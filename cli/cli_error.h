#ifndef SCOPE_LAB_CLI_CLI_ERROR_H_
#define SCOPE_LAB_CLI_CLI_ERROR_H_

#include <cstdint>
#include <expected>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <utility>

namespace ws::cli {

enum class ExitCode : std::uint8_t {
  Ok = 0,
  RequestFailed = 1,  // The daemon refused, or a local file failed.
  Usage = 2,          // Bad arguments or connection settings.
  Unreachable = 3,    // No connection, or it was lost before the reply.
};

struct CliError {
  ExitCode exit_code = ExitCode::RequestFailed;
  nlohmann::json body;  // Printed on stderr. Same fields as an API error.
};

template <typename T>
using CliResult = std::expected<T, CliError>;

[[nodiscard]] inline std::unexpected<CliError> cli_error(ExitCode exit_code,
                                                         std::string_view code,
                                                         std::string message) {
  return std::unexpected(CliError{.exit_code = exit_code,
                                  .body = {{"code", code},
                                           {"message", std::move(message)},
                                           {"source", "cli"},
                                           {"severity", "recoverable"}}});
}

[[nodiscard]] inline std::unexpected<CliError> usage_error(
    std::string message) {
  return cli_error(ExitCode::Usage, "InvalidArgument",
                   std::move(message) + " (see scope-cli --help)");
}

}  // namespace ws::cli

#endif  // SCOPE_LAB_CLI_CLI_ERROR_H_
