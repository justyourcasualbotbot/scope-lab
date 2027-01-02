#ifndef SCOPE_LAB_DETAILS_COMMON_PRINTABLE_TEXT_H_
#define SCOPE_LAB_DETAILS_COMMON_PRINTABLE_TEXT_H_

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace ws::details::common {

// Reads one character off text, which must not be empty. Nothing for bytes
// that are not valid UTF-8; text then stays as it is.
[[nodiscard]] constexpr std::optional<std::uint32_t> next_code_point(
    std::string_view& text) {
  const auto byte = [&text](std::size_t i) {
    return static_cast<std::uint32_t>(static_cast<unsigned char>(text[i]));
  };
  const std::uint32_t lead = byte(0);
  std::size_t length = 0;
  std::uint32_t value = 0;
  std::uint32_t smallest = 0;
  if (lead < 0x80U) {
    length = 1;
    value = lead;
  } else if ((lead & 0xE0U) == 0xC0U) {
    length = 2;
    value = lead & 0x1FU;
    smallest = 0x80U;
  } else if ((lead & 0xF0U) == 0xE0U) {
    length = 3;
    value = lead & 0x0FU;
    smallest = 0x800U;
  } else if ((lead & 0xF8U) == 0xF0U) {
    length = 4;
    value = lead & 0x07U;
    smallest = 0x10000U;
  }
  if (length == 0 || text.size() < length) {
    return std::nullopt;
  }
  for (std::size_t i = 1; i < length; ++i) {
    if ((byte(i) & 0xC0U) != 0x80U) {
      return std::nullopt;
    }
    value = (value << 6U) | (byte(i) & 0x3FU);
  }
  const bool surrogate = value >= 0xD800U && value <= 0xDFFFU;
  if (value < smallest || value > 0x10FFFFU || surrogate) {
    return std::nullopt;
  }
  text.remove_prefix(length);
  return value;
}

// Control characters, and those that break lines or turn the text around.
[[nodiscard]] constexpr bool is_control_character(std::uint32_t ch) noexcept {
  return ch < 0x20U || (ch >= 0x7FU && ch < 0xA0U) ||
         (ch >= 0x2028U && ch <= 0x202EU) || (ch >= 0x2066U && ch <= 0x2069U);
}

// For text from clients or files that goes to a log: each control character
// and each byte that is not valid UTF-8 becomes '?'.
[[nodiscard]] constexpr std::string printable_text(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  while (!text.empty()) {
    const std::string_view before = text;
    const auto ch = next_code_point(text);
    if (!ch.has_value()) {
      text.remove_prefix(1);
      out += '?';
    } else if (is_control_character(*ch)) {
      out += '?';
    } else {
      out += before.substr(0, before.size() - text.size());
    }
  }
  return out;
}

}  // namespace ws::details::common

#endif  // SCOPE_LAB_DETAILS_COMMON_PRINTABLE_TEXT_H_
