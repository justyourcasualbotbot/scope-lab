#ifndef SCOPE_LAB_DETAILS_SYSTEMS_CONFIG_SETTINGS_PROFILE_STORE_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_CONFIG_SETTINGS_PROFILE_STORE_H_

#include <systems/config/config_types.h>
#include <systems/hardware/hardware_types.h>

#include <cstddef>
#include <expected>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace ws::systems::config::detail {

inline constexpr std::string_view kDefaultProfileName = "Default";
inline constexpr std::size_t kMaxProfileNameLength = 64;  // Characters.
inline constexpr std::size_t kMaxSettingsProfiles = 100;  // Without Default.

// The settings profiles and the file that keeps them. It never touches the
// oscilloscope. A change that cannot be written leaves the profiles as they
// were. Not thread-safe.
class SettingsProfileStore {
 public:
  // The reason why the file could not be written, for people.
  using WriteResult = std::expected<void, std::string>;

  SettingsProfileStore();

  // Reads the file and returns what was wrong with it, one text per problem.
  // A missing file is no problem. Whatever cannot be used stays on disk under
  // another name.
  [[nodiscard]] std::vector<std::string> load(
      const std::filesystem::path& file);

  // Default first, then by name.
  [[nodiscard]] const SettingsProfileList& list() const noexcept {
    return list_;
  }

  // Ignores the case of ASCII letters and blanks around the name.
  [[nodiscard]] SettingsProfileStoreResult<SettingsProfile> find(
      std::string_view name) const;
  // The same for a profile that is to be changed or deleted.
  [[nodiscard]] SettingsProfileStoreResult<SettingsProfile> find_changeable(
      std::string_view name) const;
  // The name under which save() may store a new profile.
  [[nodiscard]] SettingsProfileStoreResult<std::string> check_new(
      std::string_view name) const;

  // Adds or replaces a profile and makes it the active one. Like the two
  // below, it takes a name from one of the checks above.
  [[nodiscard]] WriteResult save(
      const std::string& name,
      const ws::systems::hardware::AcquisitionConfig& config);
  // Success always means that the disk holds the profiles as list() has them.
  [[nodiscard]] WriteResult activate(const std::string& name);
  // Default becomes active when the active profile goes.
  [[nodiscard]] WriteResult remove(const std::string& name);

  // For a stored profile that the oscilloscope refuses. The file keeps it as
  // the active one until the next change.
  void fall_back_to_default();

 private:
  [[nodiscard]] WriteResult commit(SettingsProfileList next);
  void read_document(std::string_view text, std::vector<std::string>& problems);

  std::filesystem::path file_;
  SettingsProfileList list_;
  bool on_disk_ = true;     // The next start would find the same as list_.
  bool keep_file_ = false;  // It could not be put aside: do not overwrite it.
};

}  // namespace ws::systems::config::detail

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_CONFIG_SETTINGS_PROFILE_STORE_H_
