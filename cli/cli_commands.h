#ifndef SCOPE_LAB_CLI_CLI_COMMANDS_H_
#define SCOPE_LAB_CLI_CLI_COMMANDS_H_

#include <iosfwd>
#include <nlohmann/json.hpp>
#include <span>
#include <string>
#include <string_view>

#include "cli/cli_error.h"
#include "cli/cli_profile.h"

namespace ws::cli {

// Runs one command: JSON on out, or an error object on err. Returns the
// process exit code (see ExitCode).
[[nodiscard]] int run(std::span<char* const> args, const EnvLookup& env,
                      std::ostream& out, std::ostream& err);

// Applies "path=value" to a hardware configuration. Path segments are object
// keys, or channel and port names inside arrays: channels.A.range_mv=5000.
// The value is read as JSON, else as text; null removes the key.
[[nodiscard]] CliResult<void> apply_setting(nlohmann::json& config,
                                            std::string_view setting);

}  // namespace ws::cli

#endif  // SCOPE_LAB_CLI_CLI_COMMANDS_H_
