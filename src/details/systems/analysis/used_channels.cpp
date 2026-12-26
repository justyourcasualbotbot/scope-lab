#include "details/systems/analysis/used_channels.h"

#include <algorithm>
#include <cstdint>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ws::systems::analysis::detail {
namespace {

// The member `key` of `obj`, or null when either is missing.
[[nodiscard]] const nlohmann::json& member(const nlohmann::json& obj,
                                           const char* key) {
  static const nlohmann::json kNull;
  if (!obj.is_object()) {
    return kNull;
  }
  const auto it = obj.find(key);
  return it == obj.end() ? kNull : *it;
}

void add_name(std::vector<std::string>& names, std::string name) {
  if (!name.empty() && std::ranges::find(names, name) == names.end()) {
    names.push_back(std::move(name));
  }
}

void add_string(std::vector<std::string>& names, const nlohmann::json& value) {
  if (value.is_string()) {
    add_name(names, value.get<std::string>());
  }
}

}  // namespace

std::vector<std::string> used_channels(
    std::string_view params_json, std::string_view params_schema_json,
    const ws::systems::acquisition::SampleMetadata& metadata) {
  const auto params = nlohmann::json::parse(params_json, nullptr, false);
  const auto schema = nlohmann::json::parse(params_schema_json, nullptr, false);
  const nlohmann::json& properties = member(schema, "properties");

  std::vector<std::string> names;
  const nlohmann::json& channel = member(params, "channel");
  add_string(names, channel.is_null()
                        ? member(member(properties, "channel"), "default")
                        : channel);
  add_string(names, member(params, "reference_channel"));
  for (const auto& pin : member(params, "pins")) {
    if (pin.is_number_integer()) {
      add_name(names, "D" + std::to_string(pin.get<std::int64_t>()));
    }
  }
  if (names.empty() && !member(properties, "pins").is_null()) {
    for (const std::uint8_t port : metadata.enabled_digital_ports) {
      add_name(names,
               std::string(ws::systems::acquisition::digital_port_name(port)));
    }
  }
  return names;
}

}  // namespace ws::systems::analysis::detail
