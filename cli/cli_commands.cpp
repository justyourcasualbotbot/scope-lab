#include "cli/cli_commands.h"

#include <request_source.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <iterator>
#include <nlohmann/json.hpp>
#include <optional>
#include <ostream>
#include <random>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "cli/cli_call.h"
#include "cli/cli_client.h"
#include "cli/cli_error.h"
#include "cli/cli_profile.h"
#include "cli/cli_settings.h"
#include "details/common/json_helpers.h"

namespace ws::cli {

namespace {

namespace fs = std::filesystem;
using nlohmann::json;
using std::chrono::milliseconds;
using ws::details::common::dump_json_utf8_safe;
using ws::details::common::read_u64;

constexpr std::string_view kUsage = R"(Usage: scope-cli COMMAND [OPTIONS]

Controls a scoped oscilloscope daemon. Prints one line of JSON.

Commands:
  status                    daemon, oscilloscope and lock state
  capabilities              channels, ranges, sample rates and plugins
  config                    show the hardware configuration
  config --set PATH=VALUE   change it, for example channels.A.range_mv=5000;
                            repeat --set for several changes
  config --file FILE        replace it with a JSON file ("-" reads stdin)
      --check                 only validate
      --expect-rev N          fail unless this is the active revision
      --holder-id ID          act as the holder of the manual lock
  settings list             saved settings profiles, and whether the active one
                            still matches the oscilloscope
  settings use NAME         apply a profile
  settings save NAME        store the active settings in an existing profile
      --new                   create the profile instead
  settings delete NAME      remove a profile
      --holder-id ID
  capture                   take one capture
      --set PATH=VALUE        change a setting for this capture only
      --config JSON           complete configuration for this capture only
      --samples N             number of samples
      --timeout-ms N          how long to wait for the capture
      --request-id ID         repeat with the same ID to fetch the same capture
      --expect-rev N, --holder-id ID
      --no-persist            keep the capture in memory only
  cancel REQUEST_ID         stop a capture started with that --request-id
      --holder-id ID
  captures [CAPTURE_ID]     list captures, or show one
  analyze CAPTURE_ID --plugin ID
      --params JSON           plugin parameters
      --from-ns T --to-ns T   only this time window
  slice CAPTURE_ID --from-ns T --to-ns T
                            min/max values in a time window
      --bins N                number of steps
      --channels LIST         for example A,B,PORT0
      --transitions           also list digital level changes
  export CAPTURE_ID --out DIR
                            save the raw samples (.bin) and metadata (.json)
  lock status               who holds the manual lock
  lock release-admin        take the manual lock away from its holder
      --reason TEXT
  hardware release|acquire  hand the oscilloscope to or from other software
      --reason TEXT, --holder-id ID

Saved settings are shared by everyone who uses the oscilloscope. Agents and
scripts use capture --set or config --set for their own work, and change saved
settings only when the user asks for it.

Times are nanoseconds relative to the trigger.

Connection, highest priority first:
  --unix PATH | --url URL | --profile NAME
  SCOPED_UNIX or SCOPED_URL
  default_profile in ~/.config/scoped/cli.json
  the local socket of a running scoped
  --token TOKEN | --token-file FILE   bearer token (or SCOPED_TOKEN)
  --ca-cert FILE                      trust this CA for https://

Other options: --pretty, -h or --help, --version
Nothing after -- is an option: scope-cli settings use -- --name

Exit codes: 0 success, 1 the request failed, 2 bad arguments or connection
settings, 3 daemon not reachable or connection lost. Errors are JSON on stderr.
)";

constexpr std::string_view kEndOfOptions = "--";

enum class OptionKind : std::uint8_t { Value, Switch, Repeated };

struct OptionSpec {
  std::string_view name;
  OptionKind kind = OptionKind::Value;
};

[[nodiscard]] std::vector<OptionSpec> global_options() {
  return {{.name = "--unix"},
          {.name = "--url"},
          {.name = "--token"},
          {.name = "--token-file"},
          {.name = "--ca-cert"},
          {.name = "--profile"},
          {.name = "--pretty", .kind = OptionKind::Switch}};
}

struct Command {
  std::string_view name;
  std::vector<OptionSpec> options;
  std::vector<std::string_view> args;  // "[X]" is optional, "a|b" a choice.
  Result (*run)(const Call& call);
};

[[nodiscard]] std::string percent_encode(std::string_view text) {
  constexpr std::string_view kHex = "0123456789ABCDEF";
  std::string out;
  for (const char ch : text) {
    const auto byte = static_cast<unsigned char>(ch);
    const bool plain = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                       (ch >= '0' && ch <= '9') ||
                       std::string_view("-._~").contains(ch);
    if (plain) {
      out += ch;
    } else {
      out += '%';
      out += kHex[byte >> 4U];
      out += kHex[byte & 0x0FU];
    }
  }
  return out;
}

[[nodiscard]] std::string capture_path(const std::string& capture_id) {
  return "/api/v1/captures/" + percent_encode(capture_id);
}

template <typename T>
[[nodiscard]] CliResult<std::optional<T>> number(const Options& options,
                                                 const std::string& name) {
  const auto text = options.get(name);
  if (!text.has_value()) {
    return std::nullopt;
  }
  T value{};
  const char* end = text->data() + text->size();
  const auto [ptr, ec] = std::from_chars(text->data(), end, value);
  if (ec != std::errc{} || ptr != end) {
    return usage_error(name + " needs a whole number, got '" + *text + "'");
  }
  return value;
}

// Copies an option into a JSON body or, as text, into a query string.
template <typename T>
[[nodiscard]] CliResult<void> put_number(json& body, const char* key,
                                         const Options& options,
                                         const std::string& name) {
  const auto value = number<T>(options, name);
  if (!value.has_value()) {
    return std::unexpected(value.error());
  }
  if (value->has_value()) {
    body[key] = **value;
  }
  return {};
}

// Accepts a bare configuration or the output of "scope-cli config".
[[nodiscard]] CliResult<json> parse_config(const std::string& text,
                                           const std::string& origin) {
  auto doc = json::parse(text, nullptr, false);
  if (!doc.is_object()) {
    return usage_error(origin + " is not a JSON object");
  }
  if (doc.contains("config")) {
    return json(doc["config"]);
  }
  return doc;
}

[[nodiscard]] CliResult<json> read_config_file(const std::string& path) {
  std::string text;
  if (path == "-") {
    text.assign(std::istreambuf_iterator<char>(std::cin), {});
  } else {
    std::ifstream in(path);
    if (!in) {
      return usage_error("Cannot read " + path);
    }
    text.assign(std::istreambuf_iterator<char>(in), {});
  }
  return parse_config(text, path == "-" ? "stdin" : path);
}

struct EditedConfig {
  json config;
  std::uint64_t base_revision = 0;
};

// The daemon's current configuration with every --set applied.
[[nodiscard]] CliResult<EditedConfig> edit_active_config(const Call& call) {
  const auto reply = call.client.send({.target = "/api/v1/config"});
  if (!reply.has_value()) {
    return std::unexpected(reply.error());
  }
  const auto active = json::parse(*reply);
  const auto revision = active.is_object() && active.contains("config")
                            ? read_u64(active.value("config_revision", json()))
                            : std::nullopt;
  if (!revision.has_value()) {
    return cli_error(
        ExitCode::RequestFailed, "InvalidResponse",
        "The server did not send a configuration. Is this scoped?");
  }
  EditedConfig out{.config = active["config"], .base_revision = *revision};
  for (const auto& setting : call.options.all("--set")) {
    if (auto applied = apply_setting(out.config, setting);
        !applied.has_value()) {
      return std::unexpected(std::move(applied.error()));
    }
  }
  return out;
}

Result get(const Call& call, const std::string& target) {
  return call.client.send({.target = target});
}

Result post_with_reason(const Call& call, const std::string& target,
                        json body = json::object()) {
  put_text(body, "reason", call.options, "--reason");
  return call.client.send(
      {.method = "POST", .target = target, .body = dump_json_utf8_safe(body)});
}

Result run_status(const Call& call) { return get(call, "/api/v1/status"); }

Result run_capabilities(const Call& call) {
  return get(call, "/api/v1/capabilities");
}

Result run_config(const Call& call) {
  const auto file = call.options.get("--file");
  const bool edits = call.options.has("--set");
  if (file.has_value() && edits) {
    return usage_error("Use only one of --file and --set");
  }
  if (!file.has_value() && !edits) {
    for (const char* name : {"--check", "--expect-rev", "--holder-id"}) {
      if (call.options.has(name)) {
        return usage_error(std::string(name) + " needs --set or --file");
      }
    }
    return get(call, "/api/v1/config");
  }

  json body = json::object();
  if (edits) {
    auto edited = edit_active_config(call);
    if (!edited.has_value()) {
      return std::unexpected(std::move(edited.error()));
    }
    body["config"] = std::move(edited->config);
    // Never overwrites a change made since the configuration was read.
    body["expected_config_revision"] = edited->base_revision;
  } else {
    auto config = read_config_file(*file);
    if (!config.has_value()) {
      return std::unexpected(std::move(config.error()));
    }
    body["config"] = *std::move(config);
  }
  if (auto rev = put_number<std::uint64_t>(body, "expected_config_revision",
                                           call.options, "--expect-rev");
      !rev.has_value()) {
    return std::unexpected(std::move(rev.error()));
  }
  put_text(body, "holder_id", call.options, "--holder-id");
  // The daemon waits up to 5 s behind a running capture.
  return call.client.send({.method = "PUT",
                           .target = call.options.has("--check")
                                         ? "/api/v1/config?dry_run=true"
                                         : "/api/v1/config",
                           .body = dump_json_utf8_safe(body),
                           .timeout = milliseconds(10000)});
}

[[nodiscard]] CliResult<json> capture_body(const Call& call) {
  json body = json::object();
  const auto inline_config = call.options.get("--config");
  if (inline_config.has_value() && call.options.has("--set")) {
    return usage_error("Use only one of --config and --set");
  }
  for (auto stored :
       {put_number<std::uint64_t>(body, "num_samples", call.options,
                                  "--samples"),
        put_number<std::uint64_t>(body, "expected_config_revision",
                                  call.options, "--expect-rev")}) {
    if (!stored.has_value()) {
      return std::unexpected(std::move(stored.error()));
    }
  }
  if (inline_config.has_value()) {
    auto config = parse_config(*inline_config, "--config");
    if (!config.has_value()) {
      return std::unexpected(std::move(config.error()));
    }
    body["config"] = *std::move(config);
  } else if (call.options.has("--set")) {
    auto edited = edit_active_config(call);
    if (!edited.has_value()) {
      return std::unexpected(std::move(edited.error()));
    }
    body["config"] = std::move(edited->config);
  }
  put_text(body, "holder_id", call.options, "--holder-id");
  // Always sent, so a capture whose reply is lost can still be fetched.
  body["request_id"] =
      call.options.get("--request-id").value_or(call.correlation_id);
  if (call.options.has("--no-persist")) {
    body["persist"] = false;
  }
  body["source"] = std::string(ws::to_string(ws::RequestSource::Agent));
  return body;
}

Result run_capture(const Call& call) {
  const auto timeout = number<std::uint32_t>(call.options, "--timeout-ms");
  if (!timeout.has_value()) {
    return std::unexpected(timeout.error());
  }
  auto body = capture_body(call);
  if (!body.has_value()) {
    return std::unexpected(std::move(body.error()));
  }
  // Without --timeout-ms the daemon's own default applies, up to 60 s.
  milliseconds wait{70000};
  if (timeout->has_value()) {
    (*body)["timeout_ms"] = **timeout;
    wait = milliseconds(**timeout) + milliseconds(10000);
  }
  auto reply = call.client.send({.method = "POST",
                                 .target = "/api/v1/capture",
                                 .body = dump_json_utf8_safe(*body),
                                 .timeout = wait});
  if (reply.has_value()) {
    return reply;
  }
  auto& error = reply.error().body;
  const std::string code = error.value("code", "");
  if (code == "ConnectionLost" || code == "RequestTimeout") {
    const std::string request_id = body->at("request_id");
    error["request_id"] = request_id;
    error["message"] = error.value("message", "") +
                       ". The capture may still have run: repeat the command "
                       "with --request-id " +
                       request_id;
  }
  return reply;
}

Result run_cancel(const Call& call) {
  json body{{"request_id", call.args.front()}};
  put_text(body, "holder_id", call.options, "--holder-id");
  return call.client.send({.method = "POST",
                           .target = "/api/v1/capture/cancel",
                           .body = dump_json_utf8_safe(body)});
}

Result run_captures(const Call& call) {
  return get(call, call.args.empty() ? "/api/v1/captures"
                                     : capture_path(call.args.front()));
}

Result run_analyze(const Call& call) {
  const auto plugin = call.options.get("--plugin");
  if (!plugin.has_value()) {
    return usage_error("analyze needs --plugin ID (see capabilities)");
  }
  json body{{"capture_id", call.args.front()},
            {"plugin", *plugin},
            {"source", std::string(ws::to_string(ws::RequestSource::Agent))}};
  if (const auto text = call.options.get("--params"); text.has_value()) {
    body["params"] = json::parse(*text, nullptr, false);
    if (!body["params"].is_object()) {
      return usage_error("--params needs a JSON object");
    }
  }
  for (auto stored :
       {put_number<std::int64_t>(body, "t_start_ns", call.options, "--from-ns"),
        put_number<std::int64_t>(body, "t_end_ns", call.options, "--to-ns")}) {
    if (!stored.has_value()) {
      return std::unexpected(std::move(stored.error()));
    }
  }
  return call.client.send({.method = "POST",
                           .target = "/api/v1/analyze",
                           .body = dump_json_utf8_safe(body),
                           .timeout = milliseconds(15000)});
}

Result run_slice(const Call& call) {
  json query = json::object();
  for (auto stored :
       {put_number<std::int64_t>(query, "t_start_ns", call.options,
                                 "--from-ns"),
        put_number<std::int64_t>(query, "t_end_ns", call.options, "--to-ns"),
        put_number<std::uint32_t>(query, "bins", call.options, "--bins")}) {
    if (!stored.has_value()) {
      return std::unexpected(std::move(stored.error()));
    }
  }
  if (!query.contains("t_start_ns") || !query.contains("t_end_ns")) {
    return usage_error("slice needs --from-ns and --to-ns");
  }
  // source=agent highlights the window in the browser.
  std::string target = capture_path(call.args.front()) +
                       "/envelope?source=agent&source_tool=scope-cli%20slice";
  for (const auto& [key, value] : query.items()) {
    target += "&" + key + "=" + value.dump();
  }
  if (const auto channels = call.options.get("--channels");
      channels.has_value()) {
    target += "&channels=" + percent_encode(*channels);
  }
  if (call.options.has("--transitions")) {
    target += "&transitions=true";
  }
  return call.client.send({.target = target, .timeout = milliseconds(15000)});
}

// A file that only gets its final name once it is complete.
class PartialFile {
 public:
  explicit PartialFile(fs::path final_path)
      : final_(std::move(final_path)), partial_(final_.string() + ".part") {}
  ~PartialFile() {
    std::error_code ec;
    fs::remove(partial_, ec);
  }
  PartialFile(const PartialFile&) = delete;
  PartialFile& operator=(const PartialFile&) = delete;
  PartialFile(PartialFile&&) = delete;
  PartialFile& operator=(PartialFile&&) = delete;

