#ifndef SCOPE_LAB_TESTS_SUPPORT_JSON_SCHEMA_CHECK_H_
#define SCOPE_LAB_TESTS_SUPPORT_JSON_SCHEMA_CHECK_H_

#include <algorithm>
#include <fstream>
#include <map>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>
#include <vector>

namespace scope_lab::test_support {

// Checks JSON values against the definitions in schemas/. Supports the Draft-07
// keywords those files use and throws on any other, so nothing is skipped
// silently.
class SchemaChecker {
 public:
  // Every violation, as "<json path>: <problem>".
  [[nodiscard]] std::vector<std::string> check(const nlohmann::json& value,
                                               const std::string& file,
                                               const std::string& definition) {
    problems_.clear();
    visit(value, resolve(file, "#/definitions/" + definition), file, "$");
    return problems_;
  }

 private:
  using json = nlohmann::json;

  const json& resolve(const std::string& file, const std::string& fragment) {
    auto it = files_.find(file);
    if (it == files_.end()) {
      it = files_.emplace(file, json::parse(std::ifstream("schemas/" + file)))
               .first;
    }
    return it->second.at(json::json_pointer(fragment.substr(1)));
  }

  static bool has_type(const json& value, const std::string& type) {
    if (type == "object") {
      return value.is_object();
    }
    if (type == "array") {
      return value.is_array();
    }
    if (type == "string") {
      return value.is_string();
    }
    if (type == "boolean") {
      return value.is_boolean();
    }
    if (type == "integer") {
      return value.is_number_integer();
    }
    if (type == "number") {
      return value.is_number();
    }
    throw std::logic_error("Unsupported schema type " + type);
  }

  void report(const std::string& path, const std::string& problem) {
    problems_.push_back(path + ": " + problem);
  }

  void visit(const json& value, const json& schema, const std::string& file,
             const std::string& path) {
    if (schema.contains("$ref")) {
      const auto ref = schema.at("$ref").get<std::string>();
      const auto hash = ref.find('#');
      std::string target = ref.substr(0, hash);
      target = target.empty() ? file : target.substr(target.rfind('/') + 1U);
      visit(value, resolve(target, ref.substr(hash)), target, path);
      return;
    }
    if (schema.contains("type") &&
        !has_type(value, schema.at("type").get<std::string>())) {
      report(path, "is not of type " + schema.at("type").dump());
      return;
    }
    for (const auto& [keyword, rule] : schema.items()) {
      apply(keyword, rule, value, schema, file, path);
    }
  }

  void apply(const std::string& keyword, const json& rule, const json& value,
             const json& schema, const std::string& file,
             const std::string& path) {
    bool ok = true;
    if (keyword == "required") {
      for (const auto& name : rule) {
        if (!value.contains(name.get<std::string>())) {
          report(path, "misses " + name.dump());
        }
      }
    } else if (keyword == "properties") {
      for (const auto& [name, member] : value.items()) {
        if (rule.contains(name)) {
          visit(member, rule.at(name), file, path + "." + name);
        }
      }
    } else if (keyword == "additionalProperties") {
      const auto known = schema.value("properties", json::object());
      for (const auto& [name, _] : value.items()) {
        if (rule == false && !known.contains(name)) {
          report(path, "has undocumented member " + name);
        }
      }
    } else if (keyword == "items") {
      for (std::size_t i = 0; i < value.size(); ++i) {
        visit(value.at(i), rule, file, path + "[" + std::to_string(i) + "]");
      }
    } else if (keyword == "enum") {
      ok = std::ranges::contains(rule, value);
    } else if (keyword == "pattern") {
      // The only pattern in schemas/. GCC's ASan build rejects <regex>.
      if (rule != "^[A-Za-z0-9._-]+$") {
        throw std::logic_error("Unsupported schema pattern " + rule.dump());
      }
      const auto& text = value.get_ref<const std::string&>();
      ok = !text.empty() && text.find_first_not_of(
                                "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrst"
                                "uvwxyz0123456789._-") == std::string::npos;
    } else if (keyword == "minimum") {
      ok = value >= rule;
    } else if (keyword == "maximum") {
      ok = value <= rule;
    } else if (keyword == "exclusiveMinimum") {
      ok = value > rule;
    } else if (keyword == "minLength") {
      ok = value.get<std::string>().size() >= rule.get<std::size_t>();
    } else if (keyword == "maxLength") {
      ok = value.get<std::string>().size() <= rule.get<std::size_t>();
    } else if (keyword != "type" && keyword != "title" &&
               keyword != "description") {
      throw std::logic_error("Unsupported schema keyword " + keyword);
    }
    if (!ok) {
      report(path, value.dump() + " breaks " + keyword + " " + rule.dump());
    }
  }

  std::map<std::string, json> files_;
  std::vector<std::string> problems_;
};

}  // namespace scope_lab::test_support

#endif  // SCOPE_LAB_TESTS_SUPPORT_JSON_SCHEMA_CHECK_H_
