#include "ui.h"
#include "launch.h"
#include "screen.h"
#include "pad.h"
#include "fw_common.h"
#include "fw_log.h"
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>
#include <orbis/libkernel.h>
#include <orbis/Pad.h>

namespace {

const uint32_t BG = rgb(18, 20, 32), PANEL = rgb(28, 32, 52), FOCUS_BG = rgb(44, 62, 108), ACCENT = rgb(110, 170, 255),
               TEXT = rgb(228, 231, 242), DIM = rgb(112, 118, 140), AMBER = rgb(255, 190, 60), GOOD = rgb(90, 200, 130);

constexpr int ROW_H = 40, LIST_TOP = 200, LIST_BOTTOM = 900, MARGIN = 60, VALUE_X = 1060;
constexpr int MAX_ROWS = (LIST_BOTTOM - LIST_TOP) / ROW_H;      // 17

struct Row { const Group* group; const Field* field; };           // field == nullptr: a group header

struct Ui {
    const Schema& schema;
    Settings& st;
    int tab = 0;
    int focus = 0;           // 0 = Play button, 1.. = field index + 1 within the tab
    int scroll = 0;
    std::vector<Row> rows;
    std::vector<int> field_rows;       // row index of each field
    std::string status;
    int status_frames = 0;
    uint64_t free_dm = 0;
    uint64_t frame = 0;

    Ui(const Schema& s, Settings& settings) : schema(s), st(settings) { rebuild(); }

    void rebuild() {
        rows.clear(); field_rows.clear();
        for (const Group& g : schema.tabs[tab].groups) {
            rows.push_back({&g, nullptr});
            for (const Field& f : g.fields) { field_rows.push_back((int)rows.size()); rows.push_back({&g, &f}); }
        }
        focus = 0; scroll = 0;
    }

    const Field* focused_field() const { return focus > 0 ? rows[field_rows[focus - 1]].field : nullptr; }

    void set_status(const std::string& s) { status = s; status_frames = 150; }

    void ensure_visible() {
        if (focus == 0) { scroll = 0; return; }
        int r = field_rows[focus - 1];
        int top = rows[r - 1].field == nullptr ? r - 1 : r;      // show the group header with its first field
        if (top < scroll) scroll = top;
        if (r >= scroll + MAX_ROWS) scroll = r - MAX_ROWS + 1;
        if (scroll < 0) scroll = 0;
    }

    void change(const Field& f, int dir) {
        if (f.type == "preset") {
            int n = (int)schema.presets.size(), cur = -1;
            std::string id = st.current_preset();
            for (int i = 0; i < n; i++) if (schema.presets[i].id == id) cur = i;
            int next = cur < 0 ? (dir > 0 ? 0 : n - 1) : (cur + dir + n) % n;
            st.apply_preset(schema.presets[next].id);
            return;
        }
        st.step(f, dir);
    }

    // Returns true when Play was chosen.
    bool handle(uint32_t pressed) {
        int nf = (int)field_rows.size();
        if (pressed & ORBIS_PAD_BUTTON_UP) focus = (focus + nf) % (nf + 1);
        if (pressed & ORBIS_PAD_BUTTON_DOWN) focus = (focus + 1) % (nf + 1);
        if (pressed & ORBIS_PAD_BUTTON_L1) { tab = (tab + (int)schema.tabs.size() - 1) % (int)schema.tabs.size(); rebuild(); }
        if (pressed & ORBIS_PAD_BUTTON_R1) { tab = (tab + 1) % (int)schema.tabs.size(); rebuild(); }
        const Field* f = focused_field();
        if (f) {
            if (pressed & ORBIS_PAD_BUTTON_LEFT) change(*f, -1);
            if (pressed & ORBIS_PAD_BUTTON_RIGHT) change(*f, +1);
            if (pressed & ORBIS_PAD_BUTTON_CROSS) change(*f, +1);
        } else if (pressed & ORBIS_PAD_BUTTON_CROSS) {
            return true;
        }
        if (pressed & ORBIS_PAD_BUTTON_TRIANGLE) { st.apply_preset(schema.default_preset); set_status("Reset to the PS4 Slim preset"); }
        if (pressed & ORBIS_PAD_BUTTON_CIRCLE) focus = 0;
        ensure_visible();
        return false;
    }

    static std::vector<std::string> wrap(const std::string& text, size_t cols, size_t max_lines) {
        std::vector<std::string> out;
        std::string line, word;
        auto flush_word = [&]() {
            if (word.empty()) return;
            if (!line.empty() && line.size() + 1 + word.size() > cols) { out.push_back(line); line.clear(); }
            if (!line.empty()) line += ' ';
            line += word;
            word.clear();
        };
        for (char c : text) { if (c == ' ') flush_word(); else word += c; }
        flush_word();
        if (!line.empty()) out.push_back(line);
        if (out.size() > max_lines) {
            out.resize(max_lines);
            std::string& l = out.back();
            if (l.size() + 3 > cols) l.resize(cols - 3);
            l += "...";
        }
        return out;
    }

    std::string value_text(const Field& f) const {
        if (f.unavailable) return "not available on PS4";
        if (f.type == "preset") {
            std::string id = st.current_preset();
            const Preset* p = schema.preset(id);
            return std::string("< ") + (p ? p->label : "Custom") + " >";
        }
        if (f.type == "path" || f.type == "number" || f.type == "text" || f.type == "size") return st.display(f);
        return "< " + st.display(f) + " >";
    }