  [[nodiscard]] CliResult<void> commit() const {
    std::error_code ec;
    fs::rename(partial_, final_, ec);
    if (ec) {
      return write_failed(final_, ec.message());
    }
    return {};
  }
  [[nodiscard]] static std::unexpected<CliError> write_failed(
      const fs::path& path, const std::string& why) {
    return cli_error(ExitCode::RequestFailed, "FileWriteFailed",
                     "Cannot write " + path.string() + ": " + why);
  }
  [[nodiscard]] std::string final_path() const { return final_.string(); }
  [[nodiscard]] std::string partial_path() const { return partial_.string(); }

 private:
  fs::path final_;
  fs::path partial_;
};

// The same rule as the daemon's, checked here because the ID names local files.
[[nodiscard]] bool is_plain_file_name(std::string_view id) {
  constexpr std::string_view kAllowed =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-";
  return !id.empty() && id.size() <= 128U && id != "." && id != ".." &&
         id.find_first_not_of(kAllowed) == std::string_view::npos;
}

Result run_export(const Call& call) {
  const auto out_dir = call.options.get("--out");
  if (!out_dir.has_value()) {
    return usage_error("export needs --out DIR");
  }
  const std::string& id = call.args.front();
  if (!is_plain_file_name(id)) {
    return usage_error("Invalid capture ID '" + id + "'");
  }
  const auto sidecar = get(call, capture_path(id) + "/raw?part=json");
  if (!sidecar.has_value()) {
    return std::unexpected(sidecar.error());
  }
  std::error_code ec;
  const fs::path dir(*out_dir);
  fs::create_directories(dir, ec);
  if (ec) {
    return PartialFile::write_failed(dir, ec.message());
  }

  const PartialFile bin(dir / (id + ".bin"));
  const PartialFile meta(dir / (id + ".json"));
  if (auto saved = call.client.download(capture_path(id) + "/raw?part=bin",
                                        bin.partial_path());
      !saved.has_value()) {
    return std::unexpected(std::move(saved.error()));
  }
  std::ofstream meta_file(meta.partial_path(), std::ios::binary);
  meta_file << *sidecar << '\n';
  meta_file.close();
  if (!meta_file) {
    return PartialFile::write_failed(meta.final_path(), "write error");
  }
  const auto bytes = fs::file_size(bin.partial_path(), ec);
  if (ec) {
    return PartialFile::write_failed(bin.final_path(), ec.message());
  }
  for (const auto* file : {&bin, &meta}) {
    if (auto done = file->commit(); !done.has_value()) {
      return std::unexpected(std::move(done.error()));
    }
  }
  return dump_json_utf8_safe({{"capture_id", id},
                              {"bin", bin.final_path()},
                              {"json", meta.final_path()},
                              {"bin_bytes", bytes}});
}

Result run_lock(const Call& call) {
  if (call.args.front() == "status") {
    if (call.options.has("--reason")) {
      return usage_error("--reason is only for lock release-admin");
    }
    return get(call, "/api/v1/lock");
  }
  return post_with_reason(call, "/api/v1/lock/force-release");
}

Result run_hardware(const Call& call) {
  json body = json::object();
  put_text(body, "holder_id", call.options, "--holder-id");
  return post_with_reason(call, "/api/v1/hardware/" + call.args.front(),
                          std::move(body));
}

[[nodiscard]] const std::vector<Command>& commands() {
  static const std::vector<Command> kCommands{
      {.name = "status", .options = {}, .args = {}, .run = run_status},
      {.name = "capabilities",
       .options = {},
       .args = {},
       .run = run_capabilities},
      {.name = "config",
       .options = {{.name = "--set", .kind = OptionKind::Repeated},
                   {.name = "--file"},
                   {.name = "--check", .kind = OptionKind::Switch},
                   {.name = "--expect-rev"},
                   {.name = "--holder-id"}},
       .args = {},
       .run = run_config},
      {.name = "settings",
       .options = {{.name = "--new", .kind = OptionKind::Switch},
                   {.name = "--holder-id"}},
       .args = {"list|use|save|delete", "[NAME]"},
       .run = run_settings},
      {.name = "capture",
       .options = {{.name = "--set", .kind = OptionKind::Repeated},
                   {.name = "--config"},
                   {.name = "--samples"},
                   {.name = "--timeout-ms"},
                   {.name = "--request-id"},
                   {.name = "--expect-rev"},
                   {.name = "--holder-id"},
                   {.name = "--no-persist", .kind = OptionKind::Switch}},
       .args = {},
       .run = run_capture},
      {.name = "cancel",
       .options = {{.name = "--holder-id"}},
       .args = {"REQUEST_ID"},
       .run = run_cancel},
      {.name = "captures",
       .options = {},
       .args = {"[CAPTURE_ID]"},
       .run = run_captures},
      {.name = "analyze",
       .options = {{.name = "--plugin"},
                   {.name = "--params"},
                   {.name = "--from-ns"},
                   {.name = "--to-ns"}},
       .args = {"CAPTURE_ID"},
       .run = run_analyze},
      {.name = "slice",
       .options = {{.name = "--from-ns"},
                   {.name = "--to-ns"},
                   {.name = "--bins"},
                   {.name = "--channels"},
                   {.name = "--transitions", .kind = OptionKind::Switch}},
       .args = {"CAPTURE_ID"},
       .run = run_slice},
      {.name = "export",
       .options = {{.name = "--out"}},
       .args = {"CAPTURE_ID"},
       .run = run_export},
      {.name = "lock",
       .options = {{.name = "--reason"}},
       .args = {"status|release-admin"},
       .run = run_lock},
      {.name = "hardware",
       .options = {{.name = "--reason"}, {.name = "--holder-id"}},
       .args = {"release|acquire"},
       .run = run_hardware},
  };
  return kCommands;
}

struct ParsedLine {
  const Command* command = nullptr;
  std::vector<std::string> args;
  Options options;
};

// Reads one option at args[i], and its value from args[i + 1] if needed.
[[nodiscard]] CliResult<void> add_option(std::span<char* const> args,
                                         std::size_t& i,
                                         const std::vector<OptionSpec>& known,
                                         ParsedLine& out) {
  const std::string_view arg(args[i]);
  const auto eq = arg.find('=');
  const std::string name(arg.substr(0, eq));
  const auto spec =
      std::ranges::find(known, name, [](const auto& s) { return s.name; });
  if (spec == known.end()) {
    return usage_error("Unknown option '" + name + "'" +
                       (out.command == nullptr
                            ? " before the command"
                            : " for " + std::string(out.command->name)));
  }
  if (spec->kind != OptionKind::Repeated && out.options.has(name)) {
    return usage_error(name + " was given more than once");
  }
  if (spec->kind == OptionKind::Switch) {
    if (eq != std::string_view::npos) {
      return usage_error(name + " takes no value");
    }
    out.options.add(name, "");
    return {};
  }
  std::string_view value;
  if (eq != std::string_view::npos) {
    value = arg.substr(eq + 1U);
  } else if (i + 1U < args.size() &&
             !std::string_view(args[i + 1U]).starts_with("--")) {
    value = args[++i];
  }
  if (value.empty()) {
    return usage_error(name + " needs a value");
  }
  out.options.add(name, std::string(value));
  return {};
}

[[nodiscard]] CliResult<ParsedLine> parse_line(std::span<char* const> args) {
  auto known = global_options();
  ParsedLine out;
  bool options_ended = false;
  for (std::size_t i = 0; i < args.size(); ++i) {
    const std::string_view arg(args[i]);
    if (arg == kEndOfOptions && !options_ended) {
      options_ended = true;
    } else if (arg.starts_with("--") && !options_ended) {
      if (auto added = add_option(args, i, known, out); !added.has_value()) {
        return std::unexpected(std::move(added.error()));
      }
    } else if (out.command == nullptr) {
      const auto it = std::ranges::find(commands(), arg,
                                        [](const auto& c) { return c.name; });
      if (it == commands().end()) {
        return usage_error("Unknown command '" + std::string(arg) + "'");
      }
      out.command = &*it;
      known.insert(known.end(), it->options.begin(), it->options.end());
    } else {
      out.args.emplace_back(arg);
    }
  }
  if (out.command == nullptr) {
    return usage_error("No command given");
  }
  return out;
}

// Whether value is one of the choices in "a|b".
[[nodiscard]] bool is_choice(std::string_view choices, std::string_view value) {
  return std::ranges::any_of(
      choices | std::views::split('|'),
      [value](const auto& part) { return std::string_view(part) == value; });
}

[[nodiscard]] CliResult<void> check_args(const ParsedLine& line) {
  const auto& wanted = line.command->args;
  const std::string name(line.command->name);
  if (line.args.size() > wanted.size()) {
    return usage_error("Unexpected argument '" + line.args[wanted.size()] +
                       "' for " + name);
  }
  for (std::size_t i = 0; i < wanted.size(); ++i) {
    const std::string spec(wanted[i]);
    if (i >= line.args.size() && spec.starts_with('[')) {
      continue;
    }
    if (i >= line.args.size() || line.args[i].empty() ||
        (spec.contains('|') && !is_choice(spec, line.args[i]))) {
      return usage_error(std::format("{} needs {}", name, spec));
    }
  }
  return {};
}

[[nodiscard]] std::string new_correlation_id() {
  std::random_device device;
  std::uniform_int_distribution<std::uint64_t> any;
  std::array<char, 16> digits{};
  const auto [end, ec] = std::to_chars(
      digits.data(), digits.data() + digits.size(), any(device), 16);
  return "cli-" + std::string(digits.data(), end);
}

[[nodiscard]] Result execute(const ParsedLine& line, const EnvLookup& env,
                             const std::string& correlation_id) {
  if (auto checked = check_args(line); !checked.has_value()) {
    return std::unexpected(std::move(checked.error()));
  }
  const auto& options = line.options;
  auto connection =
      resolve_connection({.unix_path = options.get("--unix"),
                          .url = options.get("--url"),
                          .token = options.get("--token"),
                          .token_file = options.get("--token-file"),
                          .ca_cert = options.get("--ca-cert"),
                          .profile = options.get("--profile")},
                         env);
  if (!connection.has_value()) {
    return std::unexpected(std::move(connection.error()));
  }
  const ApiClient client(*std::move(connection), correlation_id);
  return line.command->run({.client = client,
                            .options = options,
                            .args = line.args,
                            .correlation_id = correlation_id});
}

// The member key of an object, or the array entry for channel or port key.
[[nodiscard]] json* find_child(json& node, const std::string& key) {
  if (node.is_object()) {
    return node.contains(key) ? &node[key] : nullptr;
  }
  for (auto& item : node) {
    if (item.is_object() &&
        (item.value("channel", "") == key || item.value("port", "") == key)) {
      return &item;
    }
  }
  return nullptr;
}

}  // namespace

