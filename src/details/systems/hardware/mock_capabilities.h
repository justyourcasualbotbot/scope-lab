#ifndef SCOPE_LAB_DETAILS_SYSTEMS_HARDWARE_MOCK_CAPABILITIES_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_HARDWARE_MOCK_CAPABILITIES_H_

#include <systems/hardware/hardware_types.h>

#include <string_view>

// What the simulator says it can do, before a device profile narrows it.
namespace ws::systems::hardware::detail {

[[nodiscard]] DeviceCapabilities make_ps5444d_live_capabilities();

// For a variant the simulator does not know: only what any model can do.
[[nodiscard]] DeviceCapabilities make_unknown_mock_capabilities(
    std::string_view variant);

}  // namespace ws::systems::hardware::detail

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_HARDWARE_MOCK_CAPABILITIES_H_
