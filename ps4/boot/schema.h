// The settings schema (settings_schema.json) as C++ structs.
#pragma once
#include <string>
#include <utility>
#include <vector>

struct Choice {
    std::string value, label, warn, reason;
    bool unavailable = false;
};

struct Field {
    std::string id, label, hint, type, file, section, key, default_value, reason;
    std::vector<std::string> keys;                        // rate fields: [fps60 key, fps120 key]
    std::vector<Choice> choices;
    std::vector<std::pair<std::string, std::string>> aliases;   // stored spelling -> choice value
    bool unavailable = false;                             // PC-only
    int max_percent = 100, step_percent = 10;             // range fields
};

struct Group { std::string id, title; std::vector<Field> fields; };
struct Tab { std::string id, title; std::vector<Group> groups; };
struct Preset { std::string id, label; std::vector<std::pair<std::string, std::string>> values; };

struct Schema {
    std::vector<Tab> tabs;
    std::vector<Preset> presets;
    std::string default_preset;
    const Field* find(const std::string& id) const;
    const Preset* preset(const std::string& id) const;
};

bool schema_parse(const std::string& json_text, Schema& out, std::string* err);
const char* schema_embedded_text();                       // settings_schema.inc, compiled in
