// 1920x1080 CPU framebuffer on sceVideoOut, double buffered. Draw into the back buffer, then screen_flip().
#pragma once
#include <stdint.h>

constexpr int SCREEN_W = 1920, SCREEN_H = 1080;

constexpr uint32_t rgb(uint8_t r, uint8_t g, uint8_t b) { return 0x80000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | b; }

bool screen_init();                                                       // false => headless
void screen_clear(uint32_t color);
void screen_fill_rect(int x, int y, int w, int h, uint32_t color);        // clipped
// 8x8 font scaled by `scale`; (x, y) is the top-left pixel, each character advances 8*scale. Non-ASCII draws as '?'.
void screen_text(int x, int y, const char* s, uint32_t color, int scale);
int screen_text_width(const char* s, int scale);
void screen_flip();                                                       // present the back buffer (vsync), then swap
void screen_shutdown();                                                   // close video out and free the framebuffers (the game takes the display over)
