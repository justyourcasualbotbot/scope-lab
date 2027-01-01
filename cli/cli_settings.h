#ifndef SCOPE_LAB_CLI_CLI_SETTINGS_H_
#define SCOPE_LAB_CLI_CLI_SETTINGS_H_

#include "cli/cli_call.h"

namespace ws::cli {

// settings list | use NAME | save NAME [--new] | delete NAME
[[nodiscard]] Result run_settings(const Call& call);

}  // namespace ws::cli

#endif  // SCOPE_LAB_CLI_CLI_SETTINGS_H_
