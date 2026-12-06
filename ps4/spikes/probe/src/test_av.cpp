// audio: 1 s of a quiet 440 Hz tone on the main port (48 kHz, s16 stereo, 256-sample grains).
// API usage follows OpenOrbis samples/audio-wav (GPL-3.0).
#include "common.h"
#include "log.h"
#include <math.h>
#include <orbis/libkernel.h>
#include <orbis/AudioOut.h>
#include <orbis/UserService.h>

void test_audio() {
    int rc = sceAudioOutInit();
    logf("sceAudioOutInit rc=0x%08x", HEX(rc));
    int h = sceAudioOutOpen(ORBIS_USER_SERVICE_USER_ID_SYSTEM, ORBIS_AUDIO_OUT_PORT_TYPE_MAIN, 0, 256, 48000, ORBIS_AUDIO_OUT_PARAM_FORMAT_S16_STEREO);
    logf("sceAudioOutOpen(main, 256 grain, 48000, S16_STEREO) handle=0x%08x", HEX(h));
    if (h <= 0) return;

    static int16_t grain[256 * 2];
    const int grains = 48000 / 256;     // ~1 s
    double phase = 0.0;
    int failures = 0;
    uint64_t t0 = sceKernelGetProcessTime();
    for (int g = 0; g < grains; g++) {
        for (int i = 0; i < 256; i++) {
            int16_t v = (int16_t)(sin(phase) * 2500.0);
            phase += 2.0 * 3.14159265358979 * 440.0 / 48000.0;
            grain[2 * i] = v; grain[2 * i + 1] = v;
        }
        int r = sceAudioOutOutput(h, grain);
        if (r < 0) { if (++failures <= 3) logf("sceAudioOutOutput FAILED rc=0x%08x at grain %d", HEX(r), g); }
        if (sceKernelGetProcessTime() - t0 > 4000000) { logf("audio: aborting after 4 s at grain %d", g); break; }
    }
    sceAudioOutOutput(h, nullptr);      // wait for the last grain
    logf("audio: %d grains output in %.3f s, failures=%d", grains, (double)(sceKernelGetProcessTime() - t0) / 1e6, failures);
    rc = sceAudioOutClose(h);
    logf("sceAudioOutClose rc=0x%08x", HEX(rc));
}
