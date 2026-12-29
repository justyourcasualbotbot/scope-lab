#include "details/systems/hardware/lease_lock.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <functional>
#include <limits>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace ws::systems::hardware::detail {
namespace {

constexpr std::string_view kLeaseSource = "hardware.lease_lock";
constexpr std::uint64_t kNsPerSecond = 1'000'000'000ULL;

[[nodiscard]] HardwareError make_lease_error(HardwareErrorCode code,
                                             std::string message) {
  return ws::make_error(code, std::move(message), std::string(kLeaseSource));
}

[[nodiscard]] constexpr std::uint64_t seconds_to_ns(
    std::uint32_t seconds) noexcept {
  return static_cast<std::uint64_t>(seconds) * kNsPerSecond;
}

[[nodiscard]] constexpr std::uint64_t add_ns_saturated(
    std::uint64_t base_ns, std::uint64_t delta_ns) noexcept {
  const std::uint64_t max_u64 = std::numeric_limits<std::uint64_t>::max();
  if (delta_ns > max_u64 - base_ns) {
    return max_u64;
  }
  return base_ns + delta_ns;
}

void store_expiry(LeaseExpiryResult* out,
                  const std::optional<LeaseExpiryResult>& expiry) {
  if (out != nullptr && expiry.has_value()) {
    *out = *expiry;
  }
}

}  // namespace

LeaseLock::LeaseLock(std::uint32_t idle_timeout_s,
                     std::uint32_t ws_disconnect_grace_s, ClockNowFn clock_now)
    : clock_now_(std::move(clock_now)),
      idle_timeout_s_(idle_timeout_s),
      ws_disconnect_grace_s_(ws_disconnect_grace_s) {
  if (!clock_now_) {
    clock_now_ = []() { return std::chrono::steady_clock::now(); };
  }
}

std::uint64_t LeaseLock::now_ns() const {
  const auto tp = clock_now_();
  const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                      tp.time_since_epoch())
                      .count();
  return ns > 0 ? static_cast<std::uint64_t>(ns) : 0ULL;
}

std::uint64_t LeaseLock::to_wall_ns_locked(std::uint64_t mono_ns) const {
  const std::int64_t wall =
      static_cast<std::int64_t>(mono_ns) + wall_offset_ns_;
  return wall > 0 ? static_cast<std::uint64_t>(wall) : 0ULL;
}

LeaseStatus LeaseLock::build_status_locked(std::uint64_t current_ns) const {
  LeaseStatus st;
  st.mode = mode_;
  st.holder_id = holder_id_;
  st.ws_client_id = ws_client_id_;
  if (mode_ == ControlMode::Manual) {
    st.acquired_at_ns = to_wall_ns_locked(acquired_at_ns_);
    st.expires_at_ns = to_wall_ns_locked(expires_at_ns_);
  }
  if (mode_ == ControlMode::Manual && expires_at_ns_ > current_ns) {
    st.remaining_s = static_cast<double>(expires_at_ns_ - current_ns) / 1.0e9;
  } else {
    st.remaining_s = 0.0;
  }
  return st;
}

std::optional<LeaseExpiryResult> LeaseLock::evaluate_expiry_locked(
    std::uint64_t current_ns) {
  if (mode_ != ControlMode::Manual || current_ns < expires_at_ns_) {
    return std::nullopt;
  }

  std::string reason =
      ws_grace_active_ ? "ws_disconnect_grace_expired" : "idle_timeout";
  mode_ = ControlMode::Observe;
  holder_id_.reset();
  ws_client_id_.reset();
  acquired_at_ns_ = 0;
  expires_at_ns_ = 0;
  ws_grace_active_ = false;

  return LeaseExpiryResult{
      .expired = true,
      .reason = std::move(reason),
      .status = build_status_locked(current_ns),
  };
}

