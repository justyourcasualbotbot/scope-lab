#ifndef SCOPE_LAB_TESTS_SUPPORT_INSTALLED_CONFIG_H_
#define SCOPE_LAB_TESTS_SUPPORT_INSTALLED_CONFIG_H_

#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <string>
#include <system_error>

namespace scope_lab::test_support {

// A private copy of config/ with an ephemeral port, its own socket and no
// portmap script, laid out like an installed <root>/config.
class InstalledConfig {
 public:
  InstalledConfig() {
    std::string tmpl =
        (std::filesystem::temp_directory_path() / "scoped_app_XXXXXX").string();
    REQUIRE(::mkdtemp(tmpl.data()) != nullptr);
    root_ = tmpl;
    // The caller's environment must not decide the outcome.
    ::unsetenv("SCOPED_DATA_DIR");
    ::unsetenv("SCOPED_API_TOKEN");
    std::filesystem::copy("config", root_ / "config",
                          std::filesystem::copy_options::recursive);
    set("transport", "http_port", 0);
    set("transport", "uds_path", socket().string());
    set("acquisition", "max_samples_per_capture", 65536);
  }
  ~InstalledConfig() {
    std::error_code ec;
    std::filesystem::remove_all(root_, ec);
  }
  InstalledConfig(const InstalledConfig&) = delete;
  InstalledConfig& operator=(const InstalledConfig&) = delete;
  InstalledConfig(InstalledConfig&&) = delete;
  InstalledConfig& operator=(InstalledConfig&&) = delete;

  template <typename T>
  void set(const std::string& system, const std::string& key, const T& value) {
    const auto path = root_ / "config/systems" / (system + ".json");
    auto doc = nlohmann::json::parse(std::ifstream(path));
    doc["values"][key] = value;
    std::ofstream(path) << doc.dump(2);
  }

  [[nodiscard]] const std::filesystem::path& root() const { return root_; }
  [[nodiscard]] std::filesystem::path socket() const {
    return root_ / "s.sock";
  }
  [[nodiscard]] std::filesystem::path config_dir() const {
    return root_ / "config";
  }

 private:
  std::filesystem::path root_;
};

}  // namespace scope_lab::test_support

#endif  // SCOPE_LAB_TESTS_SUPPORT_INSTALLED_CONFIG_H_
