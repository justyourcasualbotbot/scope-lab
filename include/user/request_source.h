#ifndef SCOPE_LAB_USER_REQUEST_SOURCE_H_
#define SCOPE_LAB_USER_REQUEST_SOURCE_H_

#include <cstdint>
#include <optional>
#include <string_view>

namespace ws {

// Who made a request, as declared by the client (schemas/common.schema.json
// RequestSource). A label only, never used for access control.
enum class RequestSource : std::uint8_t {
  Ui,
  Agent,
};

[[nodiscard]] constexpr std::string_view to_string(
    RequestSource source) noexcept {
  switch (source) {
    case RequestSource::Ui:
      return "ui";
    case RequestSource::Agent:
      return "agent";
  }
  return "unknown";
}

[[nodiscard]] constexpr std::optional<RequestSource> parse_request_source(
    std::string_view source) noexcept {
  if (source == "ui") {
    return RequestSource::Ui;
  }
  if (source == "agent") {
    return RequestSource::Agent;
  }
  return std::nullopt;
}

}  // namespace ws

#endif  // SCOPE_LAB_USER_REQUEST_SOURCE_H_
