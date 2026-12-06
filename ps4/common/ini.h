// Minimal INI file that keeps everything it does not touch: comments, blank lines, unknown sections and keys, and the order of
// lines. Portable C++17 (no console headers) so it can be tested on the host.
#pragma once
#include <string>
#include <vector>

class IniFile {
public:
    void parse(const std::string& text);              // replaces the contents; accepts \n and \r\n
    std::string serialize() const;                    // lines joined with \n; untouched lines come back byte for byte
    bool load(const char* path);                      // false if the file cannot be read (contents become empty)
    bool save(const char* path) const;                // writes <path>.tmp then renames; false on failure

    bool get(const std::string& section, const std::string& key, std::string& out) const;   // names compare case-insensitively
    // Sets an existing key in place (the line is rewritten as "key = value" only when the value changes), or appends the key to its
    // section, creating the section at the end of the file when needed.
    void set(const std::string& section, const std::string& key, const std::string& value);
    bool empty() const { return lines_.empty(); }

private:
    struct Line {
        std::string raw;        // original text, used when nothing changed
        int kind = 0;           // 0 other (comment/blank/garbage), 1 section header, 2 key = value
        std::string section;    // for kind 1: its name; for kind 2: the section it belongs to
        std::string key, value; // kind 2
    };
    std::vector<Line> lines_;
};
