// Stubs for the Vulkan-side services of the NVN front end (Phase 3: the GNM back end in ps4/gfx supplies the real ones).
// Replaces: nvn_tex_edit.cpp (texture pixel edit hooks; needs gpu::device()), nvn_residency.cpp (texture residency demotion).
// With no edit hooks and no residency, texture preparation behaves as a plain transcode/upload.
#include "nvn_residency.h"
#include "nvn_texdata.h"

namespace nxrt::nvn::be {
bool tex_edit_active() { return false; }
TexEditKey tex_edit_match(const Texture&, const uint8_t*) { return {}; }
bool tex_edit_lookup(const TexEditKey&, VkFormat, std::vector<uint8_t>&) { return false; }
void tex_edit_store(const TexEditKey&, VkFormat, const std::vector<uint8_t>&, double) {}
void tex_edit_abandon(const TexEditKey&, VkFormat) {}
void tex_edit_level(uint64_t, uint32_t, uint32_t, uint32_t, uint8_t*) {}
void tex_edit_note(const Texture&) {}
int tex_edit_quality() { return 1; }

namespace gpu {
bool residency_on() { return false; }
bool spirv_pool_feedback(std::vector<uint32_t>&) { return true; }   // nothing to mark
void residency_unmarked() {}
}  // namespace gpu
}  // namespace nxrt::nvn::be
