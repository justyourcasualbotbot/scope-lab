#include "details/systems/config/settings_profile_service.h"

#include <chrono>
#include <expected>
#include <filesystem>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

#include "details/common/printable_text.h"

namespace ws::systems::config::detail {

namespace {

namespace hw = ws::systems::hardware;
using std::chrono::steady_clock;

// How long a driver that started in time may take.
constexpr std::chrono::milliseconds kHardwareReplyMargin{2000};
constexpr std::chrono::milliseconds kStatusTimeout{2000};
constexpr std::chrono::milliseconds kRestoreTimeout{5000};
constexpr std::size_t kQueueCapacity = 16;

[[nodiscard]] ws::CommandOptions from_config() {
  return {.target = {}, .correlation_id = {}, .source = "config"};
}

[[nodiscard]] std::unexpected<SettingsProfileFailure> not_saved(
    std::string message) {
  return std::unexpected(SettingsProfileFailure(
      ws::make_error(SettingsProfileErrorCode::SettingsProfileNotSaved,
                     std::move(message), std::string("config"))));
}

[[nodiscard]] std::unexpected<SettingsProfileFailure> too_late() {
  return std::unexpected(SettingsProfileFailure(
      ws::make_error(ws::BusErrorCode::Timeout,
                     std::string("Waited too long for another change"),
                     std::string("config"))));
}

[[nodiscard]] std::string describe(const SettingsProfileFailure& failure) {
  return std::visit(
      [](const auto& error) {
        return error.message.value_or("no reason given") + " (" +
               std::string(to_string(error.code)) + ")";
      },
      failure);
}

}  // namespace

void SettingsProfileService::load(const std::filesystem::path& file) {
  std::scoped_lock lock(change_mutex_);
  {
    std::scoped_lock view_lock(view_mutex_);
    problem_.reset();
    file_problem_.reset();
  }
  std::string text;
  for (const auto& problem : store_.load(file)) {
    text += (text.empty() ? "" : "; ") + problem;
  }
  if (!text.empty()) {
    report("Problem with the settings profiles in " + file.string() + ": " +
           text);
    // With some profiles left, not all of it was lost.
    if (store_.list().profiles.size() == 1U) {
      const auto now = std::chrono::system_clock::now().time_since_epoch();
      std::scoped_lock view_lock(view_mutex_);
      file_problem_ = SettingsProfileFileProblem{
          .message = problem_.value_or(""),
          .read_at_ns = static_cast<std::uint64_t>(
              std::chrono::duration_cast<std::chrono::nanoseconds>(now)
                  .count())};
    }
  }
  publish_list();
}

ws::BusResult<void> SettingsProfileService::start(
    const std::shared_ptr<ws::Endpoint>& list_endpoint) {
  auto endpoint = bus_.create_endpoint(ws::EndpointConfig{
      .name = "config.profiles",
      .queue_capacity = kQueueCapacity,
      .overflow_policy = ws::OverflowPolicy::Reject,
  });
  if (!endpoint.has_value()) {
    return std::unexpected(std::move(endpoint.error()));
  }
  endpoint_ = *std::move(endpoint);

  const auto add =
      [this](
          ws::BusResult<ws::RegistrationHandle> handle) -> ws::BusResult<void> {
    if (!handle.has_value()) {
      return std::unexpected(std::move(handle.error()));
    }
    handles_.push_back(*std::move(handle));
    return {};
  };
  auto started =
      add(bus_.register_request_handler<ListSettingsProfiles>(
              list_endpoint,
              [this](const ListSettingsProfiles&) -> SettingsProfileList {
                std::scoped_lock lock(view_mutex_);
                return view_;
              }))
          .and_then([&]() {
            return add(bus_.register_request_handler<UseSettingsProfile>(
                endpoint_,
                [this](const UseSettingsProfile& req, ws::CorrelationId corr)
                    -> SettingsProfileResult { return use(req, corr); }));
          })
          .and_then([&]() {
            return add(bus_.register_request_handler<SaveSettingsProfile>(
                endpoint_,
                [this](const SaveSettingsProfile& req, ws::CorrelationId corr)
                    -> SettingsProfileResult { return save(req, corr); }));
          })
          .and_then([&]() {
            return add(bus_.register_request_handler<DeleteSettingsProfile>(
                endpoint_,
                [this](const DeleteSettingsProfile& req, ws::CorrelationId corr)
                    -> SettingsProfileResult { return remove(req, corr); }));
          })
          .and_then([&]() { return endpoint_->start_worker(); });
  if (!started.has_value()) {
    (void)stop().has_value();  // The first error is the one worth reporting.
  }
  return started;
}

ws::BusResult<void> SettingsProfileService::stop() {
  handles_.clear();
  if (endpoint_ == nullptr) {
    return {};
  }
  const auto drained = std::exchange(endpoint_, nullptr)->stop_and_drain();
  if (!drained.has_value()) {
    return std::unexpected(drained.error());
  }
  return {};
}

void SettingsProfileService::restore_active() {
  std::scoped_lock lock(change_mutex_);
  const auto active = store_.find(store_.list().active);
  if (!active.has_value() || active->built_in) {
    return;  // The oscilloscope starts with the settings of Default.
  }
  const auto applied =
      apply({.config = active->config,
             .not_after = steady_clock::now() + kRestoreTimeout});
  if (applied.has_value()) {
    return;
  }
  // A driver that failed half-way may have kept some of the settings, and one
  // that did not answer in time may still have applied all of them. This also
  // ends the error state that a refusal left behind.
  const auto fallback =
      apply({.config = hw::default_acquisition_config(),
             .not_after = steady_clock::now() + kRestoreTimeout});
  store_.fall_back_to_default();
  publish_list();
  report("The oscilloscope did not accept the settings profile '" +
         active->name +
         "', so Default is active: " + describe(applied.error()));
  if (!fallback.has_value()) {
    report("The oscilloscope did not accept the settings of Default either: " +
           describe(fallback.error()));
  }
}

std::optional<std::string> SettingsProfileService::problem() const {
  std::scoped_lock lock(view_mutex_);
  return problem_;
}

std::optional<SettingsProfileFileProblem> SettingsProfileService::file_problem()
    const {
  std::scoped_lock lock(view_mutex_);
  return file_problem_;
}

SettingsProfileResult SettingsProfileService::use(
    const UseSettingsProfile& req, ws::CorrelationId correlation_id) {
  std::scoped_lock lock(change_mutex_);
  const auto profile = store_.find(req.name);
  if (!profile.has_value()) {
    return std::unexpected(SettingsProfileFailure(profile.error()));
  }
  auto applied = apply({.config = profile->config,
                        .holder_id = req.holder_id,
                        .not_after = req.not_after});
  if (!applied.has_value()) {
    return std::unexpected(std::move(applied.error()));
  }
  if (const auto stored = store_.activate(profile->name); !stored.has_value()) {
    const auto& active = store_.list().active;
    return not_saved(
        "The settings of '" + profile->name + "' are active now, but " +
        (active == profile->name
             ? "the profiles could not be saved on disk: "
             : "'" + active +
                   "' stays the active profile, because the change could not "
                   "be saved on disk: ") +
        stored.error());
  }
  return finish(*std::move(applied), correlation_id);
}

SettingsProfileResult SettingsProfileService::save(
    const SaveSettingsProfile& req, ws::CorrelationId correlation_id) {
  std::scoped_lock lock(change_mutex_);
  const auto name =
      req.create
          ? store_.check_new(req.name)
          : store_.find_changeable(req.name).transform(
                [](const SettingsProfile& profile) { return profile.name; });
  if (!name.has_value()) {
    return std::unexpected(SettingsProfileFailure(name.error()));
  }
  auto applied =
      apply({.config = req.config,
             .expected_config_revision = req.expected_config_revision,
             .holder_id = req.holder_id,
             .not_after = req.not_after});
  if (!applied.has_value()) {
    return std::unexpected(std::move(applied.error()));
  }
  if (const auto stored = store_.save(*name, applied->config);
      !stored.has_value()) {
    return not_saved("The settings are active now, but the profile '" + *name +
                     "' could not be saved on disk: " + stored.error());
  }
  return finish(*std::move(applied), correlation_id);
}

SettingsProfileResult SettingsProfileService::remove(
    const DeleteSettingsProfile& req, ws::CorrelationId correlation_id) {
  std::scoped_lock lock(change_mutex_);
  const auto profile = store_.find_changeable(req.name);
  if (!profile.has_value()) {
    return std::unexpected(SettingsProfileFailure(profile.error()));
  }
  const bool was_active = profile->name == store_.list().active;
  auto active = was_active ? apply({.config = hw::default_acquisition_config(),
                                    .holder_id = req.holder_id,
                                    .not_after = req.not_after})
                           : check_lock(req.holder_id, req.not_after);
  if (!active.has_value()) {
    return std::unexpected(std::move(active.error()));
  }
  if (const auto stored = store_.remove(profile->name); !stored.has_value()) {
    return not_saved(
        (was_active ? "The settings of Default are active now, but the profile "
                    : "The profile ") +
        ("'" + profile->name + "' could not be deleted on disk: ") +
        stored.error());
  }
  return finish(*std::move(active), correlation_id);
}

SettingsProfileService::AppliedResult SettingsProfileService::apply(
    hw::ApplyHardwareConfig command) const {
  const Deadline not_after = command.not_after.value_or(steady_clock::now());
  const auto wait = std::chrono::ceil<std::chrono::milliseconds>(
      not_after - steady_clock::now());
  if (wait.count() <= 0) {
    return too_late();
  }
  auto reply =
      bus_.send_request<hw::HardwareResult<hw::HardwareConfigOperationResult>>(
          std::move(command), from_config(), wait + kHardwareReplyMargin);
  if (!reply.has_value()) {
    return std::unexpected(SettingsProfileFailure(std::move(reply.error())));
  }
  if (!reply->has_value()) {
    if (reply->error().code == hw::HardwareErrorCode::QueueFull &&
        steady_clock::now() >= not_after) {
      return too_late();
    }
    return std::unexpected(SettingsProfileFailure(std::move(reply->error())));
  }
  return **std::move(reply);
}

SettingsProfileService::AppliedResult SettingsProfileService::check_lock(
    const Holder& holder_id, Deadline not_after) const {
  if (steady_clock::now() >= not_after) {
    return too_late();
  }
  auto status = bus_.send_request<hw::HardwareStatusSnapshot>(
      hw::GetHardwareStatus{}, from_config(), kStatusTimeout);
  if (!status.has_value()) {
    return std::unexpected(SettingsProfileFailure(std::move(status.error())));
  }
  if (status->lease.mode == hw::ControlMode::Manual) {
    if (!holder_id.has_value() || holder_id != status->lease.holder_id) {
      return std::unexpected(SettingsProfileFailure(ws::make_error(
          hw::HardwareErrorCode::ManualLockActive,
          "Manual control is held by '" +
              status->lease.holder_id.value_or("unknown") +
              "'. Wait, or ask the holder to end it. Only an administrator "
              "may take it away: 'scope-cli lock release-admin'",
          std::string("hardware.lease_lock"))));  // As from the hardware.
    }
    // A change by the holder extends the lock, here as with every other one.
    auto renewed =
        bus_.send_request<hw::HardwareResult<hw::LeaseOperationResult>>(
            hw::AcquireLease{.holder_id = *holder_id, .renew_only = true},
            from_config(), kStatusTimeout);
    if (!renewed.has_value()) {
      return std::unexpected(
          SettingsProfileFailure(std::move(renewed.error())));
    }
    // The lock changed hands or ended after the look at it.
    if (!renewed->has_value()) {
      return std::unexpected(
          SettingsProfileFailure(std::move(renewed->error())));
    }
  }
  return hw::HardwareConfigOperationResult{
      .config_revision = status->config_revision,
      .applied = false,
      .dry_run = false,
      .config = std::move(status->active_config),
      .warnings = {}};
}

SettingsProfileResult SettingsProfileService::finish(
    hw::HardwareConfigOperationResult active,
    ws::CorrelationId correlation_id) {
  publish_list();
  {
    std::scoped_lock lock(view_mutex_);
    problem_.reset();
    file_problem_.reset();
  }
  (void)bus_
      .publish(SettingsProfilesChanged{.active = store_.list().active},
               ws::MessageContext{.correlation_id = correlation_id,
                                  .source = "config"})
      .has_value();
  return SettingsProfileChange{.list = store_.list(),
                               .config = std::move(active.config),
                               .config_revision = active.config_revision};
}

void SettingsProfileService::publish_list() {
  std::scoped_lock lock(view_mutex_);
  view_ = store_.list();
}

void SettingsProfileService::report(std::string_view text) {
  // Parts of it can come from a damaged file.
  std::string problem = ws::details::common::printable_text(text);
  std::cerr << "[config] " + problem + "\n";
  std::scoped_lock lock(view_mutex_);
  // A refused profile does not hide that the file was broken as well.
  problem_ =
      problem_.has_value() ? *problem_ + "; " + problem : std::move(problem);
}

}  // namespace ws::systems::config::detail
