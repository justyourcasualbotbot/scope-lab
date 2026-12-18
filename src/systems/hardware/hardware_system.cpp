#include <systems/config/config_types.h>
#include <systems/hardware/hardware_system.h>
#include <ws/config/config_loader.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "details/systems/hardware/device_profile.h"
#include "details/systems/hardware/hardware_worker.h"
#include "details/systems/hardware/ioscilloscope.h"
#include "details/systems/hardware/lease_lock.h"
#include "details/systems/hardware/mock_driver.h"

namespace ws::systems::hardware {
namespace {

constexpr std::string_view kSystemName = "hardware";
constexpr std::string_view kSystemVersion = "0.1.0";
constexpr std::size_t kControlEndpointCapacity = 64;
constexpr std::size_t kPreviewEndpointCapacity = 4;

constexpr std::int64_t kMinTimeoutDefaultMs = 100;
constexpr std::int64_t kMaxTimeoutDefaultMs = 60000;
constexpr std::int64_t kMinTimeoutMaxMs = 1000;
constexpr std::int64_t kMaxTimeoutMaxMs = 300000;
constexpr std::int64_t kMinIdleTimeoutS = 1;
constexpr std::int64_t kMaxIdleTimeoutS = 86400;
constexpr std::int64_t kMinWsGraceS = 1;
constexpr std::int64_t kMaxWsGraceS = 300;
constexpr std::int64_t kMinPreviewFps = 1;
constexpr std::int64_t kMaxPreviewFps = 60;

[[nodiscard]] HardwareError make_hw_error(HardwareErrorCode code,
                                          std::string message) {
  return ws::make_error(code, std::move(message), std::string(kSystemName));
}

[[nodiscard]] std::string_view trim_ascii(std::string_view sv) noexcept {
  while (!sv.empty() &&
         std::isspace(static_cast<unsigned char>(sv.front())) != 0) {
    sv.remove_prefix(1);
  }
  while (!sv.empty() &&
         std::isspace(static_cast<unsigned char>(sv.back())) != 0) {
    sv.remove_suffix(1);
  }
  return sv;
}

[[nodiscard]] ws::ConfigResult<nlohmann::json> parse_json_object_string(
    std::string_view text, std::string_view source) {
  const std::string_view trimmed = trim_ascii(text);
  if (trimmed.empty()) {
    return nlohmann::json::object();
  }
  try {
    nlohmann::json parsed = nlohmann::json::parse(trimmed);
    if (!parsed.is_object()) {
      return ws::unexpected_error(
          ws::ConfigErrorCode::TypeMismatch,
          "Hardware override payload must be a JSON object",
          std::string(source));
    }
    return parsed;
  } catch (const nlohmann::json::exception& ex) {
    return ws::unexpected_error(
        ws::ConfigErrorCode::ParseError,
        std::string("Failed to parse hardware overrides JSON: ") + ex.what(),
        std::string(source));
  }
}

[[nodiscard]] ws::ConfigResult<nlohmann::json> extract_tier1_values(
    const nlohmann::json& doc, std::string_view source) {
  if (!doc.is_object()) {
    return ws::unexpected_error(ws::ConfigErrorCode::TypeMismatch,
                                "Hardware config root must be a JSON object",
                                std::string(source));
  }
  if (const auto it = doc.find("values"); it != doc.end()) {
    if (!it->is_object()) {
      return ws::unexpected_error(
          ws::ConfigErrorCode::TypeMismatch,
          "Hardware config 'values' section must be a JSON object",
          std::string(source));
    }
    return *it;
  }
  return doc;
}

[[nodiscard]] ws::ConfigResult<ws::Config> load_merged_hardware_config(
    const ws::ConfigSchema& schema, const std::filesystem::path& config_path,
    std::string_view tier1_overrides_json,
    std::string_view user_overrides_json) {
  auto doc_res = ws::load_json(config_path);
  if (!doc_res.has_value()) {
    return std::unexpected(std::move(doc_res.error()));
  }
  auto values_res = extract_tier1_values(*doc_res, config_path.string());
  if (!values_res.has_value()) {
    return std::unexpected(std::move(values_res.error()));
  }
  auto tier1_obj_res = parse_json_object_string(tier1_overrides_json,
                                                "tier1:overrides:hardware");
  if (!tier1_obj_res.has_value()) {
    return std::unexpected(std::move(tier1_obj_res.error()));
  }
  const nlohmann::json merged_tier1 =
      tier1_obj_res->empty() ? *values_res
                             : ws::deep_merge(*values_res, *tier1_obj_res);

  auto user_obj_res =
      parse_json_object_string(user_overrides_json, "tier3:user:hardware");
  if (!user_obj_res.has_value()) {
    return std::unexpected(std::move(user_obj_res.error()));
  }
  std::optional<nlohmann::json> user_opt = std::nullopt;
  if (!user_obj_res->empty()) {
    user_opt = std::optional<nlohmann::json>{std::in_place, *user_obj_res};
  }
  return ws::load_from_json(
      schema, std::optional<nlohmann::json>{std::in_place, merged_tier1},
      user_opt);
}

[[nodiscard]] std::optional<std::string> validate_driver(
    const nlohmann::json& val) {
  const auto& s = val.get_ref<const std::string&>();
  if (s == "mock" || s == "pico") {
    return std::nullopt;
  }
  return std::string("driver must be 'mock' or 'pico'");
}

[[nodiscard]] std::optional<std::string> validate_non_empty_string(
    const nlohmann::json& val) {
  if (!val.get_ref<const std::string&>().empty()) {
    return std::nullopt;
  }
  return std::string("value must not be empty");
}

[[nodiscard]] std::optional<std::string> validate_int_range(
    const nlohmann::json& val, std::int64_t min_val, std::int64_t max_val,
    std::string_view name) {
  const auto n = val.get<std::int64_t>();
  if (n >= min_val && n <= max_val) {
    return std::nullopt;
  }
  return std::string(name) + " must be between " + std::to_string(min_val) +
         " and " + std::to_string(max_val);
}

[[nodiscard]] ws::ConfigSchema make_hardware_schema() {
  ws::ConfigSchema schema;
  schema.add_field(ws::FieldSpec{
      .key = "driver",
      .type = ws::ValueType::String,
      .default_value = "mock",
      .user_whitelisted = true,
      .requires_restart = true,
      .validator = &validate_driver,
  });
  schema.add_field(ws::FieldSpec{
      .key = "mock_profile",
      .type = ws::ValueType::String,
      .default_value = "5444DMSO",
      .user_whitelisted = true,
      .requires_restart = true,
      .validator = &validate_non_empty_string,
  });
  schema.add_field(ws::FieldSpec{
      .key = "profiles_dir",
      .type = ws::ValueType::String,
      .default_value = "config/profiles",
      .user_whitelisted = false,
      .requires_restart = true,
      .validator = &validate_non_empty_string,
  });
  schema.add_field(ws::FieldSpec{
      .key = "capture_timeout_default_ms",
      .type = ws::ValueType::Int,
      .default_value = 5000,
      .user_whitelisted = true,
      .requires_restart = false,
      .validator =
          [](const nlohmann::json& val) {
            return validate_int_range(val, kMinTimeoutDefaultMs,
                                      kMaxTimeoutDefaultMs,
                                      "capture_timeout_default_ms");
          },
  });
  schema.add_field(ws::FieldSpec{
      .key = "capture_timeout_max_ms",
      .type = ws::ValueType::Int,
      .default_value = 60000,
      .user_whitelisted = false,
      .requires_restart = false,
      .validator =
          [](const nlohmann::json& val) {
            return validate_int_range(val, kMinTimeoutMaxMs, kMaxTimeoutMaxMs,
                                      "capture_timeout_max_ms");
          },
  });
  schema.add_field(ws::FieldSpec{
      .key = "manual_lock_idle_timeout_s",
      .type = ws::ValueType::Int,
      .default_value = 300,
      .user_whitelisted = true,
      .requires_restart = false,
      .validator =
          [](const nlohmann::json& val) {
            return validate_int_range(val, kMinIdleTimeoutS, kMaxIdleTimeoutS,
                                      "manual_lock_idle_timeout_s");
          },
  });
  schema.add_field(ws::FieldSpec{
      .key = "ws_disconnect_grace_s",
      .type = ws::ValueType::Int,
      .default_value = 15,
      .user_whitelisted = false,
      .requires_restart = false,
      .validator =
          [](const nlohmann::json& val) {
            return validate_int_range(val, kMinWsGraceS, kMaxWsGraceS,
                                      "ws_disconnect_grace_s");
          },
  });
  schema.add_field(ws::FieldSpec{
      .key = "preview_target_fps",
      .type = ws::ValueType::Int,
      .default_value = 30,
      .user_whitelisted = true,
      .requires_restart = false,
      .validator =
          [](const nlohmann::json& val) {
            return validate_int_range(val, kMinPreviewFps, kMaxPreviewFps,
                                      "preview_target_fps");
          },
  });
  return schema;
}

[[nodiscard]] HardwareSystemSettings extract_settings(const ws::Config& cfg) {
  HardwareSystemSettings out;
  if (const auto v = cfg.get_string("driver"); v.has_value()) {
    out.driver = (*v == "pico") ? DriverKind::Pico : DriverKind::Mock;
  }
  if (const auto v = cfg.get_string("mock_profile"); v.has_value()) {
    out.mock_profile = *v;
  }
  if (const auto v = cfg.get_string("profiles_dir"); v.has_value()) {
    out.profiles_dir = *v;
  }
  if (const auto v = cfg.get_int("capture_timeout_default_ms"); v.has_value()) {
    out.capture_timeout_default_ms = static_cast<std::uint32_t>(*v);
  }
  if (const auto v = cfg.get_int("capture_timeout_max_ms"); v.has_value()) {
    out.capture_timeout_max_ms = static_cast<std::uint32_t>(*v);
  }
  if (const auto v = cfg.get_int("manual_lock_idle_timeout_s"); v.has_value()) {
    out.manual_lock_idle_timeout_s = static_cast<std::uint32_t>(*v);
  }
  if (const auto v = cfg.get_int("ws_disconnect_grace_s"); v.has_value()) {
    out.ws_disconnect_grace_s = static_cast<std::uint32_t>(*v);
  }
  if (const auto v = cfg.get_int("preview_target_fps"); v.has_value()) {
    out.preview_target_fps = static_cast<std::uint32_t>(*v);
  }
  return out;
}

[[nodiscard]] std::filesystem::path infer_project_root_from_system_config(
    const std::filesystem::path& config_path) {
  const auto systems_dir = config_path.parent_path();
  if (systems_dir.filename() == "systems") {
    const auto config_dir = systems_dir.parent_path();
    if (config_dir.filename() == "config") {
      return config_dir.parent_path();
    }
  }
  return {};
}

[[nodiscard]] std::filesystem::path resolve_profiles_dir(
    const std::filesystem::path& config_path,
    const std::string& raw_profiles_dir) {
  const std::filesystem::path target(raw_profiles_dir);
  if (target.empty() || target.is_absolute()) {
    return target.lexically_normal();
  }

  std::error_code ec;
  const auto project_root = infer_project_root_from_system_config(config_path);
  if (!project_root.empty()) {
    const auto candidate = (project_root / target).lexically_normal();
    if (std::filesystem::exists(candidate, ec)) {
      return candidate;
    }
  }
  if (const auto config_dir = config_path.parent_path(); !config_dir.empty()) {
    const auto candidate = (config_dir / target).lexically_normal();
    if (std::filesystem::exists(candidate, ec)) {
      return candidate;
    }
  }
  if (std::filesystem::exists(target, ec)) {
    return target.lexically_normal();
  }
  if (!project_root.empty()) {
    return (project_root / target).lexically_normal();
  }
  return target.lexically_normal();
}

void discard_stop_drain(const std::shared_ptr<ws::Endpoint>& endpoint) {
  if (!endpoint) {
    return;
  }
  const auto res = endpoint->stop_and_drain();
  if (!res.has_value()) {
    (void)res.error().code;
  }
}

[[nodiscard]] std::string extract_error_field_path(
    std::string_view system_name, const ws::ConfigError& error) {
  if (error.message.has_value()) {
    constexpr std::string_view kKeyPrefix = "key '";
    const auto pos = error.message->find(kKeyPrefix);
    if (pos != std::string::npos) {
      const auto start = pos + kKeyPrefix.size();
      const auto end = error.message->find('\'', start);
      if (end != std::string::npos && end > start) {
        std::string path(system_name);
        path.push_back('.');
        path.append(error.message->substr(start, end - start));
        return path;
      }
    }
  }
  return std::string(system_name);
}

[[nodiscard]] std::optional<std::int64_t> parse_json_int(
    std::string_view raw_json) {
  try {
    const nlohmann::json parsed = nlohmann::json::parse(raw_json);
    if (parsed.is_number_integer()) {
      return parsed.get<std::int64_t>();
    }
  } catch (const nlohmann::json::exception&) {
    return std::nullopt;
  }
  return std::nullopt;
}

struct HotConfigRejection {
  std::string field_path;
  std::string reason;
};

[[nodiscard]] std::optional<HotConfigRejection> apply_hot_config_diff_item(
    const ws::systems::config::ConfigFieldDiff& diff,
    HardwareSystemSettings& next, bool& changed) {
  if (diff.requires_restart) {
    return std::nullopt;
  }

  auto make_reject = [&](std::string reason) -> HotConfigRejection {
    return HotConfigRejection{
        .field_path = std::string(kSystemName) + "." + diff.field_path,
        .reason = std::move(reason),
    };
  };

  auto apply_bounded =
      [&](std::uint32_t& dst, std::int64_t min_val,
          std::int64_t max_val) -> std::optional<HotConfigRejection> {
    const auto parsed = parse_json_int(diff.new_value_json);
    if (!parsed.has_value()) {
      return make_reject(diff.field_path + " must be an integer");
    }
    if (*parsed < min_val || *parsed > max_val) {
      return make_reject(diff.field_path + " must be between " +
                         std::to_string(min_val) + " and " +
                         std::to_string(max_val));
    }
    dst = static_cast<std::uint32_t>(*parsed);
    changed = true;
    return std::nullopt;
  };

  if (diff.field_path == "capture_timeout_default_ms") {
    return apply_bounded(next.capture_timeout_default_ms, kMinTimeoutDefaultMs,
                         kMaxTimeoutDefaultMs);
  }
  if (diff.field_path == "capture_timeout_max_ms") {
    return apply_bounded(next.capture_timeout_max_ms, kMinTimeoutMaxMs,
                         kMaxTimeoutMaxMs);
  }
  if (diff.field_path == "manual_lock_idle_timeout_s") {
    return apply_bounded(next.manual_lock_idle_timeout_s, kMinIdleTimeoutS,
                         kMaxIdleTimeoutS);
  }
  if (diff.field_path == "ws_disconnect_grace_s") {
    return apply_bounded(next.ws_disconnect_grace_s, kMinWsGraceS,
                         kMaxWsGraceS);
  }
  if (diff.field_path == "preview_target_fps") {
    return apply_bounded(next.preview_target_fps, kMinPreviewFps,
                         kMaxPreviewFps);
  }
  return make_reject("Unsupported hot-reload field '" + diff.field_path + "'");
}

[[nodiscard]] ws::systems::HealthStatus compute_running_health(
    const DeviceCapabilities& caps,
    const std::optional<HardwareError>& profile_err) {
  if (caps.profile_matched) {
    return ws::systems::HealthStatus{
        .state = ws::systems::Health::Healthy,
        .detail = std::nullopt,
    };
  }
  if (profile_err.has_value()) {
    return ws::systems::HealthStatus{
        .state = ws::systems::Health::Degraded,
        .detail = format_hardware_error(*profile_err),
    };
  }
  return ws::systems::HealthStatus{
      .state = ws::systems::Health::Degraded,
      .detail = "Device profile not matched for variant '" + caps.variant + "'",
  };
}

}  // namespace

struct HardwareSystem::Impl {
  Impl(ws::Bus& bus_ref, HardwareSystemOptions opts)
      : bus(bus_ref),
        options(std::move(opts)),
        schema(make_hardware_schema()) {}

