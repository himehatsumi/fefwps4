#include "settings.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static std::string lower(std::string s) {
    for (char& c : s) c = (char)tolower((unsigned char)c);
    return s;
}

static bool parse_number(const std::string& s, double& d) {
    if (s.empty()) return false;
    char* end = nullptr;
    d = strtod(s.c_str(), &end);
    return end && *end == 0;
}

bool values_equal(const std::string& a, const std::string& b) {
    if (lower(a) == lower(b)) return true;
    double x, y;
    return parse_number(a, x) && parse_number(b, y) && fabs(x - y) < 1e-9;
}

static bool truthy(const std::string& v) {
    std::string l = lower(v);
    return l == "1" || l == "true" || l == "yes" || l == "on";
}

std::string Settings::default_for(const Field& f) const {
    if (const Preset* p = schema_.preset(schema_.default_preset))
        for (const auto& kv : p->values) if (kv.first == f.id) return kv.second;
    if (f.type == "range") {
        double d = 0;
        return parse_number(f.default_value, d) ? std::to_string((int)lround(d * 100.0)) : "100";
    }
    return f.default_value;
}

// Value of one field as stored in the ini files, or its default when the key is missing.
std::string Settings::read_field(const Field& f) const {
    const IniFile& ini = file_of(f);
    std::string raw;
    if (f.type == "rate") {
        std::string a, b;
        if (f.keys.size() == 2 && (ini.get(f.section, f.keys[0], a) || ini.get(f.section, f.keys[1], b)))
            return truthy(b) ? "120" : truthy(a) ? "60" : "30";
        return default_for(f);
    }
    if (f.key.empty() || !ini.get(f.section, f.key, raw)) return default_for(f);
    if (f.type == "range") {
        double d = 0;
        if (!parse_number(raw, d)) return default_for(f);
        int pct = (int)lround(d * 100.0);
        if (pct < 0) pct = 0;
        if (pct > f.max_percent) pct = f.max_percent;
        return std::to_string(pct);
    }
    if (f.type == "toggle") {
        std::string l = lower(raw);
        bool off = l == "0" || l == "false" || l == "no" || l == "off" || (f.choices.size() > 1 && l == lower(f.choices[1].value));
        return f.choices.size() > 1 ? f.choices[off ? 1 : 0].value : raw;
    }
    if (f.type == "select") {
        for (const auto& al : f.aliases) if (lower(al.first) == lower(raw)) { raw = al.second; break; }
        for (const Choice& c : f.choices) if (values_equal(c.value, raw)) return c.value;
        return default_for(f);        // a value this app cannot show: replaced by the default only if the user changes it (see write)
    }
    return raw;
}

void Settings::load_text(const std::string& game_ini, const std::string& controls_ini) {
    game_.parse(game_ini);
    controls_.parse(controls_ini);
    values_.clear();
    for (const Tab& t : schema_.tabs)
        for (const Group& g : t.groups)
            for (const Field& f : g.fields)
                if (f.type != "preset") values_[f.id] = read_field(f);
    loaded_ = values_;
}

bool Settings::load(const std::string& dir) {
    IniFile g, c;
    bool a = g.load((dir + "/fefw.ini").c_str());
    bool b = c.load((dir + "/controls.ini").c_str());
    load_text(g.serialize(), c.serialize());
    return a && b;
}

void Settings::write_to_ini() {
    for (const Tab& t : schema_.tabs)
        for (const Group& g : t.groups)
            for (const Field& f : g.fields) {
                if (f.type == "preset" || f.file == "config" || f.type == "size" || f.type == "path" || f.type == "text" ||
                    f.type == "number")
                    continue;
                IniFile& ini = file_of(f);
                const std::string& v = values_[f.id];
                std::string tmp;
                bool present = f.type == "rate" ? (f.keys.size() == 2 && ini.get(f.section, f.keys[0], tmp)) : ini.get(f.section, f.key, tmp);
                bool changed = !values_equal(v, loaded_[f.id]);
                if (!changed && (present || f.unavailable)) continue;     // keep the user's own spelling of an unchanged value
                if (f.type == "rate") {
                    ini.set(f.section, f.keys[0], v == "60" ? "1" : "0");
                    ini.set(f.section, f.keys[1], v == "120" ? "1" : "0");
                } else if (f.type == "range") {
                    char buf[32];
                    snprintf(buf, sizeof buf, "%.2f", atoi(v.c_str()) / 100.0);
                    ini.set(f.section, f.key, buf);
                } else {
                    ini.set(f.section, f.key, v);
                }
            }
    loaded_ = values_;
}

bool Settings::save(const std::string& dir) {
    write_to_ini();
    bool a = game_.save((dir + "/fefw.ini").c_str());
    bool b = controls_.save((dir + "/controls.ini").c_str());
    return a && b;
}

const std::string& Settings::value(const Field& f) const {
    static const std::string empty;
    auto it = values_.find(f.id);
    return it == values_.end() ? empty : it->second;
}

void Settings::step(const Field& f, int dir) {
    if (f.unavailable) return;
    std::string& v = values_[f.id];
    if (f.type == "range") {
        int p = atoi(v.c_str()) + dir * f.step_percent;
        if (p < 0) p = 0;
        if (p > f.max_percent) p = f.max_percent;
        v = std::to_string(p);
        return;
    }
    int n = (int)f.choices.size(), cur = -1;
    for (int i = 0; i < n; i++) if (values_equal(f.choices[i].value, v)) cur = i;
    for (int k = 1; k <= n; k++) {
        int i = ((cur < 0 ? (dir > 0 ? -1 : 0) : cur) + dir * k % n + n) % n;
        if (!f.choices[i].unavailable) { v = f.choices[i].value; return; }
    }
}

std::string Settings::display(const Field& f) const {
    const std::string& v = value(f);
    if (f.type == "range") return v + "%";
    for (const Choice& c : f.choices) if (values_equal(c.value, v)) return c.label;
    return v;
}

std::string Settings::warning(const Field& f) const {
    for (const Choice& c : f.choices) if (values_equal(c.value, value(f))) return c.warn;
    return "";
}

void Settings::apply_preset(const std::string& id) {
    const Preset* p = schema_.preset(id);
    if (!p) return;
    for (const auto& kv : p->values) if (schema_.find(kv.first)) values_[kv.first] = kv.second;
}

std::string Settings::current_preset() const {
    for (const Preset& p : schema_.presets) {
        bool all = true;
        for (const auto& kv : p.values) {
            auto it = values_.find(kv.first);
            if (it != values_.end() && !values_equal(it->second, kv.second)) { all = false; break; }
        }
        if (all) return p.id;
    }
    return "";
}
