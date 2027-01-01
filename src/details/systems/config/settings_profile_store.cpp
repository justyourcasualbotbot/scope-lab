#include "details/systems/config/settings_profile_store.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "details/common/atomic_file.h"
#include "details/common/hardware_config_json.h"
#include "details/common/json_helpers.h"
#include "details/common/string_helpers.h"

namespace ws::systems::config::detail {

namespace {

using ws::details::common::trim_ascii;

constexpr std::uint64_t kFileVersion = 1;
// Far above 100 profiles; keeps a wrong file from being read into memory.
constexpr std::uintmax_t kMaxFileBytes = std::uintmax_t{4} << 20U;
constexpr int kMaxFilesAside = 1000;

[[nodiscard]] std::unexpected<SettingsProfileError> refuse(
    SettingsProfileErrorCode code, std::string message) {
  return std::unexpected(
      ws::make_error(code, std::move(message), std::string("config")));
}

[[nodiscard]] constexpr char lower_ascii(char ch) noexcept {
  return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : ch;
}

[[nodiscard]] std::string folded(std::string_view name) {
  std::string out(name);
  std::ranges::transform(out, out.begin(), lower_ascii);
  return out;
}

[[nodiscard]] bool same_name(std::string_view a, std::string_view b) {
  return std::ranges::equal(a, b, {}, lower_ascii, lower_ascii);
}

// Reads one character off text. Nothing for bytes that are not valid UTF-8.
[[nodiscard]] std::optional<std::uint32_t> next_code_point(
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

[[nodiscard]] SettingsProfileStoreResult<std::string> checked_name(
    std::string_view raw) {
  const std::string_view name = trim_ascii(raw);
  const auto invalid = [](std::string why) {
    return refuse(SettingsProfileErrorCode::SettingsProfileNameInvalid,
                  "The profile name " + std::move(why));
  };
  if (name.empty()) {
    return invalid("must not be empty");
  }
  std::size_t length = 0;
  for (std::string_view rest = name; !rest.empty(); ++length) {
    const auto ch = next_code_point(rest);
    if (!ch.has_value()) {
      return invalid("must be valid UTF-8");
    }
    if (*ch < 0x20U || (*ch >= 0x7FU && *ch < 0xA0U)) {
      return invalid("must not contain control characters");
    }
  }
  if (length > kMaxProfileNameLength) {
    return invalid("must not be longer than " +
                   std::to_string(kMaxProfileNameLength) + " characters");
  }
  return std::string(name);
}

[[nodiscard]] auto find_in(auto& profiles, std::string_view name) {
  return std::ranges::find_if(profiles, [name](const SettingsProfile& p) {
    return same_name(p.name, name);
  });
}

void sort_profiles(std::vector<SettingsProfile>& profiles) {
  std::ranges::sort(profiles, {}, [](const SettingsProfile& profile) {
    return std::pair(!profile.built_in, folded(profile.name));
  });
}

[[nodiscard]] SettingsProfileList only_default() {
  return {.active = std::string(kDefaultProfileName),
          .profiles = {
              {.name = std::string(kDefaultProfileName),
               .built_in = true,
               .config = ws::systems::hardware::default_acquisition_config()}}};
}

[[nodiscard]] std::string to_text(const SettingsProfileList& list) {
  auto profiles = nlohmann::json::array();
  for (const auto& profile : list.profiles) {
    if (!profile.built_in) {
      profiles.push_back(
          {{"name", profile.name},
           {"config",
            ws::details::common::acquisition_config_to_json(profile.config)}});
    }
  }
  const nlohmann::json doc{{"version", kFileVersion},
                           {"active", list.active},
                           {"profiles", std::move(profiles)}};
  return doc.dump(2) + "\n";
}

[[nodiscard]] std::optional<std::string> read_text(
    const std::filesystem::path& file) {
  std::error_code ec;
  const auto size = std::filesystem::file_size(file, ec);
  if (ec || size > kMaxFileBytes) {
    return std::nullopt;
  }
  std::ifstream in(file, std::ios::binary);
  std::string text{std::istreambuf_iterator<char>(in), {}};
  if (!in.is_open() || in.bad()) {
    return std::nullopt;
  }
  return text;
}

// The first free name for a file that is put aside.
[[nodiscard]] std::optional<std::filesystem::path> name_aside(
    const std::filesystem::path& file) {
  for (int i = 1; i <= kMaxFilesAside; ++i) {
    std::filesystem::path candidate =
        file.string() + ".broken-" + std::to_string(i);
    std::error_code ec;
    if (std::filesystem::symlink_status(candidate, ec).type() ==
        std::filesystem::file_type::not_found) {
      return candidate;
    }
  }
  return std::nullopt;
}

[[nodiscard]] std::expected<SettingsProfile, std::string> read_profile(
    const nlohmann::json& entry) {
  if (!entry.is_object() || !entry.contains("name") ||
      !entry.at("name").is_string()) {
    return std::unexpected("it has no name");
  }
  auto name = checked_name(entry.at("name").get_ref<const std::string&>());
  if (!name.has_value()) {
    return std::unexpected(name.error().message.value_or("bad name"));
  }
  auto config = ws::details::common::parse_acquisition_config(
      entry.value("config", nlohmann::json()),
      ws::details::common::ConfigJsonMode::Complete);
  if (!config.has_value()) {
    return std::unexpected("'" + *name + "': " + config.error().message);
  }
  return SettingsProfile{.name = *std::move(name),
                         .built_in = false,
                         .config = *std::move(config)};
}

}  // namespace

SettingsProfileStore::SettingsProfileStore()
    : list_(only_default()), stored_active_(list_.active) {}

void SettingsProfileStore::read_document(std::string_view text,
                                         std::vector<std::string>& problems) {
  const auto doc =
      nlohmann::json::parse(text.begin(), text.end(), nullptr, false);
  if (!doc.is_object() || !doc.contains("version") ||
      !doc.contains("profiles") || !doc.at("profiles").is_array()) {
    problems.emplace_back("it is not a settings profile file");
    return;
  }
  const auto version = ws::details::common::read_u64(doc.at("version"));
  if (version != kFileVersion) {
    problems.emplace_back(version > kFileVersion
                              ? "a newer version of scoped wrote it"
                              : "its version is unknown");
    return;
  }

  SettingsProfileList next = only_default();
  std::size_t position = 0;
  for (const auto& entry : doc.at("profiles")) {
    ++position;
    const std::string label =
        "profile " + std::to_string(position) + " was left out: ";
    auto profile = read_profile(entry);
    if (!profile.has_value()) {
      problems.push_back(label + profile.error());
    } else if (find_in(next.profiles, profile->name) != next.profiles.end()) {
      problems.push_back(label + "the name '" + profile->name +
                         "' is already taken");
    } else {
      next.profiles.push_back(*std::move(profile));
    }
  }
  sort_profiles(next.profiles);

  const auto active = doc.value("active", nlohmann::json());
  const auto found =
      active.is_string()
          ? find_in(next.profiles, active.get_ref<const std::string&>())
          : next.profiles.end();
  if (found == next.profiles.end()) {
    problems.emplace_back(
        "the active profile is missing, so Default is active");
  } else {
    next.active = found->name;
  }
  list_ = std::move(next);
  stored_active_ = list_.active;
}

std::vector<std::string> SettingsProfileStore::load(
    const std::filesystem::path& file) {
  file_ = file;
  list_ = only_default();
  stored_active_ = list_.active;
  keep_file_ = false;

  std::error_code ec;
  const auto type = std::filesystem::status(file_, ec).type();
  if (type == std::filesystem::file_type::not_found) {
    return {};
  }
  std::vector<std::string> problems;
  if (const auto text = read_text(file_); text.has_value()) {
    read_document(*text, problems);
  } else {
    problems.emplace_back("it cannot be read");
  }
  if (problems.empty()) {
    return {};
  }

  // Renamed rather than copied, which also works for a file without read
  // permission. What could be read is then written again.
  const auto aside = name_aside(file_);
  if (aside.has_value()) {
    std::filesystem::rename(file_, *aside, ec);
  }
  if (!aside.has_value() || ec) {
    keep_file_ = true;
    problems.emplace_back(
        "it could not be renamed, so changes cannot be saved");
    return problems;
  }
  problems.emplace_back("the old file is now " + aside->filename().string());
  if (list_.profiles.size() > 1U) {
    if (const auto written = commit(list_); !written.has_value()) {
      problems.emplace_back("the other profiles are not on disk: " +
                            written.error());
    }
  }
  return problems;
}

SettingsProfileStoreResult<SettingsProfile> SettingsProfileStore::find(
    std::string_view name) const {
  const auto checked = checked_name(name);
  if (!checked.has_value()) {
    return std::unexpected(checked.error());
  }
  const auto found = find_in(list_.profiles, *checked);
  if (found == list_.profiles.end()) {
    return refuse(SettingsProfileErrorCode::SettingsProfileNotFound,
                  "There is no profile '" + *checked + "'");
  }
  return *found;
}

SettingsProfileStoreResult<SettingsProfile>
SettingsProfileStore::find_changeable(std::string_view name) const {
  auto found = find(name);
  if (found.has_value() && found->built_in) {
    return refuse(SettingsProfileErrorCode::SettingsProfileBuiltIn,
                  "The profile 'Default' is built in and cannot be changed or "
                  "deleted");
  }
  return found;
}

SettingsProfileStoreResult<std::string> SettingsProfileStore::check_new(
    std::string_view name) const {
  auto checked = checked_name(name);
  if (!checked.has_value()) {
    return checked;
  }
  const auto existing = find_changeable(*checked);
  if (existing.has_value()) {
    return refuse(SettingsProfileErrorCode::SettingsProfileExists,
                  "There is already a profile '" + existing->name + "'");
  }
  if (existing.error().code !=
      SettingsProfileErrorCode::SettingsProfileNotFound) {
    return std::unexpected(existing.error());
  }
  if (list_.profiles.size() > kMaxSettingsProfiles) {
    return refuse(SettingsProfileErrorCode::SettingsProfileLimitReached,
                  "There are already " + std::to_string(kMaxSettingsProfiles) +
                      " profiles. Delete one first");
  }
  return checked;
}

SettingsProfileStore::WriteResult SettingsProfileStore::commit(
    SettingsProfileList next) {
  if (keep_file_) {
    return std::unexpected(
        "the old profile file is broken and could not be renamed");
  }
  const auto ec =
      ws::details::common::write_file_atomic(file_, to_text(next), 0600);
  if (ec) {
    return std::unexpected(ec.message());
  }
  list_ = std::move(next);
  stored_active_ = list_.active;
  return {};
}

SettingsProfileStore::WriteResult SettingsProfileStore::save(
    const std::string& name,
    const ws::systems::hardware::AcquisitionConfig& config) {
  SettingsProfileList next = list_;
  if (const auto it = find_in(next.profiles, name); it != next.profiles.end()) {
    it->config = config;
  } else {
    next.profiles.push_back(
        {.name = name, .built_in = false, .config = config});
    sort_profiles(next.profiles);
  }
  next.active = name;
  return commit(std::move(next));
}

SettingsProfileStore::WriteResult SettingsProfileStore::activate(
    const std::string& name) {
  if (name == list_.active && name == stored_active_) {
    return {};
  }
  SettingsProfileList next = list_;
  next.active = name;
  return commit(std::move(next));
}

SettingsProfileStore::WriteResult SettingsProfileStore::remove(
    const std::string& name) {
  SettingsProfileList next = list_;
  std::erase_if(next.profiles, [&name](const SettingsProfile& profile) {
    return profile.name == name;
  });
  if (next.active == name) {
    next.active = std::string(kDefaultProfileName);
  }
  return commit(std::move(next));
}

void SettingsProfileStore::fall_back_to_default() {
  list_.active = std::string(kDefaultProfileName);
}

}  // namespace ws::systems::config::detail
