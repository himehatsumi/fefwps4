// The probe's screen layout: a header bar, the scrolling log tail and a status bar, drawn with the shared screen code.
#pragma once
#include <stdint.h>

void screen_render(uint64_t frame, const char* header, const char* status);   // draw + flip + wait
