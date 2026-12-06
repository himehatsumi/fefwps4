// Stubs for host services of the PC build that have no PS4 counterpart (or get one in Phase 3):
//   audio device enumeration and the XAudio2 sink  (replaces services/audio_devices.cpp, services/audio_xaudio2.cpp)
//   Media Foundation movie HLE                     (replaces media/movie_mf.cpp; the software decoders in movie_vdec.cpp stay)
//   screenshot album service                       (replaces services/album.cpp)
//   window pixel size                              (replaces gfx/platform.cpp; the PS4 renders at the video-out size)
//   HDR output notes                               (replaces gfx/extras/hdr_*.cpp)
//   F1 settings menu and the title text-box probe  (replaces games/fefw/fefw_menu.cpp (imgui), fefw_twprobe.cpp)
//   PGO profile writer hook of fefw_play.cpp
#include <memory>
#include <string>

#include "fefw_game.h"
#include "nxrt/audio_sink.h"
#include "nxrt/extras.h"
#include "nxrt/log.h"
#include "nxrt/movie.h"
#include "nxrt/platform.h"
#include "services/services_internal.h"

namespace nxrt::gfx {
void wait_screenshot_writes() {}     // vk_renderer.cpp (screenshot worker); referenced by tt_core.cpp
}  // namespace nxrt::gfx

namespace nxrt::audio {
std::wstring default_output_id() { return {}; }
std::vector<OutputDevice> list_output_devices() { return {}; }
std::shared_ptr<AudioSink> make_xaudio2_sink() { return nullptr; }
}  // namespace nxrt::audio

namespace nxrt::media {
bool install_movie_hle() { return false; }
MovieStats movie_stats() { return {}; }
}  // namespace nxrt::media

namespace nxrt::services {
std::shared_ptr<ipc::Service> make_screenshot_app() { return nullptr; }
}  // namespace nxrt::services

namespace nxrt::platform {
void pixel_size(int* w, int* h) {
    if (w) *w = 1920;
    if (h) *h = 1080;
}
}  // namespace nxrt::platform

namespace nxrt::extras {
void hdr_note_layer_luminance(bool, unsigned, unsigned) {}
void hdr_note_window_hdr(int, const float*, const float*) {}
}  // namespace nxrt::extras

namespace nxrt::games::fefw {
void settings_menu(play::UiHost&, gfx::Overlay&) {}
void twprobe_start(uint64_t) {}
}  // namespace nxrt::games::fefw

extern "C" int __llvm_profile_write_file(void) { return -1; }     // no PGO runtime linked
