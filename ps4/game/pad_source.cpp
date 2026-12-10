// The DualShock 4 as the game's player-1 pad: an nxrt::hid::InputSource over scePad (the hid service samples it every 5 ms),
// plus the game's rumble on the pad's two motors.
//
// The state goes through upstream's play-mode mapping (runtime/src/gfx/play/pad_map.h, the same pure function the PC uses for
// an SDL pad): scePad is first put in SDL's layout (buttons by position, PlayStation symbols counting as the labels A B X Y), so
// with the default settings Cross is Switch A, Circle B, Square X, Triangle Y, Options is Plus and the touch pad click Minus.
//
// [ps4] auto_press (fefw.ini) scripts taps for runs without a person at the pad: "25:A,30:A,32.5:DOWN" taps each button for
// 150 ms at that many seconds after the source was installed. Off when empty. Without it, a one-shot file /data/fefwps4/auto_press
// with the same text is used and deleted (one run only, so a manual start never gets scripted presses).
#include <orbis/Pad.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "gfx/play/pad_map.h"
#include "nxrt/config.h"
#include "nxrt/input_source.h"
#include "nxrt/log.h"
#include "nxrt/platform.h"

int pad_handle();   // ps4/common/pad.cpp: the pad the settings app opened for the initial user, -1 if none

namespace {

using nxrt::hid::btn;
using Clock = std::chrono::steady_clock;

// SDL_GamepadButton numbers (nxrt/platform.h GamepadRaw)
enum : uint32_t { kSouth = 0, kEast, kWest, kNorth, kBack, kGuide, kStart, kLStick, kRStick, kLShoulder, kRShoulder,
                  kDUp, kDDown, kDLeft, kDRight };

void to_raw(const OrbisPadData& d, nxrt::platform::GamepadRaw* raw) {
    static const struct { uint32_t orbis, sdl; } map[] = {
        {ORBIS_PAD_BUTTON_CROSS, kSouth},  {ORBIS_PAD_BUTTON_CIRCLE, kEast}, {ORBIS_PAD_BUTTON_SQUARE, kWest},
        {ORBIS_PAD_BUTTON_TRIANGLE, kNorth}, {ORBIS_PAD_BUTTON_TOUCH_PAD, kBack}, {ORBIS_PAD_BUTTON_OPTIONS, kStart},
        {ORBIS_PAD_BUTTON_L3, kLStick},    {ORBIS_PAD_BUTTON_R3, kRStick},   {ORBIS_PAD_BUTTON_L1, kLShoulder},
        {ORBIS_PAD_BUTTON_R1, kRShoulder}, {ORBIS_PAD_BUTTON_UP, kDUp},      {ORBIS_PAD_BUTTON_DOWN, kDDown},
        {ORBIS_PAD_BUTTON_LEFT, kDLeft},   {ORBIS_PAD_BUTTON_RIGHT, kDRight},
    };
    raw->buttons = 0;
    for (const auto& m : map)
        if (d.buttons & m.orbis) raw->buttons |= 1u << m.sdl;
    // sticks 0..255 (128 centre, y down = +, as SDL): to -32767..32767; triggers 0..255 to 0..32767
    auto axis = [](uint8_t v) { return static_cast<int16_t>((static_cast<int>(v) * 2 - 255) * 32767 / 255); };
    raw->axes[0] = axis(d.leftStick.x);
    raw->axes[1] = axis(d.leftStick.y);
    raw->axes[2] = axis(d.rightStick.x);
    raw->axes[3] = axis(d.rightStick.y);
    raw->axes[4] = static_cast<int16_t>(d.analogButtons.l2 * 32767 / 255);
    raw->axes[5] = static_cast<int16_t>(d.analogButtons.r2 * 32767 / 255);
    for (int i = 0; i < 4; ++i) raw->face_label[i] = static_cast<uint8_t>(i);   // Cross, Circle, Square, Triangle = A, B, X, Y
}

uint64_t button_by_name(const std::string& n) {
    static const struct { const char* name; nxrt::hid::NpadButtonBit bit; } names[] = {
        {"A", nxrt::hid::kBtnA}, {"B", nxrt::hid::kBtnB}, {"X", nxrt::hid::kBtnX}, {"Y", nxrt::hid::kBtnY},
        {"L", nxrt::hid::kBtnL}, {"R", nxrt::hid::kBtnR}, {"ZL", nxrt::hid::kBtnZL}, {"ZR", nxrt::hid::kBtnZR},
        {"PLUS", nxrt::hid::kBtnPlus}, {"MINUS", nxrt::hid::kBtnMinus}, {"UP", nxrt::hid::kBtnUp},
        {"DOWN", nxrt::hid::kBtnDown}, {"LEFT", nxrt::hid::kBtnLeft}, {"RIGHT", nxrt::hid::kBtnRight},
    };
    for (const auto& e : names)
        if (n == e.name) return btn(e.bit);
    return 0;
}

struct Tap {
    double at_s;
    uint64_t buttons;
    std::string text;
};

std::vector<Tap> parse_auto_press(const std::string& spec) {
    std::vector<Tap> taps;
    size_t i = 0;
    while (i < spec.size()) {
        size_t end = spec.find(',', i);
        if (end == std::string::npos) end = spec.size();
        const std::string item = spec.substr(i, end - i);
        i = end + 1;
        const size_t colon = item.find(':');
        if (colon == std::string::npos) continue;
        const double at = std::atof(item.substr(0, colon).c_str());
        std::string name = item.substr(colon + 1);
        name.erase(std::remove(name.begin(), name.end(), ' '), name.end());
        if (const uint64_t b = button_by_name(name); b && at >= 0) taps.push_back({at, b, item});
        else NXLOG_W("pad", "auto_press: '%s' ignored (want seconds:button, button one of A B X Y L R ZL ZR PLUS MINUS UP DOWN LEFT RIGHT)",
                     item.c_str());
    }
    std::sort(taps.begin(), taps.end(), [](const Tap& a, const Tap& b) { return a.at_s < b.at_s; });
    return taps;
}

class Ps4PadSource : public nxrt::hid::InputSource {
public:
    Ps4PadSource(int handle, std::vector<Tap> taps) : handle_(handle), taps_(std::move(taps)), start_(Clock::now()) {}

