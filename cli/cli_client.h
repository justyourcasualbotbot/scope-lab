#ifndef SCOPE_LAB_CLI_CLI_CLIENT_H_
#define SCOPE_LAB_CLI_CLI_CLIENT_H_

#include <chrono>
#include <string>
#include <utility>

#include "cli/cli_error.h"
#include "cli/cli_profile.h"

namespace ws::cli {

struct ApiRequest {
  std::string method = "GET";
  // NOLINTBEGIN(readability-redundant-member-init): lets callers omit fields.
  std::string target = {};  // Path and query, already percent-encoded.
  std::string body = {};
  // NOLINTEND(readability-redundant-member-init)
  std::chrono::milliseconds timeout{5000};
};

// Sends one request per connection over a Unix socket, HTTP or HTTPS.
class ApiClient {
 public:
  ApiClient(Connection connection, std::string correlation_id)
      : connection_(std::move(connection)),
        correlation_id_(std::move(correlation_id)) {}

  // The JSON text of a 200 reply. Any other reply becomes a CliError holding
  // the daemon's own error object.
  [[nodiscard]] CliResult<std::string> send(const ApiRequest& request) const;

  // Streams a 200 reply to file_path, which is incomplete when this fails.
  [[nodiscard]] CliResult<void> download(const std::string& target,
                                         const std::string& file_path) const;

 private:
  Connection connection_;
  std::string correlation_id_;
};

}  // namespace ws::cli

#endif  // SCOPE_LAB_CLI_CLI_CLIENT_H_
