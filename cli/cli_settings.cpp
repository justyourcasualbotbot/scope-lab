#include "cli/cli_settings.h"

#include <chrono>
#include <nlohmann/json.hpp>
#include <string>
#include <utility>

#include "cli/cli_call.h"
#include "cli/cli_client.h"
#include "cli/cli_error.h"
#include "details/common/json_helpers.h"

namespace ws::cli {

namespace {

using nlohmann::json;
using ws::details::common::dump_json_utf8_safe;

constexpr const char* kRoute = "/api/v1/settings-profiles";

[[nodiscard]] CliResult<json> get_object(const Call& call,
                                         const std::string& target,
                                         const char* required) {
  const auto reply = call.client.send({.target = target});
  if (!reply.has_value()) {
    return std::unexpected(reply.error());
  }
  auto out = json::parse(*reply, nullptr, false);
  if (!out.is_object() || !out.contains(required)) {
    return cli_error(ExitCode::RequestFailed, "InvalidResponse",
                     "The server did not send settings. Is this scoped?");
  }
  return out;
}

// Names only: a hundred complete configurations help nobody on a terminal.
[[nodiscard]] Result summary(const json& list, const json& config) {
  const json active = list.value("active", json());
  json out{{"active", active},
           {"matches_active_settings", false},
           {"profiles", json::array()}};
  for (const auto& profile : list.at("profiles")) {
    const bool is_active = profile.value("name", json()) == active;
    if (is_active) {
      out["matches_active_settings"] =
          profile.value("config", json()) == config.at("config");
    }
    out["profiles"].push_back({{"name", profile.value("name", json())},
                               {"built_in", profile.value("built_in", false)},
                               {"active", is_active}});
  }
  out["config_revision"] = config.value("config_revision", json());
  return dump_json_utf8_safe(out);
}

[[nodiscard]] Result list(const Call& call) {
  const auto config = get_object(call, "/api/v1/config", "config");
  if (!config.has_value()) {
    return std::unexpected(config.error());
  }
  const auto profiles = get_object(call, kRoute, "profiles");
  if (!profiles.has_value()) {
    return std::unexpected(profiles.error());
  }
  return summary(*profiles, *config);
}

}  // namespace

Result run_settings(const Call& call) {
  const std::string& action = call.args.front();
  if (action != "save" && call.options.has("--new")) {
    return usage_error("--new is only for settings save");
  }
  if (action == "list") {
    if (call.args.size() > 1U || call.options.has("--holder-id")) {
      return usage_error("settings list takes no name and no --holder-id");
    }
    return list(call);
  }
  if (call.args.size() < 2U) {
    return usage_error("settings " + action + " needs NAME");
  }

  json body{{"name", call.args.at(1)}};
  put_text(body, "holder_id", call.options, "--holder-id");
  if (action == "save") {
    const auto active = get_object(call, "/api/v1/config", "config");
    if (!active.has_value()) {
      return std::unexpected(active.error());
    }
    body["create"] = call.options.has("--new");
    body["config"] = active->at("config");
    // Fails when someone changes the settings in between, instead of saving
    // and applying the old ones.
    body["expected_config_revision"] = active->value("config_revision", json());
  }
  // The daemon waits up to 5 s behind a running capture, then for the disk.
  const auto reply =
      call.client.send({.method = "POST",
                        .target = std::string(kRoute) + "/" + action,
                        .body = dump_json_utf8_safe(body),
                        .timeout = std::chrono::milliseconds(15000)});
  if (!reply.has_value()) {
    return reply;
  }
  const auto changed = json::parse(*reply, nullptr, false);
  if (!changed.is_object() || !changed.contains("profiles") ||
      !changed.contains("config")) {
    return cli_error(ExitCode::RequestFailed, "InvalidResponse",
                     "The server sent an unknown reply. Is this scoped?");
  }
  return summary(changed, changed);
}

}  // namespace ws::cli