    void poll(nxrt::hid::InputSnapshot& out) override {
        nxrt::hid::NpadInput& p = out.npad[0];
        p.connected = true;   // player 1 stays connected even when the pad drops out, as the default source does
        p.style = nxrt::hid::NpadStyle::FullKey;
        OrbisPadData d;
        std::memset(&d, 0, sizeof d);
        if (handle_ >= 0 && scePadReadState(handle_, &d) == 0 && d.connected) {
            nxrt::platform::GamepadRaw raw;
            to_raw(d, &raw);
            nxrt::play::map_pad(raw, cfg_, &p);
        }
        p.buttons |= scripted();
        note_buttons(p.buttons);
    }

    const nxrt::play::PadSettings& settings() const { return cfg_; }

private:
    uint64_t scripted() {
        if (next_ >= taps_.size() && !held_) return 0;
        const double t = std::chrono::duration<double>(Clock::now() - start_).count();
        if (held_ && t >= release_at_) held_ = 0;
        if (!held_ && next_ < taps_.size() && t >= taps_[next_].at_s) {
            held_ = taps_[next_].buttons;
            release_at_ = t + 0.15;
            NXLOG_I("pad", "auto_press: %s (at %.1f s)", taps_[next_].text.c_str(), t);
            ++next_;
        }
        return held_;
    }
    void note_buttons(uint64_t b) {   // logs changes of the face/shoulder/system buttons (not the derived stick directions)
        const uint64_t shown = b & 0xFFFFull;
        if (shown == last_ || logged_ >= 2000) return;
        last_ = shown;
        ++logged_;
        NXLOG_I("pad", "buttons 0x%04llx", static_cast<unsigned long long>(shown));
    }

    int handle_;
    nxrt::play::PadSettings cfg_;   // the PC defaults: labels (Cross = A), 10 % dead zones, triggers at 35 %
    std::vector<Tap> taps_;
    size_t next_ = 0;
    uint64_t held_ = 0;
    double release_at_ = 0;
    Clock::time_point start_;
    uint64_t last_ = 0;
    int logged_ = 0;
};

// Rumble: the newest value per hand; both hands drive both motors (low band -> large motor, high band -> small motor), strongest wins.
struct Rumble {
    std::mutex mu;
    int handle = -1;
    nxrt::play::PadSettings cfg;
    nxrt::hid::VibrationValue hand[2];
    uint8_t last_large = 0, last_small = 0;
};

void on_vibration(uint32_t slot, int hand, const nxrt::hid::VibrationValue& v, void* user) {
    auto* r = static_cast<Rumble*>(user);
    if (slot != 0 || hand < 0 || hand > 1) return;
    std::lock_guard<std::mutex> lk(r->mu);
    r->hand[hand] = v;
    uint16_t low = 0, high = 0, l2 = 0, h2 = 0;
    nxrt::play::map_rumble(r->hand[0].amp_low, r->hand[0].amp_high, r->cfg, &low, &high);
    nxrt::play::map_rumble(r->hand[1].amp_low, r->hand[1].amp_high, r->cfg, &l2, &h2);
    OrbisPadVibeParam vp;
    vp.lgMotor = static_cast<uint8_t>(std::max(low, l2) >> 8);
    vp.smMotor = static_cast<uint8_t>(std::max(high, h2) >> 8);
    if (vp.lgMotor == r->last_large && vp.smMotor == r->last_small) return;
    r->last_large = vp.lgMotor;
    r->last_small = vp.smMotor;
    scePadSetVibration(r->handle, &vp);
}

}  // namespace

std::string take_auto_press_file() {
    const char* path = "/data/fefwps4/auto_press";
    FILE* f = std::fopen(path, "rb");
    if (!f) return {};
    char buf[1024] = {};
    const size_t n = std::fread(buf, 1, sizeof buf - 1, f);
    std::fclose(f);
    std::remove(path);
    std::string s(buf, n);
    s.erase(std::remove_if(s.begin(), s.end(), [](char c) { return c == '\r' || c == '\n'; }), s.end());
    NXLOG_I("pad", "auto_press from %s (deleted): %s", path, s.c_str());
    return s;
}

void ps4_pad_install() {
    const int h = pad_handle();
    std::string spec = nxrt::config_get_str("ps4", "auto_press", "");
    if (spec.empty()) spec = take_auto_press_file();
    std::vector<Tap> taps = parse_auto_press(spec);
    auto src = std::make_shared<Ps4PadSource>(h, std::move(taps));
    nxrt::hid::set_input_source(src);
    if (h >= 0) {
        static Rumble rumble;
        rumble.handle = h;
        rumble.cfg = src->settings();
        nxrt::hid::set_vibration_sink(on_vibration, &rumble);
    }
    NXLOG_I("pad", "DualShock 4 as player 1 (scePad handle 0x%x%s); Cross = A, Circle = B, Square = X, Triangle = Y, Options = Plus, "
                   "touch pad = Minus", static_cast<unsigned>(h), h < 0 ? ": no pad open, scripted presses only" : "");
}
