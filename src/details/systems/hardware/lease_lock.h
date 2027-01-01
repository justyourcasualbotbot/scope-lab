#ifndef SCOPE_LAB_DETAILS_SYSTEMS_HARDWARE_LEASE_LOCK_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_HARDWARE_LEASE_LOCK_H_

#include <systems/hardware/hardware_system.h>
#include <systems/hardware/hardware_types.h>

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

namespace ws::systems::hardware::detail {

struct LeaseExpiryResult {
  bool expired = false;
  std::string reason;
  LeaseStatus status;

  [[nodiscard]] bool operator==(const LeaseExpiryResult&) const = default;
};

struct LeaseMutationResult {
  LeaseStatus status;
  bool state_changed = false;
  std::string change_reason;

  [[nodiscard]] bool operator==(const LeaseMutationResult&) const = default;
};

// Thread-safe Observe / Manual control-mode arbitrator with injectable
// monotonic clock for deterministic idle and WebSocket-disconnect grace expiry.
class LeaseLock {
 public:
  explicit LeaseLock(std::uint32_t idle_timeout_s = 300,
                     std::uint32_t ws_disconnect_grace_s = 15,
                     ClockNowFn clock_now = {});

  LeaseLock(const LeaseLock&) = delete;
  LeaseLock& operator=(const LeaseLock&) = delete;
  LeaseLock(LeaseLock&&) = delete;
  LeaseLock& operator=(LeaseLock&&) = delete;

  // Acquires or renews a Manual control lease.
  // - Empty holder_id returns ConfigInvalid.
  // - Evaluates expiry first (populates expired_out if provided).
  // - Observe + renew_only -> LeaseNotOwned.
  // - Observe + !renew_only -> enters Manual mode.
  // - Manual + same holder_id -> renews idle deadline and clears WS grace.
  // - Manual + different holder_id -> ManualLockActive.
  [[nodiscard]] HardwareResult<LeaseMutationResult> acquire(
      std::string_view holder_id,
      const std::optional<std::string>& ws_client_id = std::nullopt,
      bool renew_only = false, LeaseExpiryResult* expired_out = nullptr);

  // Releases a Manual lease owned by holder_id; returns LeaseNotOwned if in
  // Observe mode or owned by a different holder.
  [[nodiscard]] HardwareResult<LeaseMutationResult> release(
      std::string_view holder_id, LeaseExpiryResult* expired_out = nullptr);

  // Admin force-release: unconditionally reverts Manual -> Observe
  // (idempotent when already Observe).
  [[nodiscard]] LeaseMutationResult force_release(
      std::string_view reason = {}, LeaseExpiryResult* expired_out = nullptr);

  // Tightens expires_at_ns to min(expires_at_ns, now + ws_disconnect_grace_s)
  // when Manual mode is held by ws_client_id. Returns true if tightened.
  bool on_ws_client_disconnected(std::string_view ws_client_id,
                                 LeaseExpiryResult* expired_out = nullptr);

  // Evaluates expiry, then permits writes in Observe mode or when holder_id
  // matches the active Manual owner (renewing the owner's idle deadline).
  // Otherwise returns ManualLockActive.
  [[nodiscard]] HardwareResult<void> check_write_allowed(
      std::optional<std::string_view> holder_id,
      LeaseExpiryResult* expired_out = nullptr);

  // Calls publish with the current lease if its end moved by at least 1 s since
  // the last announcement, so constant activity announces once per second.
  // publish runs under the lock: a release that follows is published later.
  // It must not call back into this object.
  void announce_renewal(const std::function<void(LeaseStatus)>& publish);

  // Checks clock_now() against expires_at_ns and reverts Manual -> Observe if
  // expired.
  [[nodiscard]] LeaseExpiryResult evaluate_expiry();

  // Hot-reloads idle and WS-disconnect grace timeouts (clamping active deadline
  // if shortened).
  void update_timeouts(std::uint32_t idle_timeout_s,
                       std::uint32_t ws_disconnect_grace_s);

  [[nodiscard]] LeaseStatus status(LeaseExpiryResult* expired_out = nullptr);

 private:
  [[nodiscard]] std::uint64_t now_ns() const;
  // Converts an internal monotonic deadline to Unix time for reporting.
  [[nodiscard]] std::uint64_t to_wall_ns_locked(std::uint64_t mono_ns) const;
  [[nodiscard]] LeaseStatus build_status_locked(std::uint64_t current_ns) const;
  [[nodiscard]] std::optional<LeaseExpiryResult> evaluate_expiry_locked(
      std::uint64_t current_ns);

  mutable std::mutex mutex_;
  ClockNowFn clock_now_;
  std::uint32_t idle_timeout_s_ = 300;
  std::uint32_t ws_disconnect_grace_s_ = 15;

  ControlMode mode_ = ControlMode::Observe;
  std::optional<std::string> holder_id_ = std::nullopt;
  std::optional<std::string> ws_client_id_ = std::nullopt;
  // Monotonic (clock_now_) values; only LeaseStatus carries Unix time.
  std::uint64_t acquired_at_ns_ = 0;
  std::uint64_t expires_at_ns_ = 0;
  std::uint64_t announced_expires_at_ns_ = 0;
  std::int64_t wall_offset_ns_ = 0;
  bool ws_grace_active_ = false;
};

}  // namespace ws::systems::hardware::detail

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_HARDWARE_LEASE_LOCK_H_
