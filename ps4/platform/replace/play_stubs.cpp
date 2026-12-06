// Stubs for src/gfx/play/play_types.cpp (key/pad vocabulary of the play-mode input config: names, parsers). The file needs SDL's
// scancode tables; the PS4 maps scePad buttons to the game's pad directly (Phase 3 input), so the keyboard/mouse vocabulary is empty:
// parsers report "unknown", names are empty. Replaces: runtime/src/gfx/play/play_types.cpp.
#include <string>

#include "play_types.h"

namespace nxrt::play {
const char* ctx_name(Ctx) { return ""; }
bool parse_ctx(const std::string&, Ctx*) { return false; }
const char* trig_name(Trig) { return ""; }
bool parse_trig(const std::string&, Trig*) { return false; }
const ActInfo& act_info(Act) {
    static const ActInfo none{};
    return none;
}
bool parse_act(const std::string&, Act*) { return false; }
bool parse_output(const std::string&, Output*, std::string* err) {
    if (err) *err = "keyboard/mouse bindings are not supported on the PS4";
    return false;
}
std::string output_text(const Output&) { return {}; }
std::string input_name(const InputId&) { return {}; }
bool parse_input(const std::string&, InputId*) { return false; }
const char* pad_src_name(PadSrc) { return ""; }
bool parse_pad_src(const std::string&, PadSrc*) { return false; }
const char* prompt_style_name(PromptStyle) { return "playstation"; }
bool parse_prompt_style(const std::string&, PromptStyle*) { return false; }
const char* corner_name(Corner) { return ""; }
bool parse_corner(const std::string&, Corner*) { return false; }
const char* key_alt_yaw() { return ""; }
const char* key_alt_pitch() { return ""; }
const char* key_wheel_cycles() { return ""; }
const char* key_alt_orbit() { return ""; }
const char* key_alt_camera() { return ""; }
const char* key_alt_sens() { return ""; }
}  // namespace nxrt::play
