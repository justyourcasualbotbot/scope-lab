// The settings profile file: names, limits, damaged files and failed writes.

#include "details/systems/config/settings_profile_store.h"

#include <sys/stat.h>
#include <unistd.h>

#include <catch2/catch_test_macros.hpp>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <vector>

#include "support/temp_dir.h"

namespace {

namespace hw = ws::systems::hardware;
using scope_lab::test_support::TempDir;
using ws::systems::config::SettingsProfileErrorCode;
using ws::systems::config::SettingsProfileList;
using ws::systems::config::detail::SettingsProfileStore;
using enum SettingsProfileErrorCode;

[[nodiscard]] hw::AcquisitionConfig with_samples(std::uint64_t samples) {
  auto config = hw::default_acquisition_config();
  config.num_samples = samples;
  config.sample_rate_hz = 1.0e6 / 3.0;  // Needs every digit to come back.
  config.trigger.digital_pin = 3;
  return config;
}

[[nodiscard]] std::vector<std::string> names(const SettingsProfileList& list) {
  std::vector<std::string> out;
  out.reserve(list.profiles.size());
  for (const auto& profile : list.profiles) {
    out.push_back(profile.name);
  }
  return out;
}

[[nodiscard]] std::string read(const std::filesystem::path& file) {
  std::ifstream in(file, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), {}};
}

[[nodiscard]] std::size_t count_files(const std::filesystem::path& dir) {
  return static_cast<std::size_t>(
      std::distance(std::filesystem::directory_iterator(dir), {}));
}

// A valid file with two profiles, "Alpha" and "Beta", of which Beta is active.
[[nodiscard]] nlohmann::json two_profiles(const std::filesystem::path& file) {
  SettingsProfileStore store;
  REQUIRE(store.load(file).empty());
  REQUIRE(store.save("Alpha", with_samples(1000)).has_value());
  REQUIRE(store.save("Beta", with_samples(2000)).has_value());
  auto doc = nlohmann::json::parse(read(file));
  std::filesystem::remove(file);
  return doc;
}

}  // namespace

TEST_CASE("Settings profiles come back from disk as they were saved",
          "[config][profiles]") {
  const TempDir dir;
  const auto file = dir.path() / "new/folder/profiles.json";
  SettingsProfileStore store;
  CHECK(store.load(file).empty());  // A missing file is normal.
  CHECK(!std::filesystem::exists(file.parent_path()));
  CHECK(names(store.list()) == std::vector<std::string>{"Default"});
  CHECK(store.list().active == "Default");
  CHECK(store.list().profiles.front().built_in);
  CHECK(store.list().profiles.front().config ==
        hw::default_acquisition_config());

  REQUIRE(store.save("zeta", with_samples(1)).has_value());
  REQUIRE(store.save("Bench 10x µ", with_samples(2)).has_value());
  REQUIRE(store.save("alpha", with_samples(3)).has_value());
  REQUIRE(store.activate("zeta").has_value());
  const std::vector<std::string> sorted{"Default", "alpha", "Bench 10x µ",
                                        "zeta"};
  CHECK(names(store.list()) == sorted);

  struct ::stat info{};
  REQUIRE(::stat(file.c_str(), &info) == 0);
  CHECK((info.st_mode & 0777U) == 0600U);
  CHECK(count_files(file.parent_path()) == 1);  // No temporary file is left.

  SettingsProfileStore again;
  CHECK(again.load(file).empty());
  CHECK(again.list() == store.list());

  REQUIRE(again.remove("alpha").has_value());
  CHECK(again.list().active == "zeta");
  REQUIRE(again.remove("zeta").has_value());
  CHECK(again.list().active == "Default");
  SettingsProfileStore last;
  CHECK(last.load(file).empty());
  CHECK(last.list() == again.list());
}

