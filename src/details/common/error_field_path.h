#ifndef SCOPE_LAB_DETAILS_COMMON_ERROR_FIELD_PATH_H_
#define SCOPE_LAB_DETAILS_COMMON_ERROR_FIELD_PATH_H_

// Names the refused field of an AcquisitionConfig in an error of any domain.
// It travels as one entry of ws::Error::context, so it survives translation
// between domains as long as the context is passed on.

#include <ws/error/error.h>

#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace ws::details::common {

inline constexpr std::string_view kFieldPathPrefix = "field_path=";

// An empty path leaves the error as it is.
template <typename Code>
[[nodiscard]] ws::Error<Code> with_field_path(ws::Error<Code> error,
                                              std::string_view path) {
  if (!path.empty()) {
    error.context.push_back(std::string(kFieldPathPrefix) + std::string(path));
  }
  return error;
}

template <typename Code>
[[nodiscard]] std::optional<std::string> field_path_of(
    const ws::Error<Code>& error) {
  for (const std::string& entry : error.context) {
    if (entry.starts_with(kFieldPathPrefix)) {
      return entry.substr(kFieldPathPrefix.size());
    }
  }
  return std::nullopt;
}

}  // namespace ws::details::common

#endif  // SCOPE_LAB_DETAILS_COMMON_ERROR_FIELD_PATH_H_
