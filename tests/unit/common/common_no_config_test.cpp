// Compile-time isolation guardrail: this target intentionally links ONLY
// nlohmann_json + Catch2 (NO ws::config, ws::error, or ws::bus). Any accidental
// #include <ws/config/...> in string_helpers.h or json_helpers.h will fail to
// compile immediately.

#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "details/common/json_helpers.h"
#include "details/common/string_helpers.h"

namespace {

using ws::details::common::parse_json_bool;
using ws::details::common::parse_json_int;
using ws::details::common::parse_json_non_empty_string_array;
using ws::details::common::trim_ascii;

static_assert(trim_ascii("").empty());
static_assert(trim_ascii(" \t\r\n").empty());
static_assert(trim_ascii(" \t hello \r\n ") == "hello");
static_assert(trim_ascii("abc") == "abc");

}  // namespace

TEST_CASE("trim_ascii handles empty, whitespace-only, and mixed inputs",
          "[common][string_helpers]") {
  CHECK(trim_ascii("").empty());
  CHECK(trim_ascii(" \t\r\n").empty());
  CHECK(trim_ascii("   \t\t\r\n\n  ").empty());

  CHECK(trim_ascii("plain") == "plain");
  CHECK(trim_ascii("  leading") == "leading");
  CHECK(trim_ascii("trailing\t\r\n") == "trailing");
  CHECK(trim_ascii(" \t inner  \t space \r\n ") == "inner  \t space");
  CHECK(trim_ascii("x") == "x");
}

TEST_CASE("parse_json_int validates signed 64-bit integer bounds strictly",
          "[common][json_helpers]") {
  CHECK(parse_json_int("0") == std::optional<std::int64_t>{0});
  CHECK(parse_json_int("42") == std::optional<std::int64_t>{42});
  CHECK(parse_json_int(" -17 ") == std::optional<std::int64_t>{-17});

  const std::string min_str =
      std::to_string(std::numeric_limits<std::int64_t>::min());
  const std::string max_str =
      std::to_string(std::numeric_limits<std::int64_t>::max());
  CHECK(parse_json_int(min_str) ==
        std::optional<std::int64_t>{std::numeric_limits<std::int64_t>::min()});
  CHECK(parse_json_int(max_str) ==
        std::optional<std::int64_t>{std::numeric_limits<std::int64_t>::max()});

  // Rejects booleans, floats, strings, objects, arrays, and null.
  CHECK_FALSE(parse_json_int("true").has_value());
  CHECK_FALSE(parse_json_int("false").has_value());
  CHECK_FALSE(parse_json_int("1.5").has_value());
  CHECK_FALSE(parse_json_int("1.0").has_value());
  CHECK_FALSE(parse_json_int("\"42\"").has_value());
  CHECK_FALSE(parse_json_int("null").has_value());
  CHECK_FALSE(parse_json_int("{}").has_value());
  CHECK_FALSE(parse_json_int("[1]").has_value());

  // Rejects overflow above INT64_MAX (including INT64_MAX + 1 and UINT64_MAX)
  // and underflow below INT64_MIN.
  CHECK_FALSE(parse_json_int("9223372036854775808").has_value());
  CHECK_FALSE(
      parse_json_int(std::to_string(std::numeric_limits<std::uint64_t>::max()))
          .has_value());
  CHECK_FALSE(parse_json_int("-9223372036854775809").has_value());

  // Rejects empty and malformed JSON without throwing.
  CHECK_FALSE(parse_json_int("").has_value());
  CHECK_FALSE(parse_json_int("   ").has_value());
  CHECK_FALSE(parse_json_int("42 trailing").has_value());
  CHECK_FALSE(parse_json_int("{bad").has_value());
}

TEST_CASE("parse_json_bool accepts only JSON booleans",
          "[common][json_helpers]") {
  CHECK(parse_json_bool("true") == std::optional<bool>{true});
  CHECK(parse_json_bool("false") == std::optional<bool>{false});
  CHECK(parse_json_bool(" \t true \n ") == std::optional<bool>{true});

  CHECK_FALSE(parse_json_bool("0").has_value());
  CHECK_FALSE(parse_json_bool("1").has_value());
  CHECK_FALSE(parse_json_bool("\"true\"").has_value());
  CHECK_FALSE(parse_json_bool("\"false\"").has_value());
  CHECK_FALSE(parse_json_bool("null").has_value());
  CHECK_FALSE(parse_json_bool("").has_value());
  CHECK_FALSE(parse_json_bool("tru").has_value());
}

TEST_CASE("parse_json_non_empty_string_array validates array and elements",
          "[common][json_helpers]") {
  // Valid non-empty array.
  const auto valid =
      parse_json_non_empty_string_array(R"(["basic_voltage","timing_edges"])");
  CHECK(valid ==
        std::optional<std::vector<std::string>>{
            std::vector<std::string>{"basic_voltage", "timing_edges"}});

  // Empty array is valid (matches analysis_system.cpp enabled_plugins: []).
  const auto empty_arr = parse_json_non_empty_string_array("[]");
  CHECK(empty_arr ==
        std::optional<std::vector<std::string>>{std::vector<std::string>{}});

  // Rejects arrays containing empty or whitespace-only strings.
  CHECK_FALSE(parse_json_non_empty_string_array(R"([""])").has_value());
  CHECK_FALSE(
      parse_json_non_empty_string_array(R"(["ok","   \t\n"])").has_value());

  // Rejects arrays containing non-string elements.
  CHECK_FALSE(parse_json_non_empty_string_array(R"(["ok",42])").has_value());
  CHECK_FALSE(parse_json_non_empty_string_array(R"(["ok",true])").has_value());
  CHECK_FALSE(parse_json_non_empty_string_array(R"(["ok",null])").has_value());
  CHECK_FALSE(parse_json_non_empty_string_array(R"([{}])").has_value());

  // Rejects non-array JSON and malformed JSON.
  CHECK_FALSE(parse_json_non_empty_string_array("{}").has_value());
  CHECK_FALSE(parse_json_non_empty_string_array("\"hello\"").has_value());
  CHECK_FALSE(parse_json_non_empty_string_array("123").has_value());
  CHECK_FALSE(parse_json_non_empty_string_array("null").has_value());
  CHECK_FALSE(parse_json_non_empty_string_array("").has_value());
  CHECK_FALSE(parse_json_non_empty_string_array("[\"unclosed").has_value());
}