  ~Impl() {
    const auto res = stop_impl();
    if (!res.has_value()) {
      (void)res.error().code;
    }
  }

  template <typename EventT>
  void publish_event(EventT event, ws::CorrelationId correlation_id =
                                       ws::kNoCorrelationId) const {
    if (bus.is_stopped()) {
      return;
    }
    const ws::MessageContext ctx{
        .correlation_id = correlation_id,
        .source = std::string(kSystemName),
    };
    const auto res = bus.publish(std::move(event), ctx);
    if (!res.has_value()) {
      (void)res.error().code;
    }
  }

  void maybe_publish_expiry(
      const detail::LeaseExpiryResult& expiry,
      ws::CorrelationId correlation_id = ws::kNoCorrelationId) const {
    if (expiry.expired) {
      publish_event(
          LeaseChanged{
              .lease = expiry.status,
              .reason = expiry.reason,
          },
          correlation_id);
    }
  }

  void check_lease_expiry_and_publish() const {
    std::shared_ptr<detail::LeaseLock> lock_ref;
    {
      std::scoped_lock lk(state_mutex);
      if (!started || stopping) {
        return;
      }
      lock_ref = lease_lock;
    }
    if (lock_ref) {
      const auto expiry = lock_ref->evaluate_expiry();
      maybe_publish_expiry(expiry);
    }
  }