HardwareResult<LeaseMutationResult> LeaseLock::acquire(
    std::string_view holder_id, const std::optional<std::string>& ws_client_id,
    bool renew_only, LeaseExpiryResult* expired_out) {
  if (holder_id.empty()) {
    return std::unexpected(make_lease_error(
        HardwareErrorCode::ConfigInvalid, "Lease holder_id must not be empty"));
  }

  std::scoped_lock lock(mutex_);
  const std::uint64_t current_ns = now_ns();
  store_expiry(expired_out, evaluate_expiry_locked(current_ns));

  if (mode_ == ControlMode::Observe) {
    if (renew_only) {
      return std::unexpected(
          make_lease_error(HardwareErrorCode::LeaseNotOwned,
                           "Cannot renew lease while in Observe mode"));
    }

    mode_ = ControlMode::Manual;
    holder_id_ = std::string(holder_id);
    if (ws_client_id.has_value() && !ws_client_id->empty()) {
      ws_client_id_ = *ws_client_id;
    } else {
      ws_client_id_.reset();
    }
    acquired_at_ns_ = current_ns;
    // Fixed per lease so reported timestamps never jitter between reads.
    wall_offset_ns_ = std::chrono::duration_cast<std::chrono::nanoseconds>(
                          std::chrono::system_clock::now().time_since_epoch())
                          .count() -
                      static_cast<std::int64_t>(current_ns);
    expires_at_ns_ =
        add_ns_saturated(current_ns, seconds_to_ns(idle_timeout_s_));
    announced_expires_at_ns_ = expires_at_ns_;
    ws_grace_active_ = false;

    return LeaseMutationResult{
        .status = build_status_locked(current_ns),
        .state_changed = true,
        .change_reason = "acquired",
    };
  }

  if (holder_id_.has_value() && *holder_id_ == holder_id) {
    expires_at_ns_ =
        add_ns_saturated(current_ns, seconds_to_ns(idle_timeout_s_));
    ws_grace_active_ = false;
    if (ws_client_id.has_value() && !ws_client_id->empty()) {
      ws_client_id_ = *ws_client_id;
    }
    return LeaseMutationResult{
        .status = build_status_locked(current_ns),
        .state_changed = false,
        .change_reason = "renewed",
    };
  }

  return std::unexpected(
      make_lease_error(HardwareErrorCode::ManualLockActive,
                       "Manual control lease is currently held by '" +
                           holder_id_.value_or(std::string("unknown")) + "'"));
}

HardwareResult<LeaseMutationResult> LeaseLock::release(
    std::string_view holder_id, LeaseExpiryResult* expired_out) {
  std::scoped_lock lock(mutex_);
  const std::uint64_t current_ns = now_ns();
  store_expiry(expired_out, evaluate_expiry_locked(current_ns));

  if (mode_ != ControlMode::Manual || !holder_id_.has_value() ||
      holder_id.empty() || *holder_id_ != holder_id) {
    return std::unexpected(make_lease_error(
        HardwareErrorCode::LeaseNotOwned,
        "Caller does not own the active Manual control lease"));
  }

  mode_ = ControlMode::Observe;
  holder_id_.reset();
  ws_client_id_.reset();
  acquired_at_ns_ = 0;
  expires_at_ns_ = 0;
  ws_grace_active_ = false;

  return LeaseMutationResult{
      .status = build_status_locked(current_ns),
      .state_changed = true,
      .change_reason = "released",
  };
}

LeaseMutationResult LeaseLock::force_release(std::string_view reason,
                                             LeaseExpiryResult* expired_out) {
  std::scoped_lock lock(mutex_);
  const std::uint64_t current_ns = now_ns();
  store_expiry(expired_out, evaluate_expiry_locked(current_ns));

  if (mode_ != ControlMode::Manual) {
    return LeaseMutationResult{
        .status = build_status_locked(current_ns),
        .state_changed = false,
        .change_reason = {},
    };
  }

  mode_ = ControlMode::Observe;
  holder_id_.reset();
  ws_client_id_.reset();
  acquired_at_ns_ = 0;
  expires_at_ns_ = 0;
  ws_grace_active_ = false;

  return LeaseMutationResult{
      .status = build_status_locked(current_ns),
      .state_changed = true,
      .change_reason =
          reason.empty() ? std::string("force_released") : std::string(reason),
  };
}

