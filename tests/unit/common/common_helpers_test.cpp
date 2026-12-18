#include <unistd.h>
#include <ws/config/config_loader.h>

#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "details/common/config_helpers.h"

namespace {

using ws::details::common::extract_error_field_path;
using ws::details::common::extract_tier1_values;
using ws::details::common::load_merged_system_config;
using ws::details::common::parse_json_object_string;

class TempDir {
 public:
  TempDir() {
    std::string tmpl = (std::filesystem::temp_directory_path() /
                        "scope_lab_common_helpers_XXXXXX")
                           .string();
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    char* created = ::mkdtemp(buf.data());
    REQUIRE(created != nullptr);
    path_ = std::filesystem::path(created);
  }

  ~TempDir() {
    std::error_code ec;
    std::filesystem::remove_all(path_, ec);
  }

  TempDir(const TempDir&) = delete;
  TempDir& operator=(const TempDir&) = delete;

  [[nodiscard]] std::filesystem::path write_file(
      const std::filesystem::path& rel_path, std::string_view content) const {
    const auto full = path_ / rel_path;
    std::filesystem::create_directories(full.parent_path());
    std::ofstream out(full, std::ios::out | std::ios::binary | std::ios::trunc);
    REQUIRE(out.is_open());
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    out.flush();
    REQUIRE(out.good());
    return full;
  }

 private:
  std::filesystem::path path_;
};

}  // namespace

TEST_CASE("parse_json_object_string handles empty, valid, and invalid inputs",
          "[common][config_helpers]") {
  const auto empty_res = parse_json_object_string("", "test:empty");
  REQUIRE(empty_res.has_value());
  CHECK(empty_res->is_object());
  CHECK(empty_res->empty());

  const auto ws_res = parse_json_object_string(" \t\r\n ", "test:ws");
  REQUIRE(ws_res.has_value());
  CHECK(ws_res->is_object());
  CHECK(ws_res->empty());

  const auto obj_res =
      parse_json_object_string(R"( { "port": 20700, "ok": true } )", "test:ok");
  REQUIRE(obj_res.has_value());
  CHECK(obj_res->at("port").get<std::int64_t>() == 20700);
  CHECK(obj_res->at("ok").get<bool>());

  // Non-object JSON values fail with TypeMismatch and preserve source.
  const auto arr_res = parse_json_object_string("[1, 2]", "test:array");
  REQUIRE(!arr_res.has_value());
  CHECK(arr_res.error().code == ws::ConfigErrorCode::TypeMismatch);
  CHECK(arr_res.error().source == std::optional<std::string>{"test:array"});

  const auto prim_res = parse_json_object_string("42", "test:primitive");
  REQUIRE(!prim_res.has_value());
  CHECK(prim_res.error().code == ws::ConfigErrorCode::TypeMismatch);
  CHECK(prim_res.error().source ==
        std::optional<std::string>{"test:primitive"});

  // Malformed JSON fails with ParseError and preserves source.
  const auto bad_res = parse_json_object_string("{broken", "test:bad");
  REQUIRE(!bad_res.has_value());
  CHECK(bad_res.error().code == ws::ConfigErrorCode::ParseError);
  CHECK(bad_res.error().source == std::optional<std::string>{"test:bad"});
}

TEST_CASE("extract_tier1_values extracts values section or flat object",
          "[common][config_helpers]") {
  const nlohmann::json wrapped = {
      {"schema_version", 1},
      {"values", {{"timeout_ms", 5000}}},
  };
  const auto wrapped_res = extract_tier1_values(wrapped, "test:wrapped");
  REQUIRE(wrapped_res.has_value());
  CHECK(wrapped_res->at("timeout_ms").get<std::int64_t>() == 5000);

  const nlohmann::json flat = {{"timeout_ms", 2500}};
  const auto flat_res = extract_tier1_values(flat, "test:flat");
  REQUIRE(flat_res.has_value());
  CHECK(flat_res->at("timeout_ms").get<std::int64_t>() == 2500);

  // Non-object root fails with TypeMismatch.
  const auto bad_root =
      extract_tier1_values(nlohmann::json::array({1, 2}), "test:root");
  REQUIRE(!bad_root.has_value());
  CHECK(bad_root.error().code == ws::ConfigErrorCode::TypeMismatch);
  CHECK(bad_root.error().source == std::optional<std::string>{"test:root"});

  // Non-object "values" field fails with TypeMismatch.
  const nlohmann::json bad_values_doc = {{"values", "not-an-object"}};
  const auto bad_values = extract_tier1_values(bad_values_doc, "test:values");
  REQUIRE(!bad_values.has_value());
  CHECK(bad_values.error().code == ws::ConfigErrorCode::TypeMismatch);
  CHECK(bad_values.error().source == std::optional<std::string>{"test:values"});
}

TEST_CASE(
    "load_merged_system_config merges Tier-1, overrides, and user overrides",
    "[common][config_helpers]") {
  ws::ConfigSchema schema;
  schema.add_field(ws::FieldSpec{
      .key = "limit",
      .type = ws::ValueType::Int,
      .default_value = 100,
      .user_whitelisted = true,
      .requires_restart = false,
  });
  schema.add_field(ws::FieldSpec{
      .key = "internal_flag",
      .type = ws::ValueType::Bool,
      .default_value = false,
      .user_whitelisted = false,
      .requires_restart = true,
  });

  TempDir tmp;
  const auto cfg_path = tmp.write_file(
      "sys.json", R"({"values":{"limit":200,"internal_flag":false}})");

  // Tier-1 override + whitelisted user override apply cleanly.
  const auto merged = load_merged_system_config(
      schema, cfg_path, "demo", R"({"internal_flag":true})", R"({"limit":50})");
  REQUIRE(merged.has_value());
  const auto limit_val = merged->get_int("limit");
  REQUIRE(limit_val.has_value());
  CHECK(*limit_val == 50);
  const auto flag_val = merged->get_bool("internal_flag");
  REQUIRE(flag_val.has_value());
  CHECK(*flag_val);

  // Non-whitelisted user override fails loud with NotWhitelisted.
  const auto denied = load_merged_system_config(schema, cfg_path, "demo", "",
                                                R"({"internal_flag":true})");
  REQUIRE(!denied.has_value());
  CHECK(denied.error().code == ws::ConfigErrorCode::NotWhitelisted);
  CHECK(extract_error_field_path("demo", denied.error()) ==
        "demo.internal_flag");

  // Malformed tier1_overrides_json fails with ParseError and tagged source.
  const auto bad_tier1 =
      load_merged_system_config(schema, cfg_path, "demo", "{bad", "");
  REQUIRE(!bad_tier1.has_value());
  CHECK(bad_tier1.error().code == ws::ConfigErrorCode::ParseError);
  CHECK(bad_tier1.error().source ==
        std::optional<std::string>{"tier1:overrides:demo"});
}

TEST_CASE("extract_error_field_path extracts quoted key or falls back",
          "[common][config_helpers]") {
  const auto with_key =
      ws::make_error(ws::ConfigErrorCode::NotWhitelisted,
                     std::string("User override denied for key 'max_samples'"),
                     std::string("tier3:user:acquisition"));
  CHECK(extract_error_field_path("acquisition", with_key) ==
        "acquisition.max_samples");

  const auto without_key =
      ws::make_error(ws::ConfigErrorCode::ParseError,
                     std::string("Malformed JSON payload"), std::string("src"));
  CHECK(extract_error_field_path("acquisition", without_key) == "acquisition");
}
