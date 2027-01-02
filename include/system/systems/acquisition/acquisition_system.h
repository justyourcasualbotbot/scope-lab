#ifndef SCOPE_LAB_SYSTEM_SYSTEMS_ACQUISITION_ACQUISITION_SYSTEM_H_
#define SCOPE_LAB_SYSTEM_SYSTEMS_ACQUISITION_ACQUISITION_SYSTEM_H_

#include <isystem.h>
#include <systems/acquisition/acquisition_types.h>
#include <ws/bus/bus.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace ws::systems::acquisition {

using ClockNowFn = std::function<std::chrono::steady_clock::time_point()>;

struct AcquisitionSystemSettings {
  std::uint64_t max_samples_per_capture = 4'000'000;
  std::uint32_t preview_slab_count = 2;
  std::uint32_t capture_ring_slabs = 8;
  std::string data_dir{"var/captures"};
  bool persist_captures = true;
  std::uint32_t capture_storage_limit_mb = 10240;
  std::uint32_t preview_target_fps = 30;
  std::uint32_t default_envelope_bins = 1200;
  std::uint32_t request_id_cache_size = 64;
  std::uint32_t request_id_ttl_s = 300;

  [[nodiscard]] bool operator==(const AcquisitionSystemSettings&) const =
      default;
};

struct AcquisitionSystemOptions {
  // Optional monotonic clock provider for deterministic request_id TTL tests.
  // When empty, std::chrono::steady_clock::now is used.
  ClockNowFn clock_now;

  // Bounded depth for AcquisitionSystem work admission (bounded rejection with
  // AcquisitionErrorCode::QueueFull on overflow).
  std::size_t max_queue_depth = 64;

  // How long a preview waits for its trigger, without auto_trigger_ms, which
  // the hardware adds. Tests shorten it.
  std::uint32_t preview_timeout_ms = 5000;

  // When to give up on hardware that does not answer a capture or preview.
  // When empty, it follows from the longest time each may take. Tests shorten
  // it.
  std::optional<std::chrono::milliseconds> hardware_reply_timeout;

  // Optional Tier-1 override JSON object (e.g. from config/ci.config.json via
  // ConfigSystem::extract_tier1_overrides("acquisition")), deep-merged over
  // Tier-1 config values before applying Tier-2 user_overrides_json.
  std::string tier1_overrides_json;
};

class AcquisitionSystem final : public ws::systems::ISystem {
 public:
  explicit AcquisitionSystem(ws::Bus& bus);
  AcquisitionSystem(ws::Bus& bus, AcquisitionSystemOptions options);
  ~AcquisitionSystem() override;

  AcquisitionSystem(const AcquisitionSystem&) = delete;
  AcquisitionSystem& operator=(const AcquisitionSystem&) = delete;
  AcquisitionSystem(AcquisitionSystem&&) = delete;
  AcquisitionSystem& operator=(AcquisitionSystem&&) = delete;

  // ISystem lifecycle
  auto initialize(std::filesystem::path const& config_path,
                  std::string_view user_overrides_json)
      -> std::expected<void, ws::systems::SystemError> override;
  auto start() -> std::expected<void, ws::systems::SystemError> override;
  auto stop() -> std::expected<void, ws::systems::SystemError> override;

  // ISystem identity & health
  [[nodiscard]] auto name() const -> std::string_view override;
  [[nodiscard]] auto version() const -> std::string_view override;
  [[nodiscard]] auto health() const -> ws::systems::HealthStatus override;

  // Thread-safe active state queries.
  [[nodiscard]] AcquisitionSystemSettings settings() const;

  // Blocks until all queued and in-flight background persistence jobs complete
  // (or until timeout expires). Returns true when fully drained.
  bool flush_persistence(
      std::chrono::milliseconds timeout = std::chrono::seconds(30));

  // Total number of undecimated preview slabs dropped by the 1-slot
  // drop-oldest preview mailbox since start().
  [[nodiscard]] std::uint64_t preview_frames_dropped() const noexcept;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// Convenience synchronous wrapper over RequestCapture: submits non-blocking
// admission to acquisition.work (preserving concurrent in-flight RequestIdCache
// deduplication and immediate CachedHit responses) and awaits the returned
// CaptureSubmission future on the caller's thread.
//
// On bus, timeout, or upstream hardware failures, returns a CaptureError with
// is_upstream_error() == true: callers must treat wire_domain() and wire_code()
// as the canonical machine-readable identifiers and only switch on error.code
// when !is_upstream_error().
[[nodiscard]] inline CaptureResult request_capture_sync(
    ws::Bus& bus, RequestCapture req,
    std::chrono::milliseconds timeout = std::chrono::seconds{65},
    ws::CommandOptions opts = {}) {
  auto sub_res = bus.send_request<RequestCapture::Response>(
      std::move(req), std::move(opts), timeout);
  if (!sub_res.has_value()) {
    const auto& bus_err = sub_res.error();
    const auto bus_source =
        (bus_err.source.has_value() && !bus_err.source->empty())
            ? bus_err.source
            : std::optional<std::string>(std::string("bus"));
    if (bus_err.code == ws::BusErrorCode::QueueFull) {
      return std::unexpected(CaptureError{
          .error = ws::make_error(AcquisitionErrorCode::QueueFull,
                                  bus_err.message, bus_source, bus_err.context),
          .upstream_domain = std::string("bus"),
          .upstream_code = std::string("QueueFull"),
      });
    }
    if (bus_err.code == ws::BusErrorCode::Timeout) {
      return std::unexpected(CaptureError{
          .error = ws::make_error(AcquisitionErrorCode::CaptureNotFound,
                                  bus_err.message, bus_source, bus_err.context),
          .upstream_domain = std::string("hardware"),
          .upstream_code = std::string("CaptureTimeout"),
      });
    }
    return std::unexpected(CaptureError{
        .error = ws::make_error(AcquisitionErrorCode::CaptureNotFound,
                                bus_err.message, bus_source, bus_err.context),
        .upstream_domain = std::string("bus"),
        .upstream_code = std::string(ws::to_string(bus_err.code)),
    });
  }
  if (!sub_res->has_value()) {
    return std::unexpected(
        CaptureError::from_acquisition(std::move(sub_res->error())));
  }
  return sub_res->value().wait_for(timeout);
}

}  // namespace ws::systems::acquisition

#endif  // SCOPE_LAB_SYSTEM_SYSTEMS_ACQUISITION_ACQUISITION_SYSTEM_H_