    void draw() {
        screen_clear(BG);
        screen_fill_rect(0, 0, SCREEN_W, 96, PANEL);
        screen_text(MARGIN, 28, "Fortune's Weave PS4", TEXT, 4);
        char mem[96];
        snprintf(mem, sizeof mem, "Free direct memory: %llu MiB", (unsigned long long)(free_dm / MIB));
        screen_text(SCREEN_W - MARGIN - screen_text_width(mem, 2), 40, mem, DIM, 2);

        // tab bar
        int x = MARGIN + 60;
        screen_text(MARGIN, 128, "L1", DIM, 2);
        for (int i = 0; i < (int)schema.tabs.size(); i++) {
            const std::string& title = schema.tabs[i].title;
            int w = screen_text_width(title.c_str(), 3);
            bool sel = i == tab;
            screen_text(x, 124, title.c_str(), sel ? TEXT : DIM, 3);
            if (sel) screen_fill_rect(x - 8, 156, w + 16, 5, ACCENT);
            x += w + 56;
        }
        screen_text(x - 20, 128, "R1", DIM, 2);
        screen_fill_rect(MARGIN, 168, SCREEN_W - 2 * MARGIN, 2, PANEL);

        // field list
        for (int i = 0; i < MAX_ROWS; i++) {
            int r = scroll + i;
            if (r >= (int)rows.size()) break;
            int y = LIST_TOP + i * ROW_H;
            const Row& row = rows[r];
            if (!row.field) {
                screen_text(MARGIN + 20, y + 10, row.group->title.c_str(), ACCENT, 2);
                continue;
            }
            const Field& f = *row.field;
            bool focused = focus > 0 && field_rows[focus - 1] == r;
            if (focused) screen_fill_rect(MARGIN, y - 4, SCREEN_W - 2 * MARGIN, ROW_H - 2, FOCUS_BG);
            screen_text(MARGIN + 40, y + 6, f.label.c_str(), f.unavailable ? DIM : TEXT, 2);
            std::string warn = f.unavailable ? "" : st.warning(f);
            uint32_t col = f.unavailable ? DIM : !warn.empty() ? AMBER : focused ? ACCENT : TEXT;
            std::string v = value_text(f);
            if (!warn.empty()) v += " (!)";
            screen_text(VALUE_X, y + 6, v.c_str(), col, 2);
        }
        if (scroll > 0) screen_text(SCREEN_W / 2 - 8, LIST_TOP - 22, "^", DIM, 2);
        if (scroll + MAX_ROWS < (int)rows.size()) screen_text(SCREEN_W / 2 - 8, LIST_BOTTOM - 6, "v", DIM, 2);

        // hint area
        int hy = 920;
        const Field* f = focused_field();
        std::vector<std::pair<std::string, uint32_t>> lines;
        if (status_frames > 0) {
            lines.push_back({status, GOOD});
        } else if (f) {
            if (f->unavailable) {
                lines.push_back({"Not available on PS4: " + f->reason, DIM});
            } else {
                std::string w = st.warning(*f);
                if (!w.empty()) lines.push_back({"Warning: " + w, AMBER});
            }
            for (const std::string& l : wrap(f->hint, 86, 3 - lines.size())) lines.push_back({l, TEXT});
        } else {
            lines.push_back({"Press X to save the settings and start the game.", TEXT});
        }
        for (size_t i = 0; i < lines.size() && i < 3; i++) screen_text(MARGIN, hy + (int)i * 26, lines[i].first.c_str(), lines[i].second, 2);

        // Play button
        bool pf = focus == 0;
        screen_fill_rect(1560, 920, 300, 100, pf ? ACCENT : PANEL);
        if (pf) screen_fill_rect(1556, 916, 308, 4, TEXT), screen_fill_rect(1556, 1020, 308, 4, TEXT);
        screen_text(1560 + (300 - screen_text_width("PLAY", 5)) / 2, 920 + 30, "PLAY", pf ? BG : TEXT, 5);

        screen_text(MARGIN, 1046, "Up/Down: move   Left/Right: change   L1/R1: tab   X: select   TRI: reset to PS4 Slim   O: back to Play",
                    DIM, 2);
        screen_flip();
    }
};

}  // namespace

void ui_run(const Schema& schema, Settings& settings) {
    Ui ui(schema, settings);
    uint32_t prev = pad_buttons();
    int hold_frames = 0;
    const uint32_t dpad = ORBIS_PAD_BUTTON_UP | ORBIS_PAD_BUTTON_DOWN | ORBIS_PAD_BUTTON_LEFT | ORBIS_PAD_BUTTON_RIGHT;
    for (;; ui.frame++) {
        uint32_t b = pad_buttons();
        uint32_t pressed = b & ~prev;
        // auto-repeat for the d-pad: after ~0.4 s, every ~0.1 s
        if (b & dpad & prev) { hold_frames++; if (hold_frames > 24 && (hold_frames % 6) == 0) pressed |= b & dpad; }
        else hold_frames = 0;
        prev = b;
        if (ui.frame % 30 == 0) ui.free_dm = dm_available_largest();
        if (ui.status_frames > 0) ui.status_frames--;
        if (ui.handle(pressed)) {
            bool ok = settings.save(DATA_DIR);
            logf("settings save: %s", ok ? "ok" : "FAILED");
            if (!ok) ui.set_status("Could not save the settings to /data/fefwps4/");
            else {
                launch_game();
                prev = pad_buttons();
            }
        }
        ui.draw();
    }
}