  [[nodiscard]] HardwareStatusChanged build_status_changed_locked(
      HardwareState state,
      std::optional<std::string> detail_msg = std::nullopt) const {
    return HardwareStatusChanged{
        .state = state,
        .driver_kind = capabilities.driver_kind,
        .profile_id = capabilities.profile_id,
        .variant = capabilities.variant,
        .profile_matched = capabilities.profile_matched,
        .config_revision = config_revision,
        .detail = std::move(detail_msg),
    };
  }

  void handle_worker_state_change(HardwareState new_state,
                                  std::optional<std::string> detail_msg) {
    std::optional<HardwareStatusChanged> ev;
    {
      std::scoped_lock lk(state_mutex);
      if (started && !stopping) {
        ev = build_status_changed_locked(new_state, std::move(detail_msg));
      }
    }
    if (ev.has_value()) {
      publish_event(std::move(*ev));
    }
  }

  void handle_preview_frame(std::uint64_t sequence,
                            const CapturedBlockMetadata& metadata) {
    std::uint64_t rev = 0;
    {
      std::scoped_lock lk(state_mutex);
      if (!started || stopping) {
        return;
      }
      rev = config_revision;
    }
    publish_event(PreviewFrameReady{
        .sequence = sequence,
        .config_revision = rev,
        .metadata = metadata,
    });
  }

  [[nodiscard]] HardwareStatusSnapshot build_status_snapshot(
      ws::CorrelationId correlation_id = ws::kNoCorrelationId) const {
    std::shared_ptr<detail::LeaseLock> lock_ref;
    std::shared_ptr<detail::HardwareWorker> worker_ref;
    HardwareStatusSnapshot snap;
    {
      std::scoped_lock lk(state_mutex);
      lock_ref = lease_lock;
      worker_ref = worker;
      snap.driver_kind = capabilities.driver_kind;
      snap.profile_id = capabilities.profile_id;
      snap.variant = capabilities.variant;
      snap.profile_matched = capabilities.profile_matched;
      snap.config_revision = config_revision;
      snap.active_config = active_config;
      snap.last_error = last_error;
    }

    detail::LeaseExpiryResult expiry;
    if (lock_ref) {
      snap.lease = lock_ref->status(&expiry);
    }
    maybe_publish_expiry(expiry, correlation_id);

    snap.state = worker_ref ? worker_ref->state() : HardwareState::Disconnected;
    return snap;
  }

  [[nodiscard]] HardwareResult<HardwareConfigOperationResult>
  handle_validate_config(const ValidateHardwareConfig& req) const {
    DeviceCapabilities caps;
    std::uint64_t rev = 0;
    {
      std::scoped_lock lk(state_mutex);
      caps = capabilities;
      rev = config_revision;
    }

    if (req.expected_config_revision.has_value() &&
        *req.expected_config_revision != rev) {
      return std::unexpected(
          make_hw_error(HardwareErrorCode::ConfigRevisionMismatch,
                        "Expected config_revision " +
                            std::to_string(*req.expected_config_revision) +
                            " but active is " + std::to_string(rev)));
    }

    auto validated =
        detail::validate_config_against_capabilities(req.config, caps);
    if (!validated.has_value()) {
      return std::unexpected(std::move(validated.error()));
    }

    return HardwareConfigOperationResult{
        .config_revision = rev,
        .applied = false,
        .dry_run = true,
        .config = std::move(*validated),
        .warnings = {},
    };
  }

  [[nodiscard]] HardwareResult<HardwareConfigOperationResult>
  handle_apply_config(const ApplyHardwareConfig& req,
                      ws::CorrelationId correlation_id) {
    std::shared_ptr<detail::LeaseLock> lock_ref;
    std::shared_ptr<detail::HardwareWorker> worker_ref;
    std::uint64_t current_rev = 0;
    {
      std::scoped_lock lk(state_mutex);
      lock_ref = lease_lock;
      worker_ref = worker;
      current_rev = config_revision;
    }

    if (!worker_ref || worker_ref->is_released()) {
      return std::unexpected(
          make_hw_error(HardwareErrorCode::HardwareReleased,
                        "Hardware is released; call AcquireHardware first"));
    }

    detail::LeaseExpiryResult expiry;
    const std::optional<std::string_view> holder_sv =
        req.holder_id.has_value()
            ? std::optional<std::string_view>(*req.holder_id)
            : std::nullopt;
    auto allowed = lock_ref->check_write_allowed(holder_sv, &expiry);
    maybe_publish_expiry(expiry, correlation_id);
    if (!allowed.has_value()) {
      return std::unexpected(std::move(allowed.error()));
    }

    if (req.expected_config_revision.has_value() &&
        *req.expected_config_revision != current_rev) {
      return std::unexpected(
          make_hw_error(HardwareErrorCode::ConfigRevisionMismatch,
                        "Expected config_revision " +
                            std::to_string(*req.expected_config_revision) +
                            " but active is " + std::to_string(current_rev)));
    }

    auto apply_res = worker_ref->apply_config(req.config);
    if (!apply_res.has_value()) {
      record_recoverable_error(apply_res.error());
      return std::unexpected(std::move(apply_res.error()));
    }

    std::uint64_t new_rev = 0;
    HardwareStatusChanged status_ev;
    {
      std::scoped_lock lk(state_mutex);
      active_config = *apply_res;
      ++config_revision;
      new_rev = config_revision;
      last_error.reset();
      health = compute_running_health(capabilities, profile_load_error);
      status_ev = build_status_changed_locked(worker_ref->state());
    }

    publish_event(
        HardwareConfigApplied{
            .config_revision = new_rev,
            .config = *apply_res,
        },
        correlation_id);
    publish_event(std::move(status_ev), correlation_id);

    return HardwareConfigOperationResult{
        .config_revision = new_rev,
        .applied = true,
        .dry_run = false,
        .config = std::move(*apply_res),
        .warnings = {},
    };
  }

