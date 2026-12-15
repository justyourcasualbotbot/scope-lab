#ifndef SCOPE_LAB_DETAILS_SYSTEMS_HARDWARE_IOSCILLOSCOPE_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_HARDWARE_IOSCILLOSCOPE_H_

#include <systems/hardware/hardware_types.h>

#include <cstdint>
#include <stop_token>

namespace ws::systems::hardware::detail {

// Hardware Abstraction Layer (HAL) interface for oscilloscope drivers
// (MockDriver for deterministic offline builds, PicoDriver for libps5000a).
class IOscilloscope {
 public:
  IOscilloscope() = default;
  virtual ~IOscilloscope() = default;

  IOscilloscope(const IOscilloscope&) = delete;
  IOscilloscope& operator=(const IOscilloscope&) = delete;
  IOscilloscope(IOscilloscope&&) = delete;
  IOscilloscope& operator=(IOscilloscope&&) = delete;

  virtual HardwareResult<void> open() = 0;
  virtual HardwareResult<void> close() = 0;
  [[nodiscard]] virtual bool is_open() const noexcept = 0;

  [[nodiscard]] virtual HardwareResult<DeviceCapabilities> query_capabilities()
      const = 0;
  [[nodiscard]] virtual HardwareResult<AcquisitionConfig> validate_config(
      const AcquisitionConfig& config) const = 0;
  virtual HardwareResult<AcquisitionConfig> apply_config(
      const AcquisitionConfig& config) = 0;

  // Arms the device and writes raw int16_t ADC counts and digital port bitmasks
  // directly into the caller-provided non-owning spans with ZERO heap
  // allocation on the capture hot path.
  virtual HardwareResult<CapturedBlockMetadata> arm_and_capture_into(
      const CaptureBufferTarget& target, std::uint32_t timeout_ms,
      std::stop_token stop_token) = 0;

  // Thread-safe immediate abort of any in-flight arm_and_capture_into() call.
  virtual void abort_capture() noexcept = 0;
};

}  // namespace ws::systems::hardware::detail

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_HARDWARE_IOSCILLOSCOPE_H_