TEST_CASE("Settings profile names follow the rules", "[config][profiles]") {
  const TempDir dir;
  SettingsProfileStore store;
  REQUIRE(store.load(dir.path() / "p.json").empty());
  const auto code_for_new = [&store](std::string_view name) {
    const auto checked = store.check_new(name);
    REQUIRE(!checked.has_value());
    CHECK(!checked.error().message.value_or("").empty());
    return checked.error().code;
  };

  std::string longest;
  for (int i = 0; i < 64; ++i) {
    longest += "µ";  // Two bytes each: characters count, not bytes.
  }
  CHECK(store.check_new("  " + longest + "\t") == longest);
  for (const std::string_view bad :
       {"", "  \n", "a\nb", "a\x1b[31m", "a\x7f", "a\xc2\x85z", "\xff",
        "\xc0\xaf", "\xed\xa0\x80", "cut \xe2\x82", "\xf4\x90\x80\x80",
        // Line breaks and characters that turn the text around.
        "a\u2028b", "a\u202e", "\u2066a", "a\u2069b"}) {
    CAPTURE(nlohmann::json(std::string(bad))
                .dump(-1, ' ', true, nlohmann::json::error_handler_t::replace));
    CHECK(code_for_new(bad) == SettingsProfileNameInvalid);
  }
  CHECK(store.check_new("a\u2027\u202f\u2065\u206ab").has_value());
  CHECK(code_for_new(std::string_view("a\0b", 3)) ==
        SettingsProfileNameInvalid);
  CHECK(code_for_new(longest + "x") == SettingsProfileNameInvalid);

  REQUIRE(store.save("Bench", with_samples(5)).has_value());
  CHECK(code_for_new("bENCH ") == SettingsProfileExists);
  CHECK(store.find(" bench").value().name == "Bench");
  CHECK(store.find("bench2").error().code == SettingsProfileNotFound);
  CHECK(store.find("deFAULT").value().built_in);
  CHECK(code_for_new("DEFAULT") == SettingsProfileBuiltIn);
  CHECK(store.find_changeable("default").error().code ==
        SettingsProfileBuiltIn);

  for (int i = 1; i < 100; ++i) {
    REQUIRE(store.check_new("p" + std::to_string(i)).has_value());
    REQUIRE(store.save("p" + std::to_string(i), with_samples(5)).has_value());
  }
  CHECK(store.list().profiles.size() == 101);  // And Default.
  CHECK(code_for_new("one more") == SettingsProfileLimitReached);
  CHECK(store.find_changeable("p7").has_value());  // Changing still works.
}

TEST_CASE("A failed write leaves the settings profiles as they were",
          "[config][profiles]") {
  const TempDir dir;
  const auto folder = dir.path() / "data";
  const auto file = folder / "p.json";
  SettingsProfileStore store;
  REQUIRE(store.load(file).empty());
  REQUIRE(store.save("Alpha", with_samples(1)).has_value());
  const auto before = store.list();

  // Also fails for root, unlike a folder without write permission.
  std::filesystem::rename(folder, dir.path() / "moved");
  std::ofstream(folder) << "a file where the folder should be";
  const auto failed = store.save("Beta", with_samples(2));
  REQUIRE(!failed.has_value());
  CHECK(!failed.error().empty());
  CHECK(!store.activate("Default").has_value());
  CHECK(!store.remove("Alpha").has_value());
  CHECK(store.list() == before);

  std::filesystem::remove(folder);
  std::filesystem::rename(dir.path() / "moved", folder);
  CHECK(store.remove("Alpha").has_value());
}

TEST_CASE("An unusable settings profile file is kept under another name",
          "[config][profiles]") {
  const TempDir dir;
  const auto file = dir.path() / "p.json";
  auto newer = two_profiles(file);
  newer["version"] = 2;
  auto no_version = newer;
  no_version.erase("version");

  int kept = 0;
  for (const std::string& text :
       {std::string("{ not json"), std::string("[]"), std::string(),
        std::string(R"({"version":1,"profiles":{}})"), newer.dump(),
        no_version.dump()}) {
    CAPTURE(text);
    std::ofstream(file) << text;
    SettingsProfileStore store;
    CHECK(!store.load(file).empty());
    CHECK(names(store.list()) == std::vector<std::string>{"Default"});
    CHECK(!std::filesystem::exists(file));
    // Every one of them stays, none replaces another.
    CHECK(read(file.string() + ".broken-" + std::to_string(++kept)) == text);
  }
  // Something that is no file at all does not stop the daemon either.
  std::filesystem::create_directory(file);
  SettingsProfileStore store;
  CHECK(!store.load(file).empty());
  CHECK(store.save("Alpha", with_samples(1)).has_value());
}

