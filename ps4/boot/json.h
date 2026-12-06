// Small JSON reader (enough for settings_schema.json). Portable C++17.
#pragma once
#include <string>
#include <utility>
#include <vector>

struct Json {
    enum Type { Null, Bool, Num, Str, Arr, Obj } type = Null;
    bool b = false;
    double n = 0;
    std::string s;
    std::vector<Json> a;
    std::vector<std::pair<std::string, Json>> o;

    const Json* get(const char* key) const;                          // nullptr if not an object or no such key
    std::string str(const char* key, const char* def = "") const;    // string member or def
    bool flag(const char* key) const;                                // true member (false when absent)
};

bool json_parse(const std::string& text, Json& out, std::string* err);
