#include "screen_log.h"
#include "screen.h"
#include "log.h"
#include <stdio.h>
#include <string>
#include <vector>

static const int SCALE = 2, CELL_W = 8 * SCALE, CELL_H = 9 * SCALE;   // 16x18 cells
static const int COLS = SCREEN_W / CELL_W, ROWS = SCREEN_H / CELL_H;  // 120 x 60

static uint32_t line_color(const std::string& l) {
    if (l.find("FAIL") != std::string::npos || l.find("TIMEOUT") != std::string::npos) return rgb(255, 110, 110);
    if (l.find("BEGIN ") != std::string::npos) return rgb(120, 220, 255);
    if (l.find("END ") != std::string::npos || l.find("PROBE DONE") != std::string::npos) return rgb(130, 255, 130);
    return rgb(215, 215, 215);
}

static void text_row(int row, const std::string& s, uint32_t color) {
    screen_text(0, row * CELL_H, s.substr(0, COLS).c_str(), color, SCALE);
}

void screen_render(uint64_t frame, const char* header, const char* status) {
    screen_clear(rgb(12, 12, 24));
    char hdr[160];
    snprintf(hdr, sizeof hdr, "fefwps4 probe | frame %llu | %s", (unsigned long long)frame, header);
    screen_fill_rect(0, 0, SCREEN_W, CELL_H, rgb(40, 40, 90));
    text_row(0, hdr, rgb(255, 255, 255));

    std::vector<std::string> lines;
    log_screen_tail(lines, ROWS - 2);
    int row = 1 + (int)((ROWS - 2) - lines.size());
    for (const std::string& l : lines) text_row(row++, l, line_color(l));

    screen_fill_rect(0, (ROWS - 1) * CELL_H, SCREEN_W, CELL_H, rgb(40, 70, 40));
    text_row(ROWS - 1, status, rgb(255, 255, 255));
    screen_flip();
}