  [[nodiscard]] HardwareResult<CapturedBlockMetadata>
  handle_execute_block_capture(const ExecuteBlockCapture& req,
                               ws::CorrelationId correlation_id) {
    std::shared_ptr<detail::LeaseLock> lock_ref;
    std::shared_ptr<detail::HardwareWorker> worker_ref;
    HardwareSystemSettings cur_settings;
    std::uint64_t current_rev = 0;
    {
      std::scoped_lock lk(state_mutex);
      lock_ref = lease_lock;
      worker_ref = worker;
      cur_settings = settings;
      current_rev = config_revision;
    }

    auto fail =
        [&](HardwareError err) -> HardwareResult<CapturedBlockMetadata> {
      publish_event(
          BlockCaptureFailed{
              .request_id = req.request_id,
              .error = err,
          },
          correlation_id);
      return std::unexpected(std::move(err));
    };

    if (!worker_ref || worker_ref->is_released()) {
      return fail(
          make_hw_error(HardwareErrorCode::HardwareReleased,
                        "Hardware is released; call AcquireHardware first"));
    }

    detail::LeaseExpiryResult expiry;
    const std::optional<std::string_view> holder_sv =
        req.holder_id.has_value()
            ? std::optional<std::string_view>(*req.holder_id)
            : std::nullopt;
    auto allowed = lock_ref->check_write_allowed(holder_sv, &expiry);
    maybe_publish_expiry(expiry, correlation_id);
    if (!allowed.has_value()) {
      return fail(std::move(allowed.error()));
    }

    if (req.expected_config_revision.has_value() &&
        *req.expected_config_revision != current_rev) {
      return fail(
          make_hw_error(HardwareErrorCode::ConfigRevisionMismatch,
                        "Expected config_revision " +
                            std::to_string(*req.expected_config_revision) +
                            " but active is " + std::to_string(current_rev)));
    }

    const std::uint32_t effective_timeout =
        req.timeout_ms.value_or(cur_settings.capture_timeout_default_ms);
    if (effective_timeout == 0 ||
        effective_timeout > cur_settings.capture_timeout_max_ms) {
      return fail(make_hw_error(
          HardwareErrorCode::ConfigInvalid,
          "Capture timeout_ms must be in (0, " +
              std::to_string(cur_settings.capture_timeout_max_ms) + "]"));
    }

    auto on_override_applied = [this,
                                correlation_id](const AcquisitionConfig& cfg) {
      std::uint64_t new_rev = 0;
      {
        std::scoped_lock lk(state_mutex);
        active_config = cfg;
        ++config_revision;
        new_rev = config_revision;
      }
      publish_event(
          HardwareConfigApplied{
              .config_revision = new_rev,
              .config = cfg,
          },
          correlation_id);
    };

    auto cap_res = worker_ref->execute_block_capture(
        req.target, req.config_override, effective_timeout,
        std::move(on_override_applied));
    if (!cap_res.has_value()) {
      record_recoverable_error(cap_res.error());
      return fail(std::move(cap_res.error()));
    }

    std::uint64_t final_rev = 0;
    {
      std::scoped_lock lk(state_mutex);
      final_rev = config_revision;
      last_error.reset();
      health = compute_running_health(capabilities, profile_load_error);
    }

    publish_event(
        BlockCaptureCompleted{
            .request_id = req.request_id,
            .config_revision = final_rev,
            .metadata = cap_res->metadata,
        },
        correlation_id);
    return cap_res->metadata;
  }

  [[nodiscard]] HardwareResult<CapturedBlockMetadata>
  handle_execute_preview_capture(const ExecutePreviewCapture& req) {
    std::shared_ptr<detail::HardwareWorker> worker_ref;
    HardwareSystemSettings cur_settings;
    DeviceCapabilities caps;
    FlexResBits active_res_bits = FlexResBits::Bits12;
    {
      std::scoped_lock lk(state_mutex);
      worker_ref = worker;
      cur_settings = settings;
      caps = capabilities;
      active_res_bits = active_config.resolution_bits;
    }

    if (!worker_ref || worker_ref->is_released()) {
      return std::unexpected(
          make_hw_error(HardwareErrorCode::HardwareReleased,
                        "Hardware is released; call AcquireHardware first"));
    }

    const std::uint32_t effective_timeout =
        req.timeout_ms.value_or(cur_settings.capture_timeout_default_ms);
    if (effective_timeout == 0 ||
        effective_timeout > cur_settings.capture_timeout_max_ms) {
      return std::unexpected(make_hw_error(
          HardwareErrorCode::ConfigInvalid,
          "Preview timeout_ms must be in (0, " +
              std::to_string(cur_settings.capture_timeout_max_ms) + "]"));
    }

    std::uint64_t max_preview_samples = detail::kMaxPreviewSamples;
    if (const auto* mode = caps.find_resolution_mode(active_res_bits);
        mode != nullptr) {
      max_preview_samples = std::min<std::uint64_t>(mode->max_buffer_samples,
                                                    detail::kMaxPreviewSamples);
    }
    if (req.num_samples.has_value() &&
        (*req.num_samples == 0 || *req.num_samples > max_preview_samples)) {
      return std::unexpected(
          make_hw_error(HardwareErrorCode::ConfigInvalid,
                        "Preview num_samples must be between 1 and " +
                            std::to_string(max_preview_samples)));
    }

    auto cap_res = worker_ref->execute_preview_capture(
        req.target, req.num_samples, effective_timeout);
    if (!cap_res.has_value()) {
      if (cap_res.error().code != HardwareErrorCode::CaptureAborted) {
        record_recoverable_error(cap_res.error());
      }
      return std::unexpected(std::move(cap_res.error()));
    }
    return *cap_res;
  }

  void handle_abort_capture(const AbortCapture& /*cmd*/) const {
    std::shared_ptr<detail::HardwareWorker> worker_ref;
    {
      std::scoped_lock lk(state_mutex);
      worker_ref = worker;
    }
    if (worker_ref) {
      worker_ref->request_abort_active_capture();
    }
  }

  [[nodiscard]] HardwareResult<void> handle_start_preview(
      const StartPreview& req) {
    std::shared_ptr<detail::HardwareWorker> worker_ref;
    DeviceCapabilities caps;
    FlexResBits active_res_bits = FlexResBits::Bits12;
    {
      std::scoped_lock lk(state_mutex);
      worker_ref = worker;
      caps = capabilities;
      active_res_bits = active_config.resolution_bits;
    }

    if (!worker_ref || worker_ref->is_released()) {
      return std::unexpected(
          make_hw_error(HardwareErrorCode::HardwareReleased,
                        "Cannot start preview while hardware is released"));
    }

    if (req.target_fps.has_value() &&
        (*req.target_fps < static_cast<std::uint32_t>(kMinPreviewFps) ||
         *req.target_fps > static_cast<std::uint32_t>(kMaxPreviewFps))) {
      return std::unexpected(
          make_hw_error(HardwareErrorCode::ConfigInvalid,
                        "Preview target_fps must be between 1 and 60"));
    }

    std::uint64_t max_preview_samples = detail::kMaxPreviewSamples;
    if (const auto* mode = caps.find_resolution_mode(active_res_bits);
        mode != nullptr) {
      max_preview_samples = std::min<std::uint64_t>(mode->max_buffer_samples,
                                                    detail::kMaxPreviewSamples);
    }
    if (req.num_samples.has_value() &&
        (*req.num_samples == 0 || *req.num_samples > max_preview_samples)) {
      return std::unexpected(
          make_hw_error(HardwareErrorCode::ConfigInvalid,
                        "Preview num_samples must be between 1 and " +
                            std::to_string(max_preview_samples)));
    }

    return worker_ref->start_preview(req.target_fps, req.num_samples);
  }

  [[nodiscard]] HardwareResult<void> handle_stop_preview(
      const StopPreview& /*req*/) {
    std::shared_ptr<detail::HardwareWorker> worker_ref;
    {
      std::scoped_lock lk(state_mutex);
      worker_ref = worker;
    }
    if (worker_ref) {
      worker_ref->stop_preview();
    }
    return {};
  }