CliResult<void> apply_setting(json& config, std::string_view setting) {
  const auto eq = setting.find('=');
  if (eq == std::string_view::npos || eq == 0U) {
    return usage_error("--set needs PATH=VALUE, got '" + std::string(setting) +
                       "'");
  }
  const std::string path(setting.substr(0, eq));
  const auto last_dot = path.rfind('.');
  const std::string key = path.substr(last_dot + 1U);  // npos + 1 is 0.

  json* node = &config;
  if (last_dot != std::string::npos) {
    for (const auto part :
         std::string_view(path).substr(0, last_dot) | std::views::split('.')) {
      node = node == nullptr
                 ? nullptr
                 : find_child(*node, std::string(std::string_view(part)));
    }
  }
  if (node == nullptr || !node->is_object()) {
    return usage_error("--set: no setting '" + path +
                       "'. Run scope-cli config to see all settings");
  }

  // The daemon checks names, types and ranges.
  const std::string text(setting.substr(eq + 1U));
  auto value = json::parse(text, nullptr, false);
  if (value.is_null()) {
    node->erase(key);
  } else {
    (*node)[key] = value.is_discarded() ? json(text) : std::move(value);
  }
  return {};
}

int run(std::span<char* const> args, const EnvLookup& env, std::ostream& out,
        std::ostream& err) {
  // No option takes "--" as its value, so the first one is the end.
  const std::span<char* const> options(
      args.begin(), std::ranges::find(args, kEndOfOptions, [](const char* arg) {
        return std::string_view(arg);
      }));
  for (const std::string_view arg : options) {
    if (arg == "--help" || arg == "-h") {
      out << kUsage;
      return 0;
    }
    if (arg == "--version") {
      out << "scope-cli " SCOPED_VERSION "\n";
      return 0;
    }
  }
  const auto correlation_id = new_correlation_id();
  auto line = parse_line(args);
  const bool pretty =
      std::ranges::contains(options, std::string_view("--pretty"));
  auto result = line.has_value() ? execute(*line, env, correlation_id)
                                 : Result(std::unexpected(line.error()));
  if (!result.has_value()) {
    auto& body = result.error().body;
    if (!body.contains("correlation_id")) {
      body["correlation_id"] = correlation_id;
    }
    err << (pretty ? body.dump(2, ' ', false, json::error_handler_t::replace)
                   : dump_json_utf8_safe(body))
        << '\n';
    return static_cast<int>(result.error().exit_code);
  }
  out << (pretty ? json::parse(*result).dump(2) : *result) << '\n'
      << std::flush;
  if (!out) {
    err << "scope-cli: cannot write to stdout\n";
    return static_cast<int>(ExitCode::RequestFailed);
  }
  return 0;
}

}  // namespace ws::cli
