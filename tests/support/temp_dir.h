#ifndef SCOPE_LAB_TESTS_SUPPORT_TEMP_DIR_H_
#define SCOPE_LAB_TESTS_SUPPORT_TEMP_DIR_H_

#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <system_error>

namespace scope_lab::test_support {

// An empty folder that is removed again.
class TempDir {
 public:
  TempDir() {
    std::string tmpl =
        (std::filesystem::temp_directory_path() / "scope_lab_XXXXXX").string();
    REQUIRE(::mkdtemp(tmpl.data()) != nullptr);
    path_ = tmpl;
  }
  ~TempDir() {
    std::error_code ec;
    std::filesystem::remove_all(path_, ec);
  }
  TempDir(const TempDir&) = delete;
  TempDir& operator=(const TempDir&) = delete;
  TempDir(TempDir&&) = delete;
  TempDir& operator=(TempDir&&) = delete;

  [[nodiscard]] const std::filesystem::path& path() const { return path_; }

 private:
  std::filesystem::path path_;
};

}  // namespace scope_lab::test_support

#endif  // SCOPE_LAB_TESTS_SUPPORT_TEMP_DIR_H_