  [[nodiscard]] HardwareResult<LeaseOperationResult> handle_acquire_lease(
      const AcquireLease& req, ws::CorrelationId correlation_id) {
    std::shared_ptr<detail::LeaseLock> lock_ref;
    std::uint64_t rev = 0;
    {
      std::scoped_lock lk(state_mutex);
      lock_ref = lease_lock;
      rev = config_revision;
    }

    detail::LeaseExpiryResult expiry;
    auto res = lock_ref->acquire(req.holder_id, req.ws_client_id,
                                 req.renew_only, &expiry);
    maybe_publish_expiry(expiry, correlation_id);
    if (!res.has_value()) {
      return std::unexpected(std::move(res.error()));
    }
    if (res->state_changed) {
      publish_event(
          LeaseChanged{
              .lease = res->status,
              .reason = res->change_reason,
          },
          correlation_id);
    }
    return LeaseOperationResult{
        .lease = std::move(res->status),
        .config_revision = rev,
    };
  }

  [[nodiscard]] HardwareResult<LeaseOperationResult> handle_release_lease(
      const ReleaseLease& req, ws::CorrelationId correlation_id) {
    std::shared_ptr<detail::LeaseLock> lock_ref;
    std::uint64_t rev = 0;
    {
      std::scoped_lock lk(state_mutex);
      lock_ref = lease_lock;
      rev = config_revision;
    }

    detail::LeaseExpiryResult expiry;
    auto res = lock_ref->release(req.holder_id, &expiry);
    maybe_publish_expiry(expiry, correlation_id);
    if (!res.has_value()) {
      return std::unexpected(std::move(res.error()));
    }
    if (res->state_changed) {
      publish_event(
          LeaseChanged{
              .lease = res->status,
              .reason = res->change_reason,
          },
          correlation_id);
    }
    return LeaseOperationResult{
        .lease = std::move(res->status),
        .config_revision = rev,
    };
  }

  [[nodiscard]] HardwareResult<LeaseOperationResult> handle_force_release_lease(
      const ForceReleaseLease& req, ws::CorrelationId correlation_id) {
    std::shared_ptr<detail::LeaseLock> lock_ref;
    std::uint64_t rev = 0;
    {
      std::scoped_lock lk(state_mutex);
      lock_ref = lease_lock;
      rev = config_revision;
    }

    detail::LeaseExpiryResult expiry;
    auto res = lock_ref->force_release(req.reason, &expiry);
    maybe_publish_expiry(expiry, correlation_id);
    if (res.state_changed) {
      publish_event(
          LeaseChanged{
              .lease = res.status,
              .reason = res.change_reason,
          },
          correlation_id);
    }
    return LeaseOperationResult{
        .lease = std::move(res.status),
        .config_revision = rev,
    };
  }

  void handle_ws_client_disconnected(const NotifyWsClientDisconnected& cmd,
                                     ws::CorrelationId correlation_id) {
    std::shared_ptr<detail::LeaseLock> lock_ref;
    {
      std::scoped_lock lk(state_mutex);
      lock_ref = lease_lock;
    }
    if (!lock_ref) {
      return;
    }
    detail::LeaseExpiryResult expiry;
    (void)lock_ref->on_ws_client_disconnected(cmd.ws_client_id, &expiry);
    maybe_publish_expiry(expiry, correlation_id);
  }

  [[nodiscard]] HardwareResult<HardwareLifecycleResult> handle_release_hardware(
      const ReleaseHardware& req, ws::CorrelationId correlation_id) {
    std::shared_ptr<detail::HardwareWorker> worker_ref;
    {
      std::scoped_lock lk(state_mutex);
      worker_ref = worker;
    }
    if (!worker_ref) {
      return std::unexpected(
          make_hw_error(HardwareErrorCode::DeviceNotFound,
                        "HardwareWorker is not initialized"));
    }

    auto res = worker_ref->release_hardware();
    if (!res.has_value()) {
      record_recoverable_error(res.error());
      return std::unexpected(std::move(res.error()));
    }

    {
      std::scoped_lock lk(state_mutex);
      last_error.reset();
      health = compute_running_health(capabilities, profile_load_error);
    }

    publish_event(HardwareReleasedEvent{.reason = req.reason}, correlation_id);
    return HardwareLifecycleResult{
        .hardware_state = HardwareState::Released,
        .released = true,
        .message =
            req.reason.empty() ? std::string("Hardware released") : req.reason,
    };
  }

  [[nodiscard]] HardwareResult<HardwareLifecycleResult> handle_acquire_hardware(
      const AcquireHardware& req, ws::CorrelationId correlation_id) {
    std::shared_ptr<detail::HardwareWorker> worker_ref;
    AcquisitionConfig cfg_to_restore;
    {
      std::scoped_lock lk(state_mutex);
      worker_ref = worker;
      cfg_to_restore = active_config;
    }
    if (!worker_ref) {
      return std::unexpected(
          make_hw_error(HardwareErrorCode::DeviceNotFound,
                        "HardwareWorker is not initialized"));
    }

    auto res = worker_ref->acquire_hardware(std::move(cfg_to_restore));
    if (!res.has_value()) {
      record_recoverable_error(res.error());
      return std::unexpected(std::move(res.error()));
    }

    DeviceCapabilities updated_caps;
    {
      std::scoped_lock lk(state_mutex);
      capabilities = res->capabilities;
      active_config = res->active_config;
      profile_load_error = res->profile_load_error;
      last_error.reset();
      health = compute_running_health(capabilities, profile_load_error);
      updated_caps = capabilities;
    }

    publish_event(CapabilitiesUpdated{.capabilities = updated_caps},
                  correlation_id);
    publish_event(
        HardwareAcquiredEvent{
            .variant = updated_caps.variant,
            .profile_id = updated_caps.profile_id,
            .profile_matched = updated_caps.profile_matched,
        },
        correlation_id);
    return HardwareLifecycleResult{
        .hardware_state = HardwareState::Idle,
        .released = false,
        .message =
            req.reason.empty() ? std::string("Hardware acquired") : req.reason,
    };
  }

  void handle_config_changed(const ws::systems::config::ConfigChanged& ev) {
    if (ev.target != ws::systems::config::ConfigTarget::System ||
        ev.system != kSystemName) {
      return;
    }

    std::shared_ptr<detail::LeaseLock> lock_ref;
    std::shared_ptr<detail::HardwareWorker> worker_ref;
    HardwareSystemSettings next;
    bool changed = false;
    std::optional<HotConfigRejection> rejection;

    {
      std::scoped_lock lk(state_mutex);
      next = settings;
      for (const auto& diff : ev.diffs) {
        rejection = apply_hot_config_diff_item(diff, next, changed);
        if (rejection.has_value()) {
          break;
        }
      }

      if (!rejection.has_value() &&
          next.capture_timeout_default_ms > next.capture_timeout_max_ms) {
        rejection = HotConfigRejection{
            .field_path = "hardware.capture_timeout_default_ms",
            .reason = "capture_timeout_default_ms (" +
                      std::to_string(next.capture_timeout_default_ms) +
                      ") must be <= capture_timeout_max_ms (" +
                      std::to_string(next.capture_timeout_max_ms) + ")",
        };
      }

      if (!rejection.has_value() && changed) {
        settings = next;
        lock_ref = lease_lock;
        worker_ref = worker;
      }
    }

    if (rejection.has_value()) {
      publish_event(ws::systems::config::ConfigRejected{
          .target = ws::systems::config::ConfigTarget::System,
          .system = std::string(kSystemName),
          .field_path = std::move(rejection->field_path),
          .reason = std::move(rejection->reason),
      });
      return;
    }

    if (!changed) {
      return;
    }

    if (lock_ref) {
      lock_ref->update_timeouts(next.manual_lock_idle_timeout_s,
                                next.ws_disconnect_grace_s);
    }
    if (worker_ref) {
      worker_ref->update_runtime_settings(next.preview_target_fps,
                                          next.capture_timeout_default_ms);
    }
  }

