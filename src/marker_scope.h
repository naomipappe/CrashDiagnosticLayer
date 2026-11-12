// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <vulkan/vulkan.h>

namespace crash_diagnostic_layer {

// Core buffer updates are forbidden in render/video scopes and between
// suspended rendering instances. Vendor markers do not use this restriction.
class CoreMarkerScope {
   public:
    void Reset(bool inherited = false) {
        inherited_ = inherited;
        active_ = false;
        suspended_ = false;
    }
    void Begin(VkRenderingFlags flags = 0) {
        active_ = true;
        suspended_ = (flags & VK_RENDERING_SUSPENDING_BIT) != 0;
    }
    void End() { active_ = false; }
    bool CanWrite() const { return !inherited_ && !active_ && !suspended_; }

   private:
    bool inherited_ = false;
    bool active_ = false;
    bool suspended_ = false;
};

}  // namespace crash_diagnostic_layer