TEST_CASE("A broken settings profile file that has to stay is not overwritten",
          "[config][profiles]") {
  if (::geteuid() == 0) {
    SKIP("root may rename files in every folder");
  }
  const TempDir dir;
  const auto folder = dir.path() / "locked";
  const auto file = folder / "p.json";
  std::filesystem::create_directory(folder);
  std::ofstream(file) << "{ broken";
  REQUIRE(::chmod(folder.c_str(), 0500) == 0);
  SettingsProfileStore store;
  CHECK(!store.load(file).empty());
  REQUIRE(::chmod(folder.c_str(), 0700) == 0);
  CHECK(!store.save("Alpha", with_samples(1)).has_value());
  // Default is active already, but the disk does not say so.
  CHECK(!store.activate("Default").has_value());
  CHECK(read(file) == "{ broken");
}

TEST_CASE("Profiles that did not get back on disk are written with any change",
          "[config][profiles]") {
  const TempDir dir;
  const auto file = dir.path() / "p.json";
  auto doc = two_profiles(file);
  doc["profiles"][0].erase("config");
  std::ofstream(file) << doc.dump();
  // In the way of the temporary file, so that only writing fails.
  const auto obstacle = file.string() + ".tmp";
  std::filesystem::create_directory(obstacle);
  SettingsProfileStore store;
  CHECK(!store.load(file).empty());
  CHECK(!std::filesystem::exists(file));
  REQUIRE(store.list().active == "Beta");

  CHECK(!store.activate("Beta").has_value());
  std::filesystem::remove(obstacle);
  REQUIRE(store.activate("Beta").has_value());
  SettingsProfileStore next;
  CHECK(next.load(file).empty());
  CHECK(next.list() == store.list());
}

TEST_CASE("One broken settings profile does not take the others away",
          "[config][profiles]") {
  const TempDir dir;
  const auto file = dir.path() / "p.json";
  const auto good = two_profiles(file);

  const auto load = [&file](const nlohmann::json& doc) {
    std::ofstream(file) << doc.dump();
    SettingsProfileStore store;
    const auto problems = store.load(file);
    CHECK(!problems.empty());
    // What is left is on disk again, so the next start finds nothing wrong.
    SettingsProfileStore next;
    CHECK(next.load(file).empty());
    CHECK(next.list() == store.list());
    return store.list();
  };

  auto doc = good;  // Alpha has a range that does not exist.
  doc["profiles"][0]["config"]["channels"][0]["range_mv"] = -1;
  auto list = load(doc);
  CHECK(names(list) == std::vector<std::string>{"Default", "Beta"});
  CHECK(list.active == "Beta");
  CHECK(read(file.string() + ".broken-1") == doc.dump());

  doc = good;  // Beta, the active one.
  doc["profiles"][1].erase("config");
  list = load(doc);
  CHECK(names(list) == std::vector<std::string>{"Default", "Alpha"});
  CHECK(list.active == "Default");

  for (const auto& name : {nlohmann::json("ALPHA"), nlohmann::json("default"),
                           nlohmann::json("a\nb"), nlohmann::json(7)}) {
    CAPTURE(name);
    doc = good;
    doc["profiles"][1]["name"] = name;
    CHECK(names(load(doc)) == std::vector<std::string>{"Default", "Alpha"});
  }
}

TEST_CASE("A refused settings profile stays the stored one until a change",
          "[config][profiles]") {
  const TempDir dir;
  const auto file = dir.path() / "p.json";
  SettingsProfileStore store;
  REQUIRE(store.load(file).empty());
  REQUIRE(store.save("Alpha", with_samples(1)).has_value());
  const auto text = read(file);

  store.fall_back_to_default();
  CHECK(store.list().active == "Default");
  CHECK(read(file) == text);
  // Choosing Default on purpose is a change, although it is active already.
  REQUIRE(store.activate("Default").has_value());
  SettingsProfileStore next;
  REQUIRE(next.load(file).empty());
  CHECK(next.list().active == "Default");
}
