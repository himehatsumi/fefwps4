// The host audio sink on the PS4: sceAudioOut's main port, 48 kHz, s16 stereo. Replaces services/audio_xaudio2.cpp and
// services/audio_devices.cpp. sink() in audio_sink.cpp picks make_xaudio2_sink() for [audio] sink = auto when
// default_output_id() is not empty, so the PS4 sink answers to those names: no upstream patch needed.
//
// The audio renderer writes interleaved int16 frames (2 or 6 channels) into a ring; an output thread hands the port one grain
// (256 frames, 5.3 ms) at a time. sceAudioOutOutput blocks until the port takes the grain, so the port's clock paces the
// thread, and the ring level is the queue the renderer paces itself by (has_device_clock). 6 channels are downmixed to stereo.
#include <orbis/AudioOut.h>
#include <orbis/UserService.h>
#include <orbis/libkernel.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "nxrt/audio_sink.h"
#include "nxrt/log.h"

namespace nxrt::audio {
namespace {

constexpr uint32_t kRate = 48000;           // the only rate the main port takes
constexpr uint32_t kGrain = 256;            // frames per sceAudioOutOutput
constexpr uint32_t kRingFrames = 8192;      // power of two
constexpr uint32_t kCapacityFrames = 5760;  // 120 ms: what write() queues before it drops (as the paced sink)
constexpr uint32_t kWarmupFrames = kRate / 2;

int16_t sat16(int v) { return static_cast<int16_t>(std::clamp(v, -32768, 32767)); }

class OrbisSink final : public AudioSink {
public:
    ~OrbisSink() override { close(); }

    bool open(uint32_t sample_rate, uint32_t channels) override {
        std::lock_guard<std::mutex> open_lk(open_mu_);
        if (sample_rate != kRate || (channels != 2 && channels != 6)) {
            NXLOG_W("audio", "sceAudioOut: %u Hz, %u channels is not supported (48000 Hz, 2 or 6 channels)", sample_rate, channels);
            return false;
        }
        if (port_ < 0) {
            static std::once_flag init_once;
            std::call_once(init_once, [] {
                const int rc = sceAudioOutInit();
                NXLOG_I("audio", "sceAudioOutInit rc=0x%08x", static_cast<unsigned>(rc));
            });
            port_ = sceAudioOutOpen(ORBIS_USER_SERVICE_USER_ID_SYSTEM, ORBIS_AUDIO_OUT_PORT_TYPE_MAIN, 0, kGrain, kRate,
                                    ORBIS_AUDIO_OUT_PARAM_FORMAT_S16_STEREO);
            if (port_ < 0) {
                NXLOG_E("audio", "sceAudioOutOpen failed: 0x%08x", static_cast<unsigned>(port_));
                port_ = -1;
                return false;
            }
        }
        {
            std::lock_guard<std::mutex> lk(mu_);
            channels_ = channels;
            rate_ = sample_rate;
            head_ = tail_ = 0;
            running_ = starved_ = false;
            played_ = 0;
        }
        if (!thread_.joinable()) {
            stop_ = false;
            thread_ = std::thread([this] { output_loop(); });
        }
        NXLOG_I("audio", "sceAudioOut: port 0x%08x open, %u Hz, %u channels%s, grain %u, volume %.2f", static_cast<unsigned>(port_),
                sample_rate, channels, channels == 6 ? " (downmixed to stereo)" : "", kGrain, effective_volume());
        return true;
    }

    void close() override {
        std::lock_guard<std::mutex> open_lk(open_mu_);
        if (thread_.joinable()) {
            stop_ = true;
            thread_.join();   // the loop wakes within one grain
        }
        if (port_ >= 0) {
            sceAudioOutClose(port_);
            port_ = -1;
            NXLOG_I("audio", "%s", format_stats(name(), stats()).c_str());
        }
    }

    uint32_t write(const int16_t* pcm, uint32_t frames) override {
        std::lock_guard<std::mutex> lk(mu_);
        frames_written_ += frames;
        if (port_ < 0 || channels_ == 0) return 0;
        const uint32_t room = kCapacityFrames - std::min(kCapacityFrames, head_ - tail_);
        const uint32_t take = std::min(frames, room);
        if (take < frames) frames_dropped_ += frames - take;
        for (uint32_t i = 0; i < take; i++) {
            const int16_t* f = pcm + static_cast<size_t>(i) * channels_;
            int16_t* o = &ring_[2 * ((head_ + i) & (kRingFrames - 1))];
            if (channels_ == 2) {
                o[0] = f[0];
                o[1] = f[1];
            } else {   // FL FR FC LFE BL BR: ITU downmix without the LFE
                const int c = f[2] * 181 / 256, bl = f[4] * 181 / 256, br = f[5] * 181 / 256;
                o[0] = sat16(f[0] + c + bl);
                o[1] = sat16(f[1] + c + br);
            }
        }
        head_ += take;
        frames_accepted_ += take;
        if (take) {
            running_ = true;
            starved_ = false;
        }
        peak_ = std::max(peak_, head_ - tail_);
        return take;
    }

