// Pad/user-service init adapted from OpenOrbis samples/input/controller.cpp (GPL-3.0).
#include "pad.h"
#include "fw_log.h"
#include "fw_common.h"
#include <stdio.h>
#include <string.h>
#include <orbis/libkernel.h>
#include <orbis/Pad.h>
#include <orbis/UserService.h>

static int g_pad = -1;

bool pad_init() {
    OrbisUserServiceInitializeParams p;
    p.priority = ORBIS_KERNEL_PRIO_FIFO_LOWEST;
    int rc = sceUserServiceInitialize(&p);
    logf("sceUserServiceInitialize rc=0x%08x", HEX(rc));
    int32_t user = 0;
    rc = sceUserServiceGetInitialUser(&user);
    logf("sceUserServiceGetInitialUser rc=0x%08x user=%d", HEX(rc), user);
    rc = scePadInit();
    logf("scePadInit rc=0x%08x", HEX(rc));
    g_pad = scePadOpen(user, 0, 0, nullptr);
    logf("scePadOpen handle=0x%08x", HEX(g_pad));
    return g_pad >= 0;
}

int pad_handle() { return g_pad; }

uint32_t pad_buttons() {
    if (g_pad < 0) return 0;
    OrbisPadData d;
    memset(&d, 0, sizeof d);
    if (scePadReadState(g_pad, &d) != 0) return 0;
    return d.buttons;
}

void pad_describe(uint32_t b, char* out, int n) {
    static const struct { uint32_t m; const char* s; } names[] = {
        {ORBIS_PAD_BUTTON_CROSS, "X"}, {ORBIS_PAD_BUTTON_CIRCLE, "O"}, {ORBIS_PAD_BUTTON_SQUARE, "SQ"},
        {ORBIS_PAD_BUTTON_TRIANGLE, "TRI"}, {ORBIS_PAD_BUTTON_L1, "L1"}, {ORBIS_PAD_BUTTON_R1, "R1"},
        {ORBIS_PAD_BUTTON_L2, "L2"}, {ORBIS_PAD_BUTTON_R2, "R2"}, {ORBIS_PAD_BUTTON_L3, "L3"},
        {ORBIS_PAD_BUTTON_R3, "R3"}, {ORBIS_PAD_BUTTON_OPTIONS, "OPT"}, {ORBIS_PAD_BUTTON_UP, "UP"},
        {ORBIS_PAD_BUTTON_DOWN, "DOWN"}, {ORBIS_PAD_BUTTON_LEFT, "LEFT"}, {ORBIS_PAD_BUTTON_RIGHT, "RIGHT"},
        {ORBIS_PAD_BUTTON_TOUCH_PAD, "TOUCH"},
    };
    int len = snprintf(out, n, "pad 0x%08x:", HEX(b));
    for (auto& e : names)
        if ((b & e.m) && len < n - 8) len += snprintf(out + len, n - len, " %s", e.s);
}
