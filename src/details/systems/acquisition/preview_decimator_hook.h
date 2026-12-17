#ifndef SCOPE_LAB_DETAILS_SYSTEMS_ACQUISITION_PREVIEW_DECIMATOR_HOOK_H_
#define SCOPE_LAB_DETAILS_SYSTEMS_ACQUISITION_PREVIEW_DECIMATOR_HOOK_H_

#include <functional>
#include <utility>

namespace ws::systems::acquisition {
class AcquisitionSystem;
}  // namespace ws::systems::acquisition

namespace ws::systems::acquisition::detail {

// Internal-only test seam (never exposed in include/system/) to synchronize
// the preview decimator thread deterministically in unit tests.
void set_preview_decimate_hook(const AcquisitionSystem& system,
                               std::function<void()> hook);

void clear_preview_decimate_hook(const AcquisitionSystem& system) noexcept;

class ScopedPreviewDecimateHook {
 public:
  ScopedPreviewDecimateHook(const AcquisitionSystem& system,
                            std::function<void()> hook)
      : system_(&system) {
    set_preview_decimate_hook(*system_, std::move(hook));
  }

  ~ScopedPreviewDecimateHook() {
    if (system_ != nullptr) {
      clear_preview_decimate_hook(*system_);
    }
  }

  ScopedPreviewDecimateHook(const ScopedPreviewDecimateHook&) = delete;
  ScopedPreviewDecimateHook& operator=(const ScopedPreviewDecimateHook&) =
      delete;
  ScopedPreviewDecimateHook(ScopedPreviewDecimateHook&&) = delete;
  ScopedPreviewDecimateHook& operator=(ScopedPreviewDecimateHook&&) = delete;

 private:
  const AcquisitionSystem* system_ = nullptr;
};

}  // namespace ws::systems::acquisition::detail

#endif  // SCOPE_LAB_DETAILS_SYSTEMS_ACQUISITION_PREVIEW_DECIMATOR_HOOK_H_
