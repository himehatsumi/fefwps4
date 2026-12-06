#include "ini.h"
#include <stdio.h>
#include <ctype.h>

static std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && isspace((unsigned char)s[a])) a++;
    while (b > a && isspace((unsigned char)s[b - 1])) b--;
    return s.substr(a, b - a);
}

static bool ieq(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); i++)
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) return false;
    return true;
}

void IniFile::parse(const std::string& text) {
    lines_.clear();
    std::string cur;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t nl = text.find('\n', pos);
        std::string raw = text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        pos = nl == std::string::npos ? text.size() : nl + 1;
        if (!raw.empty() && raw.back() == '\r') raw.pop_back();
        Line l;
        l.raw = raw;
        std::string t = trim(raw);
        if (!t.empty() && t[0] == '[' && t.back() == ']') {
            l.kind = 1;
            cur = l.section = trim(t.substr(1, t.size() - 2));
        } else if (!t.empty() && t[0] != ';' && t[0] != '#') {
            size_t eq = t.find('=');
            if (eq != std::string::npos && eq > 0) {
                l.kind = 2;
                l.section = cur;
                l.key = trim(t.substr(0, eq));
                l.value = trim(t.substr(eq + 1));
            }
        }
        lines_.push_back(l);
    }
}

std::string IniFile::serialize() const {
    std::string out;
    for (const Line& l : lines_) { out += l.raw; out += '\n'; }
    return out;
}

bool IniFile::load(const char* path) {
    lines_.clear();
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    std::string text;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) text.append(buf, n);
    fclose(f);
    parse(text);
    return true;
}

bool IniFile::save(const char* path) const {
    std::string text = serialize();
    std::string tmp = std::string(path) + ".tmp";
    FILE* f = fopen(tmp.c_str(), "wb");
    if (!f) return false;
    bool ok = fwrite(text.data(), 1, text.size(), f) == text.size();
    ok = (fclose(f) == 0) && ok;
    if (!ok) { remove(tmp.c_str()); return false; }
    remove(path);                                   // rename onto an existing file is not portable
    if (rename(tmp.c_str(), path) == 0) return true;
    // fall back to writing in place
    f = fopen(path, "wb");
    if (!f) return false;
    ok = fwrite(text.data(), 1, text.size(), f) == text.size();
    return (fclose(f) == 0) && ok;
}

bool IniFile::get(const std::string& section, const std::string& key, std::string& out) const {
    bool found = false;
    for (const Line& l : lines_)                    // the last occurrence wins, like most INI readers
        if (l.kind == 2 && ieq(l.section, section) && ieq(l.key, key)) { out = l.value; found = true; }
    return found;
}

void IniFile::set(const std::string& section, const std::string& key, const std::string& value) {
    int last_in_section = -1;                       // index of the last line that belongs to the section (header or key)
    int last_match = -1;
    for (size_t i = 0; i < lines_.size(); i++) {
        const Line& l = lines_[i];
        if (l.kind == 1 && ieq(l.section, section)) last_in_section = (int)i;
        if (l.kind == 2 && ieq(l.section, section)) {
            last_in_section = (int)i;
            if (ieq(l.key, key)) last_match = (int)i;
        }
    }
    if (last_match >= 0) {
        Line& l = lines_[last_match];
        if (l.value != value) { l.value = value; l.raw = l.key + " = " + value; }
        return;
    }
    Line n;
    n.kind = 2; n.section = section; n.key = key; n.value = value;
    n.raw = key + " = " + value;
    if (last_in_section >= 0) { lines_.insert(lines_.begin() + last_in_section + 1, n); return; }
    if (!lines_.empty() && !trim(lines_.back().raw).empty()) lines_.push_back(Line());   // blank separator
    Line h;
    h.kind = 1; h.section = section; h.raw = "[" + section + "]";
    lines_.push_back(h);
    lines_.push_back(n);
}
