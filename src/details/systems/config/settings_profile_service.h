#ifndef SCOPE_LAB_DETAILS_SYSTEMS_CONFIG_SETTINGS_PROFILE_SERVICE_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_CONFIG_SETTINGS_PROFILE_SERVICE_H_

#include <systems/config/config_types.h>
#include <systems/hardware/hardware_types.h>
#include <ws/bus/bus.h>

#include <chrono>
#include <expected>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "details/systems/config/settings_profile_store.h"

namespace ws::systems::config::detail {

// Answers the settings profile requests. Changes can wait for the oscilloscope,
// so they have a worker of their own, which also keeps them in order.
class SettingsProfileService {
 public:
  explicit SettingsProfileService(ws::Bus& bus) : bus_(bus) { publish_list(); }

  // Before start(). Problems go to the log and to problem().
  void load(const std::filesystem::path& file);

  // list_endpoint answers ListSettingsProfiles, which never waits.
  [[nodiscard]] ws::BusResult<void> start(
      const std::shared_ptr<ws::Endpoint>& list_endpoint);
  [[nodiscard]] ws::BusResult<void> stop();

  // Applies the profile that was active last. When the oscilloscope refuses
  // it, Default is active and problem() says why.
  void restore_active();

  // Why the profiles are not as the user left them, until the next change.
  [[nodiscard]] std::optional<std::string> problem() const;
  // Set when load() could keep nothing of the file, until the next change.
  [[nodiscard]] std::optional<SettingsProfileFileProblem> file_problem() const;

 private:
  using Deadline = std::chrono::steady_clock::time_point;
  using Holder = std::optional<std::string>;
  using AppliedResult =
      std::expected<ws::systems::hardware::HardwareConfigOperationResult,
                    SettingsProfileFailure>;

  [[nodiscard]] SettingsProfileResult use(const UseSettingsProfile& req,
                                          ws::CorrelationId correlation_id);
  [[nodiscard]] SettingsProfileResult save(const SaveSettingsProfile& req,
                                           ws::CorrelationId correlation_id);
  [[nodiscard]] SettingsProfileResult remove(const DeleteSettingsProfile& req,
                                             ws::CorrelationId correlation_id);

  [[nodiscard]] AppliedResult apply(
      ws::systems::hardware::ApplyHardwareConfig command) const;
  // The active settings, if holder_id may change something now.
  [[nodiscard]] AppliedResult check_lock(const Holder& holder_id,
                                         Deadline not_after) const;

  [[nodiscard]] SettingsProfileResult finish(
      ws::systems::hardware::HardwareConfigOperationResult active,
      ws::CorrelationId correlation_id);
  void publish_list();
  void report(std::string_view text);

  ws::Bus& bus_;
  std::shared_ptr<ws::Endpoint> endpoint_;
  std::vector<ws::RegistrationHandle> handles_;

  std::mutex change_mutex_;  // Held for a whole change, disk included.
  SettingsProfileStore store_;

  mutable std::mutex view_mutex_;  // Never held while waiting.
  SettingsProfileList view_;
  std::optional<std::string> problem_;
  std::optional<SettingsProfileFileProblem> file_problem_;
};

}  // namespace ws::systems::config::detail

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_CONFIG_SETTINGS_PROFILE_SERVICE_H_