    uint32_t queued_frames() override {
        std::lock_guard<std::mutex> lk(mu_);
        return head_ - tail_;
    }

    bool has_device_clock() const override { return true; }
    const char* name() const override { return "sceAudioOut"; }

    SinkStats stats() override {
        std::lock_guard<std::mutex> lk(mu_);
        SinkStats s;
        s.frames_written = frames_written_;
        s.frames_accepted = frames_accepted_;
        s.frames_dropped = frames_dropped_;
        s.underruns = underruns_;
        s.queued_peak_frames = peak_;
        s.queued_peak = (peak_ + kGrain - 1) / kGrain;
        s.queued_low_frames = low_ == UINT32_MAX ? 0 : low_;
        s.sample_rate = rate_;
        return s;
    }

    void set_paused(bool paused) override { paused_ = paused; }

private:
    void output_loop() {
        int rc = scePthreadSetprio(scePthreadSelf(), 0x100 + 64);   // above the game's threads; the loop sleeps in the port
        NXLOG_I("audio", "sceAudioOut: output thread up (setprio rc=0x%08x)", static_cast<unsigned>(rc));
        alignas(64) int16_t grain[kGrain * 2];
        BoostLimiter limiter;
        int failures = 0;
        while (!stop_.load(std::memory_order_relaxed)) {
            uint32_t got = 0;
            if (!paused_.load(std::memory_order_relaxed) && !audio::paused()) {
                std::lock_guard<std::mutex> lk(mu_);
                const uint32_t level = head_ - tail_;
                if (running_ && played_ >= kWarmupFrames && level < low_) low_ = level;
                got = std::min(level, kGrain);
                for (uint32_t i = 0; i < got; i++) {
                    const int16_t* s = &ring_[2 * ((tail_ + i) & (kRingFrames - 1))];
                    grain[2 * i] = s[0];
                    grain[2 * i + 1] = s[1];
                }
                tail_ += got;
                played_ += got;
                if (running_ && got < kGrain && !starved_) {
                    starved_ = true;
                    underruns_++;
                    if (underruns_ <= 20 || underruns_ % 100 == 0)
                        NXLOG_W("audio", "sceAudioOut: underrun #%llu (%u of %u frames)", static_cast<unsigned long long>(underruns_),
                                got, kGrain);
                }
            }
            std::memset(grain + 2 * got, 0, sizeof(int16_t) * 2 * (kGrain - got));
            const float vol = effective_volume();
            if (vol <= 0.0f) {
                std::memset(grain, 0, sizeof(grain));
            } else if (vol < 1.0f) {
                const int g = static_cast<int>(vol * 65536.0f);
                for (uint32_t i = 0; i < kGrain * 2; i++) grain[i] = static_cast<int16_t>((grain[i] * g) >> 16);
            } else if (vol > 1.0f) {
                apply_boost(grain, kGrain, 2, vol, kRate, limiter);
            }
            rc = sceAudioOutOutput(port_, grain);
            if (rc < 0) {
                if (++failures <= 5) NXLOG_E("audio", "sceAudioOutOutput failed: 0x%08x", static_cast<unsigned>(rc));
                sceKernelUsleep(5000);
            }
        }
        sceAudioOutOutput(port_, nullptr);   // wait for the last grain
    }

    std::mutex open_mu_;   // open/close against each other
    std::mutex mu_;        // the ring and the counters
    std::thread thread_;
    std::atomic<bool> stop_{false}, paused_{false};
    int32_t port_ = -1;
    uint32_t rate_ = 0, channels_ = 0;
    int16_t ring_[kRingFrames * 2] = {};
    uint32_t head_ = 0, tail_ = 0;   // frame counters; level = head_ - tail_ (wraps safely)
    bool running_ = false, starved_ = false;
    uint64_t played_ = 0;
    uint32_t peak_ = 0, low_ = UINT32_MAX;
    uint64_t frames_written_ = 0, frames_accepted_ = 0, frames_dropped_ = 0, underruns_ = 0;
};

const wchar_t kMainPortId[] = L"ps4:main";

}  // namespace

std::shared_ptr<AudioSink> make_xaudio2_sink() { return std::make_shared<OrbisSink>(); }
std::wstring default_output_id() { return kMainPortId; }
std::vector<OutputDevice> list_output_devices() { return {OutputDevice{kMainPortId, "PS4 main output", true}}; }

}  // namespace nxrt::audio
