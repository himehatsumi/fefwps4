// Settings model: the current value of every schema field, read from and written to fefw.ini and controls.ini.
// Portable C++17 (the UI and the console code live elsewhere), so it can be tested on the host.
#pragma once
#include "ini.h"
#include "schema.h"
#include <map>
#include <string>

class Settings {
public:
    explicit Settings(const Schema& schema) : schema_(schema) {}

    // Reads the two files' text. A field whose key is missing takes the PS4 Slim preset's value (else the schema default).
    void load_text(const std::string& game_ini, const std::string& controls_ini);
    bool load(const std::string& dir);                      // dir/fefw.ini and dir/controls.ini; true only if both existed
    // Writes every available field that changed or is missing from its file, and PS4-only presets keys that changed.
    void write_to_ini();
    bool save(const std::string& dir);                      // write_to_ini() then writes both files (dir must exist)
    const IniFile& game() const { return game_; }
    const IniFile& controls() const { return controls_; }

    const std::string& value(const Field& f) const;         // choice value, percent for ranges, raw text otherwise
    void set_value(const Field& f, const std::string& v) { values_[f.id] = v; }
    void step(const Field& f, int dir);                     // -1 / +1: next available choice (wraps) or range step (clamped)
    std::string display(const Field& f) const;              // text shown for the current value
    std::string warning(const Field& f) const;              // "" or the warning text of the current choice
    void apply_preset(const std::string& id);               // sets the preset's fields
    std::string current_preset() const;                     // id of the preset all its values match, "" for custom
    std::string default_for(const Field& f) const;

private:
    std::string read_field(const Field& f) const;
    IniFile& file_of(const Field& f) { return f.file == "controls" ? controls_ : game_; }
    const IniFile& file_of(const Field& f) const { return f.file == "controls" ? controls_ : game_; }
    const Schema& schema_;
    IniFile game_, controls_;
    std::map<std::string, std::string> values_, loaded_;
};

bool values_equal(const std::string& a, const std::string& b);   // equal as text (ignoring case) or as numbers
