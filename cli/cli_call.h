#ifndef SCOPE_LAB_CLI_CLI_CALL_H_
#define SCOPE_LAB_CLI_CLI_CALL_H_

#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "cli/cli_client.h"
#include "cli/cli_error.h"

namespace ws::cli {

// The options given on the command line.
class Options {
 public:
  void add(std::string_view name, std::string value) {
    values_[std::string(name)].push_back(std::move(value));
  }
  [[nodiscard]] bool has(const std::string& name) const {
    return values_.contains(name);
  }
  [[nodiscard]] std::optional<std::string> get(const std::string& name) const {
    const auto it = values_.find(name);
    return it == values_.end() ? std::nullopt
                               : std::optional(it->second.front());
  }
  [[nodiscard]] std::vector<std::string> all(const std::string& name) const {
    const auto it = values_.find(name);
    return it == values_.end() ? std::vector<std::string>{} : it->second;
  }

 private:
  std::map<std::string, std::vector<std::string>> values_;
};

// What a command gets to work with.
struct Call {
  const ApiClient& client;
  const Options& options;
  const std::vector<std::string>& args;  // Positional, after the command.
  std::string correlation_id;
};

using Result = CliResult<std::string>;  // JSON text for stdout.

inline void put_text(nlohmann::json& body, const char* key,
                     const Options& options, const std::string& name) {
  if (const auto value = options.get(name); value.has_value()) {
    body[key] = *value;
  }
}

}  // namespace ws::cli

#endif  // SCOPE_LAB_CLI_CLI_CALL_H_
