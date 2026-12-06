// 1920x1080 CPU framebuffer (VideoOut), double buffered, with a scrolling text log.
#pragma once
#include <stdint.h>

bool screen_init();                                                   // false => headless
void screen_render(uint64_t frame, const char* header, const char* status);   // draw + flip + wait
