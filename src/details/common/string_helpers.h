#ifndef SCOPE_LAB_DETAILS_COMMON_STRING_HELPERS_H_
#define SCOPE_LAB_DETAILS_COMMON_STRING_HELPERS_H_

#include <string_view>

namespace ws::details::common {

[[nodiscard]] constexpr bool is_ascii_whitespace(char ch) noexcept {
  return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}

[[nodiscard]] constexpr std::string_view trim_ascii(
    std::string_view sv) noexcept {
  while (!sv.empty() && is_ascii_whitespace(sv.front())) {
    sv.remove_prefix(1);
  }
  while (!sv.empty() && is_ascii_whitespace(sv.back())) {
    sv.remove_suffix(1);
  }
  return sv;
}

}  // namespace ws::details::common

#endif  // SCOPE_LAB_DETAILS_COMMON_STRING_HELPERS_H_
