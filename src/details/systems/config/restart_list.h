#ifndef SCOPE_LAB_DETAILS_SYSTEMS_CONFIG_RESTART_LIST_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_CONFIG_RESTART_LIST_H_

#include <systems/config/config_types.h>

#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ws::systems::config::detail {

// The settings that need a restart. A reload compares each file with what runs,
// so its result replaces all that was known about that system, and a system
// whose file is refused keeps its entry. Not thread-safe.
class RestartList {
 public:
  void set(const std::string& system, std::vector<ConfigFieldDiff> diffs) {
    diffs_[system] = std::move(diffs);
  }

  void clear() {
    diffs_.clear();
    announced_.clear();
  }

  [[nodiscard]] std::vector<std::string> fields() const {
    std::vector<std::string> out;
    for (const auto& [system, diffs] : diffs_) {
      for (const auto& diff : diffs) {
        out.push_back(system + "." + diff.field_path);
      }
    }
    return out;
  }

  // The event to send when the fields are not those of the last one.
  [[nodiscard]] std::optional<ConfigRequiresRestart> take_change() {
    auto now = fields();
    if (now == announced_) {
      return std::nullopt;
    }
    announced_ = std::move(now);
    ConfigRequiresRestart event{
        .target = ConfigTarget::System, .fields = announced_, .diffs = {}};
    for (const auto& [system, diffs] : diffs_) {
      event.diffs.insert(event.diffs.end(), diffs.begin(), diffs.end());
    }
    return event;
  }

 private:
  std::map<std::string, std::vector<ConfigFieldDiff>> diffs_;
  std::vector<std::string> announced_;
};

}  // namespace ws::systems::config::detail

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_CONFIG_RESTART_LIST_H_