  void record_recoverable_error(const HardwareError& err) {
    std::scoped_lock lk(state_mutex);
    last_error = err;
    if (err.code == HardwareErrorCode::DeviceNotFound ||
        err.code == HardwareErrorCode::DeviceBusy ||
        err.code == HardwareErrorCode::DriverError) {
      health = ws::systems::HealthStatus{
          .state = ws::systems::Health::Degraded,
          .detail = format_hardware_error(err),
      };
    }
  }

  void unsubscribe_all_handles() {
    for (auto& h : bus_handles) {
      h.unsubscribe();
    }
    bus_handles.clear();
  }

  auto register_bus_handlers(const std::shared_ptr<ws::Endpoint>& ctrl_ep,
                             const std::shared_ptr<ws::Endpoint>& wrk_ep,
                             const std::shared_ptr<ws::Endpoint>& prv_ep,
                             std::vector<ws::RegistrationHandle>& out_handles)
      -> std::expected<void, ws::systems::SystemError> {
    auto add = [&](ws::BusResult<ws::RegistrationHandle> reg)
        -> std::expected<void, ws::systems::SystemError> {
      if (!reg.has_value()) {
        return ws::unexpected_error(ws::systems::SystemErrorCode::StartFailed,
                                    ws::format_bus_error(reg.error()),
                                    "HardwareSystem::start");
      }
      out_handles.push_back(std::move(*reg));
      return {};
    };

    if (auto r = add(bus.register_request_handler<GetHardwareStatus>(
            ctrl_ep,
            [this](const GetHardwareStatus&,
                   ws::CorrelationId corr) -> HardwareStatusSnapshot {
              return build_status_snapshot(corr);
            }));
        !r.has_value()) {
      return r;
    }
    if (auto r = add(bus.register_request_handler<GetCapabilities>(
            ctrl_ep,
            [this](const GetCapabilities&) -> DeviceCapabilities {
              std::scoped_lock lk(state_mutex);
              return capabilities;
            }));
        !r.has_value()) {
      return r;
    }
    if (auto r = add(bus.register_request_handler<ValidateHardwareConfig>(
            ctrl_ep,
            [this](const ValidateHardwareConfig& req)
                -> HardwareResult<HardwareConfigOperationResult> {
              return handle_validate_config(req);
            }));
        !r.has_value()) {
      return r;
    }
    if (auto r = add(bus.register_request_handler<StartPreview>(
            ctrl_ep,
            [this](const StartPreview& req) -> HardwareResult<void> {
              return handle_start_preview(req);
            }));
        !r.has_value()) {
      return r;
    }
    if (auto r = add(bus.register_request_handler<StopPreview>(
            ctrl_ep,
            [this](const StopPreview& req) -> HardwareResult<void> {
              return handle_stop_preview(req);
            }));
        !r.has_value()) {
      return r;
    }
    if (auto r = add(bus.register_request_handler<AcquireLease>(
            ctrl_ep,
            [this](const AcquireLease& req, ws::CorrelationId corr)
                -> HardwareResult<LeaseOperationResult> {
              return handle_acquire_lease(req, corr);
            }));
        !r.has_value()) {
      return r;
    }
    if (auto r = add(bus.register_request_handler<ReleaseLease>(
            ctrl_ep,
            [this](const ReleaseLease& req, ws::CorrelationId corr)
                -> HardwareResult<LeaseOperationResult> {
              return handle_release_lease(req, corr);
            }));
        !r.has_value()) {
      return r;
    }
    if (auto r = add(bus.register_request_handler<ForceReleaseLease>(
            ctrl_ep,
            [this](const ForceReleaseLease& req, ws::CorrelationId corr)
                -> HardwareResult<LeaseOperationResult> {
              return handle_force_release_lease(req, corr);
            }));
        !r.has_value()) {
      return r;
    }
    if (auto r = add(bus.register_request_handler<ReleaseHardware>(
            ctrl_ep,
            [this](const ReleaseHardware& req, ws::CorrelationId corr)
                -> HardwareResult<HardwareLifecycleResult> {
              return handle_release_hardware(req, corr);
            }));
        !r.has_value()) {
      return r;
    }
    if (auto r = add(bus.register_request_handler<AcquireHardware>(
            ctrl_ep,
            [this](const AcquireHardware& req, ws::CorrelationId corr)
                -> HardwareResult<HardwareLifecycleResult> {
              return handle_acquire_hardware(req, corr);
            }));
        !r.has_value()) {
      return r;
    }
    if (auto r = add(bus.register_command_handler<NotifyWsClientDisconnected>(
            ctrl_ep,
            [this](const NotifyWsClientDisconnected& cmd,
                   ws::CorrelationId corr) {
              handle_ws_client_disconnected(cmd, corr);
            }));
        !r.has_value()) {
      return r;
    }
    if (auto r = add(bus.register_command_handler<AbortCapture>(
            ctrl_ep,
            [this](const AbortCapture& cmd) { handle_abort_capture(cmd); }));
        !r.has_value()) {
      return r;
    }
    if (auto r = add(bus.subscribe<ws::systems::config::ConfigChanged>(
            ctrl_ep,
            [this](const ws::systems::config::ConfigChanged& ev) {
              handle_config_changed(ev);
            }));
        !r.has_value()) {
      return r;
    }
    if (auto r = add(bus.register_request_handler<ApplyHardwareConfig>(
            wrk_ep,
            [this](const ApplyHardwareConfig& req, ws::CorrelationId corr)
                -> HardwareResult<HardwareConfigOperationResult> {
              return handle_apply_config(req, corr);
            }));
        !r.has_value()) {
      return r;
    }
    if (auto r = add(bus.register_request_handler<ExecuteBlockCapture>(
            wrk_ep,
            [this](const ExecuteBlockCapture& req, ws::CorrelationId corr)
                -> HardwareResult<CapturedBlockMetadata> {
              return handle_execute_block_capture(req, corr);
            }));
        !r.has_value()) {
      return r;
    }
    if (auto r = add(bus.register_request_handler<ExecutePreviewCapture>(
            prv_ep,
            [this](const ExecutePreviewCapture& req)
                -> HardwareResult<CapturedBlockMetadata> {
              return handle_execute_preview_capture(req);
            }));
        !r.has_value()) {
      return r;
    }
    return {};
  }

  auto stop_impl() -> std::expected<void, ws::systems::SystemError> {
    std::shared_ptr<detail::HardwareWorker> worker_ref;
    std::shared_ptr<ws::Endpoint> ctrl_ep;
    std::shared_ptr<ws::Endpoint> wrk_ep;
    std::shared_ptr<ws::Endpoint> prv_ep;
    {
      std::scoped_lock lk(state_mutex);
      if (!started) {
        health = ws::systems::HealthStatus{
            .state = ws::systems::Health::Stopped,
            .detail = std::nullopt,
        };
        return {};
      }
      stopping = true;
      worker_ref = worker;
      ctrl_ep = control_endpoint;
      wrk_ep = work_endpoint;
      prv_ep = preview_endpoint;
    }

    unsubscribe_all_handles();

    // Stop HardwareWorker first so any in-flight capture unblocks immediately
    // with CaptureAborted before draining the bus work and preview endpoints.
    if (worker_ref) {
      worker_ref->stop();
    }

    std::optional<ws::BusError> drain_error;
    if (prv_ep) {
      if (auto res = prv_ep->stop_and_drain(); !res.has_value()) {
        drain_error = res.error();
      }
    }
    if (wrk_ep) {
      if (auto res = wrk_ep->stop_and_drain();
          !res.has_value() && !drain_error.has_value()) {
        drain_error = res.error();
      }
    }
    if (ctrl_ep) {
      if (auto res = ctrl_ep->stop_and_drain();
          !res.has_value() && !drain_error.has_value()) {
        drain_error = res.error();
      }
    }

    {
      std::scoped_lock lk(state_mutex);
      control_endpoint.reset();
      work_endpoint.reset();
      preview_endpoint.reset();
      started = false;
      stopping = false;
      if (drain_error.has_value()) {
        health = ws::systems::HealthStatus{
            .state = ws::systems::Health::Failed,
            .detail = ws::format_bus_error(*drain_error),
        };
      } else {
        health = ws::systems::HealthStatus{
            .state = ws::systems::Health::Stopped,
            .detail = "stopped",
        };
      }
    }

    if (drain_error.has_value()) {
      return ws::unexpected_error(ws::systems::SystemErrorCode::StopFailed,
                                  ws::format_bus_error(*drain_error),
                                  "HardwareSystem::stop");
    }
    return {};
  }

