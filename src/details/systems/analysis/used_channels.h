#ifndef SCOPE_LAB_DETAILS_SYSTEMS_ANALYSIS_USED_CHANNELS_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_ANALYSIS_USED_CHANNELS_H_

#include <systems/acquisition/acquisition_types.h>

#include <string>
#include <string_view>
#include <vector>

namespace ws::systems::analysis::detail {

// Names the channels and digital pins or ports that a successful plugin run was
// asked to use, going by the parameter names that plugins share:
//   channel (or the params schema's default for it), reference_channel, pins
// A plugin with a `pins` parameter and none of these uses every enabled port.
// Empty when the plugin's parameters name no channel.
[[nodiscard]] std::vector<std::string> used_channels(
    std::string_view params_json, std::string_view params_schema_json,
    const ws::systems::acquisition::SampleMetadata& metadata);

}  // namespace ws::systems::analysis::detail

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_ANALYSIS_USED_CHANNELS_H_
