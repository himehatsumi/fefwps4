// Stand-in for volk.h: the runtime's NVN front end only needs Vulkan's types and enums from it (no Vulkan code runs on the PS4).
// The real Vulkan headers come from the Vulkan SDK/Vulkan-Headers found by host/scripts/ps4_runtime.py.
#pragma once
#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include <vulkan/vulkan.h>