bool LeaseLock::on_ws_client_disconnected(std::string_view ws_client_id,
                                          LeaseExpiryResult* expired_out) {
  std::scoped_lock lock(mutex_);
  const std::uint64_t current_ns = now_ns();
  const auto prior_expiry = evaluate_expiry_locked(current_ns);
  store_expiry(expired_out, prior_expiry);

  if (mode_ != ControlMode::Manual || ws_client_id.empty() ||
      !ws_client_id_.has_value() || *ws_client_id_ != ws_client_id) {
    return false;
  }

  const std::uint64_t grace_deadline =
      add_ns_saturated(current_ns, seconds_to_ns(ws_disconnect_grace_s_));
  if (grace_deadline <= expires_at_ns_) {
    expires_at_ns_ = grace_deadline;
    ws_grace_active_ = true;
  }

  if (const auto immediate = evaluate_expiry_locked(current_ns);
      immediate.has_value()) {
    store_expiry(expired_out, immediate);
  }
  return true;
}

HardwareResult<void> LeaseLock::check_write_allowed(
    std::optional<std::string_view> holder_id, LeaseExpiryResult* expired_out) {
  std::scoped_lock lock(mutex_);
  const std::uint64_t current_ns = now_ns();
  store_expiry(expired_out, evaluate_expiry_locked(current_ns));

  if (mode_ == ControlMode::Observe) {
    return {};
  }

  if (holder_id.has_value() && holder_id_.has_value() &&
      *holder_id == *holder_id_) {
    expires_at_ns_ =
        add_ns_saturated(current_ns, seconds_to_ns(idle_timeout_s_));
    ws_grace_active_ = false;
    return {};
  }

  return std::unexpected(make_lease_error(
      HardwareErrorCode::ManualLockActive,
      "Write blocked by active Manual control lease held by '" +
          holder_id_.value_or(std::string("unknown")) +
          "'. Wait, or ask the holder to end it. Only an administrator may "
          "take it away: 'scope-cli lock release-admin'"));
}

void LeaseLock::announce_renewal(
    const std::function<void(LeaseStatus)>& publish) {
  std::scoped_lock lock(mutex_);
  const auto [earlier, later] =
      std::minmax({expires_at_ns_, announced_expires_at_ns_});
  if (mode_ != ControlMode::Manual || later - earlier < kNsPerSecond) {
    return;
  }
  announced_expires_at_ns_ = expires_at_ns_;
  publish(build_status_locked(now_ns()));
}

LeaseExpiryResult LeaseLock::evaluate_expiry() {
  std::scoped_lock lock(mutex_);
  const std::uint64_t current_ns = now_ns();
  if (auto expired = evaluate_expiry_locked(current_ns); expired.has_value()) {
    return std::move(*expired);
  }
  return LeaseExpiryResult{
      .expired = false,
      .reason = {},
      .status = build_status_locked(current_ns),
  };
}

void LeaseLock::update_timeouts(std::uint32_t idle_timeout_s,
                                std::uint32_t ws_disconnect_grace_s) {
  std::scoped_lock lock(mutex_);
  idle_timeout_s_ = idle_timeout_s;
  ws_disconnect_grace_s_ = ws_disconnect_grace_s;
  if (mode_ == ControlMode::Manual) {
    const std::uint64_t current_ns = now_ns();
    const std::uint32_t active_window =
        ws_grace_active_ ? ws_disconnect_grace_s_ : idle_timeout_s_;
    const std::uint64_t clamped_deadline =
        add_ns_saturated(current_ns, seconds_to_ns(active_window));
    expires_at_ns_ = std::min(expires_at_ns_, clamped_deadline);
  }
}

LeaseStatus LeaseLock::status(LeaseExpiryResult* expired_out) {
  std::scoped_lock lock(mutex_);
  const std::uint64_t current_ns = now_ns();
  store_expiry(expired_out, evaluate_expiry_locked(current_ns));
  return build_status_locked(current_ns);
}

}  // namespace ws::systems::hardware::detail