  ws::Bus& bus;
  HardwareSystemOptions options;
  ws::ConfigSchema schema;

  mutable std::mutex state_mutex;
  bool initialized = false;
  bool started = false;
  bool stopping = false;
  ws::systems::HealthStatus health{
      .state = ws::systems::Health::Stopped,
      .detail = std::nullopt,
  };

  HardwareSystemSettings settings;
  std::filesystem::path resolved_profiles_dir;
  DeviceCapabilities capabilities;
  AcquisitionConfig active_config = default_acquisition_config();
  std::uint64_t config_revision = 0;
  std::optional<HardwareError> profile_load_error;
  std::optional<HardwareError> last_error;

  std::shared_ptr<detail::LeaseLock> lease_lock;
  std::shared_ptr<detail::HardwareWorker> worker;

  std::shared_ptr<ws::Endpoint> control_endpoint;
  std::shared_ptr<ws::Endpoint> work_endpoint;
  std::shared_ptr<ws::Endpoint> preview_endpoint;
  std::vector<ws::RegistrationHandle> bus_handles;
};

HardwareSystem::HardwareSystem(ws::Bus& bus)
    : HardwareSystem(bus, HardwareSystemOptions{}) {}

HardwareSystem::HardwareSystem(ws::Bus& bus, HardwareSystemOptions options)
    : impl_(std::make_unique<Impl>(bus, std::move(options))) {}

HardwareSystem::~HardwareSystem() = default;

auto HardwareSystem::initialize(std::filesystem::path const& config_path,
                                std::string_view user_overrides_json)
    -> std::expected<void, ws::systems::SystemError> {
  std::optional<ws::systems::config::ConfigRejected> rejected_event;
  std::optional<ws::systems::SystemError> init_error;

  {
    std::scoped_lock lk(impl_->state_mutex);
    if (impl_->started) {
      return ws::unexpected_error(
          ws::systems::SystemErrorCode::InvalidState,
          "Cannot initialize HardwareSystem while running",
          "HardwareSystem::initialize");
    }

    auto fail_init = [&](std::string field_path, std::string msg) {
      impl_->health = ws::systems::HealthStatus{
          .state = ws::systems::Health::Failed,
          .detail = msg,
      };
      rejected_event = ws::systems::config::ConfigRejected{
          .target = ws::systems::config::ConfigTarget::System,
          .system = std::string(kSystemName),
          .field_path = std::move(field_path),
          .reason = msg,
      };
      init_error = ws::make_error(ws::systems::SystemErrorCode::InitFailed,
                                  std::move(msg), "HardwareSystem::initialize");
    };

    auto init_body = [&]() {
      if (config_path.empty()) {
        fail_init(std::string(kSystemName), "config_path must not be empty");
        return;
      }

      auto loaded = load_merged_hardware_config(
          impl_->schema, config_path, impl_->options.tier1_overrides_json,
          user_overrides_json);
      if (!loaded.has_value()) {
        fail_init(extract_error_field_path(kSystemName, loaded.error()),
                  ws::format_config_error(loaded.error()));
        return;
      }

      const HardwareSystemSettings next_settings = extract_settings(*loaded);
      if (next_settings.capture_timeout_default_ms >
          next_settings.capture_timeout_max_ms) {
        fail_init("hardware.capture_timeout_default_ms",
                  "capture_timeout_default_ms must be <= "
                  "capture_timeout_max_ms");
        return;
      }

      const std::filesystem::path profiles_dir =
          resolve_profiles_dir(config_path, next_settings.profiles_dir);

      std::unique_ptr<detail::IOscilloscope> driver;
      if (impl_->options.driver_factory) {
        driver = impl_->options.driver_factory();
        if (!driver) {
          fail_init("hardware.driver",
                    "Injected driver_factory returned nullptr");
          return;
        }
      } else if (next_settings.driver == DriverKind::Mock) {
        detail::MockDriverConfig mock_cfg;
        mock_cfg.variant = next_settings.mock_profile;
        mock_cfg.profiles_dir = profiles_dir;
        driver = std::make_unique<detail::MockDriver>(std::move(mock_cfg));
      } else {
        fail_init(
            "hardware.driver",
            "PicoDriver is not enabled in this build (SCOPED_DRIVER_PICO=OFF)");
        return;
      }

      auto new_lease_lock = std::make_shared<detail::LeaseLock>(
          next_settings.manual_lock_idle_timeout_s,
          next_settings.ws_disconnect_grace_s, impl_->options.clock_now);

      detail::HardwareWorkerConfig worker_cfg;
      worker_cfg.max_queue_depth =
          std::max<std::size_t>(1U, impl_->options.max_queue_depth);
      worker_cfg.profiles_dir = profiles_dir;
      worker_cfg.preview_target_fps = next_settings.preview_target_fps;
      worker_cfg.default_capture_timeout_ms =
          next_settings.capture_timeout_default_ms;
      worker_cfg.clock_now = impl_->options.clock_now;
      worker_cfg.on_state_change = [impl = impl_.get()](
                                       HardwareState new_state,
                                       std::optional<std::string> detail_msg) {
        impl->handle_worker_state_change(new_state, std::move(detail_msg));
      };
      worker_cfg.on_preview_frame = [impl = impl_.get()](
                                        std::uint64_t seq,
                                        const CapturedBlockMetadata& meta) {
        impl->handle_preview_frame(seq, meta);
      };
      worker_cfg.on_tick = [impl = impl_.get()]() {
        impl->check_lease_expiry_and_publish();
      };

      auto new_worker = std::make_shared<detail::HardwareWorker>(
          std::move(driver), std::move(worker_cfg));

      impl_->settings = next_settings;
      impl_->resolved_profiles_dir = profiles_dir;
      impl_->lease_lock = std::move(new_lease_lock);
      impl_->worker = std::move(new_worker);
      impl_->active_config = default_acquisition_config();
      impl_->config_revision = 0;
      impl_->capabilities = DeviceCapabilities{};
      impl_->profile_load_error.reset();
      impl_->last_error.reset();
      impl_->initialized = true;
      impl_->health = ws::systems::HealthStatus{
          .state = ws::systems::Health::Stopped,
          .detail = "initialized",
      };
    };

    init_body();
  }

  if (rejected_event.has_value()) {
    impl_->publish_event(std::move(*rejected_event));
  }
  if (init_error.has_value()) {
    return std::unexpected(std::move(*init_error));
  }
  return {};
}

auto HardwareSystem::start() -> std::expected<void, ws::systems::SystemError> {
  std::shared_ptr<detail::HardwareWorker> worker_ref;
  {
    std::scoped_lock lk(impl_->state_mutex);
    if (!impl_->initialized || !impl_->worker) {
      return ws::unexpected_error(
          ws::systems::SystemErrorCode::InvalidState,
          "HardwareSystem must be initialized before start",
          "HardwareSystem::start");
    }
    if (impl_->started) {
      return ws::unexpected_error(ws::systems::SystemErrorCode::InvalidState,
                                  "HardwareSystem is already running",
                                  "HardwareSystem::start");
    }
    worker_ref = impl_->worker;
  }

  auto worker_start = worker_ref->start(default_acquisition_config());
  if (!worker_start.has_value()) {
    std::scoped_lock lk(impl_->state_mutex);
    impl_->last_error = worker_start.error();
    impl_->health = ws::systems::HealthStatus{
        .state = ws::systems::Health::Failed,
        .detail = format_hardware_error(worker_start.error()),
    };
    return ws::unexpected_error(ws::systems::SystemErrorCode::StartFailed,
                                format_hardware_error(worker_start.error()),
                                "HardwareSystem::start");
  }

  auto ctrl_ep_res = impl_->bus.create_endpoint(ws::EndpointConfig{
      .name = "hardware.control",
      .queue_capacity = kControlEndpointCapacity,
      .overflow_policy = ws::OverflowPolicy::DropOldest,
  });
  if (!ctrl_ep_res.has_value()) {
    worker_ref->stop();
    std::scoped_lock lk(impl_->state_mutex);
    impl_->health = ws::systems::HealthStatus{
        .state = ws::systems::Health::Failed,
        .detail = ws::format_bus_error(ctrl_ep_res.error()),
    };
    return ws::unexpected_error(ws::systems::SystemErrorCode::StartFailed,
                                ws::format_bus_error(ctrl_ep_res.error()),
                                "HardwareSystem::start");
  }

  const std::size_t work_capacity =
      std::max<std::size_t>(1U, impl_->options.max_queue_depth);
  auto wrk_ep_res = impl_->bus.create_endpoint(ws::EndpointConfig{
      .name = "hardware.work",
      .queue_capacity = work_capacity,
      .overflow_policy = ws::OverflowPolicy::Reject,
  });
  if (!wrk_ep_res.has_value()) {
    discard_stop_drain(*ctrl_ep_res);
    worker_ref->stop();
    std::scoped_lock lk(impl_->state_mutex);
    impl_->health = ws::systems::HealthStatus{
        .state = ws::systems::Health::Failed,
        .detail = ws::format_bus_error(wrk_ep_res.error()),
    };
    return ws::unexpected_error(ws::systems::SystemErrorCode::StartFailed,
                                ws::format_bus_error(wrk_ep_res.error()),
                                "HardwareSystem::start");
  }

  auto prv_ep_res = impl_->bus.create_endpoint(ws::EndpointConfig{
      .name = "hardware.preview",
      .queue_capacity = kPreviewEndpointCapacity,
      .overflow_policy = ws::OverflowPolicy::Reject,
  });
  if (!prv_ep_res.has_value()) {
    discard_stop_drain(*wrk_ep_res);
    discard_stop_drain(*ctrl_ep_res);
    worker_ref->stop();
    std::scoped_lock lk(impl_->state_mutex);
    impl_->health = ws::systems::HealthStatus{
        .state = ws::systems::Health::Failed,
        .detail = ws::format_bus_error(prv_ep_res.error()),
    };
    return ws::unexpected_error(ws::systems::SystemErrorCode::StartFailed,
                                ws::format_bus_error(prv_ep_res.error()),
                                "HardwareSystem::start");
  }

  auto ctrl_ep = std::move(*ctrl_ep_res);
  auto wrk_ep = std::move(*wrk_ep_res);
  auto prv_ep = std::move(*prv_ep_res);
  std::vector<ws::RegistrationHandle> handles;
  auto reg_res = impl_->register_bus_handlers(ctrl_ep, wrk_ep, prv_ep, handles);
  if (!reg_res.has_value()) {
    for (auto& h : handles) {
      h.unsubscribe();
    }
    discard_stop_drain(prv_ep);
    discard_stop_drain(wrk_ep);
    discard_stop_drain(ctrl_ep);
    worker_ref->stop();
    std::scoped_lock lk(impl_->state_mutex);
    impl_->health = ws::systems::HealthStatus{
        .state = ws::systems::Health::Failed,
        .detail = reg_res.error().message.value_or("Bus registration failed"),
    };
    return reg_res;
  }

  if (auto st = ctrl_ep->start_worker(); !st.has_value()) {
    for (auto& h : handles) {
      h.unsubscribe();
    }
    discard_stop_drain(prv_ep);
    discard_stop_drain(wrk_ep);
    discard_stop_drain(ctrl_ep);
    worker_ref->stop();
    return ws::unexpected_error(ws::systems::SystemErrorCode::StartFailed,
                                ws::format_bus_error(st.error()),
                                "HardwareSystem::start");
  }
  if (auto st = wrk_ep->start_worker(); !st.has_value()) {
    for (auto& h : handles) {
      h.unsubscribe();
    }
    discard_stop_drain(prv_ep);
    discard_stop_drain(wrk_ep);
    discard_stop_drain(ctrl_ep);
    worker_ref->stop();
    return ws::unexpected_error(ws::systems::SystemErrorCode::StartFailed,
                                ws::format_bus_error(st.error()),
                                "HardwareSystem::start");
  }
  if (auto st = prv_ep->start_worker(); !st.has_value()) {
    for (auto& h : handles) {
      h.unsubscribe();
    }
    discard_stop_drain(prv_ep);
    discard_stop_drain(wrk_ep);
    discard_stop_drain(ctrl_ep);
    worker_ref->stop();
    return ws::unexpected_error(ws::systems::SystemErrorCode::StartFailed,
                                ws::format_bus_error(st.error()),
                                "HardwareSystem::start");
  }

  DeviceCapabilities initial_caps;
  AcquisitionConfig initial_cfg;
  HardwareStatusChanged initial_status;
  {
    std::scoped_lock lk(impl_->state_mutex);
    impl_->capabilities = std::move(worker_start->capabilities);
    impl_->active_config = std::move(worker_start->active_config);
    impl_->profile_load_error = std::move(worker_start->profile_load_error);
    impl_->config_revision = 1;
    impl_->last_error.reset();
    impl_->control_endpoint = std::move(ctrl_ep);
    impl_->work_endpoint = std::move(wrk_ep);
    impl_->preview_endpoint = std::move(prv_ep);
    impl_->bus_handles = std::move(handles);
    impl_->started = true;
    impl_->stopping = false;
    impl_->health =
        compute_running_health(impl_->capabilities, impl_->profile_load_error);

    initial_caps = impl_->capabilities;
    initial_cfg = impl_->active_config;
    initial_status = impl_->build_status_changed_locked(worker_ref->state());
  }

  impl_->publish_event(CapabilitiesUpdated{.capabilities = initial_caps});
  impl_->publish_event(HardwareConfigApplied{
      .config_revision = 1,
      .config = initial_cfg,
  });
  impl_->publish_event(std::move(initial_status));
  return {};
}

auto HardwareSystem::stop() -> std::expected<void, ws::systems::SystemError> {
  return impl_->stop_impl();
}

auto HardwareSystem::name() const -> std::string_view { return kSystemName; }

auto HardwareSystem::version() const -> std::string_view {
  return kSystemVersion;
}

auto HardwareSystem::health() const -> ws::systems::HealthStatus {
  std::scoped_lock lk(impl_->state_mutex);
  return impl_->health;
}

HardwareSystemSettings HardwareSystem::settings() const {
  std::scoped_lock lk(impl_->state_mutex);
  return impl_->settings;
}

HardwareStatusSnapshot HardwareSystem::status_snapshot() const {
  return impl_->build_status_snapshot();
}

DeviceCapabilities HardwareSystem::capabilities() const {
  std::scoped_lock lk(impl_->state_mutex);
  return impl_->capabilities;
}

LeaseStatus HardwareSystem::lease_status() const {
  std::shared_ptr<detail::LeaseLock> lock_ref;
  {
    std::scoped_lock lk(impl_->state_mutex);
    lock_ref = impl_->lease_lock;
  }
  if (!lock_ref) {
    return LeaseStatus{};
  }
  detail::LeaseExpiryResult expiry;
  LeaseStatus st = lock_ref->status(&expiry);
  impl_->maybe_publish_expiry(expiry);
  return st;
}

}  // namespace ws::systems::hardware
