#include "schema.h"
#include "json.h"


static bool parse_field(const Json& j, Field& f, std::string* err) {
    if (j.type != Json::Obj || j.str("id").empty()) { if (err) *err = "field without id"; return false; }
    f.id = j.str("id"); f.label = j.str("label"); f.hint = j.str("hint"); f.type = j.str("type");
    f.file = j.str("file"); f.section = j.str("section"); f.key = j.str("key"); f.default_value = j.str("default");
    f.reason = j.str("reason");
    f.unavailable = j.str("ps4") == "unavailable";
    if (const Json* k = j.get("keys")) for (const Json& e : k->a) f.keys.push_back(e.s);
    if (const Json* c = j.get("choices")) {
        for (const Json& e : c->a) {
            Choice ch;
            ch.value = e.str("value"); ch.label = e.str("label"); ch.warn = e.str("warn"); ch.reason = e.str("reason");
            ch.unavailable = e.str("ps4") == "unavailable";
            f.choices.push_back(ch);
        }
    }
    if (const Json* a = j.get("aliases")) for (const auto& kv : a->o) f.aliases.emplace_back(kv.first, kv.second.s);
    if (const Json* m = j.get("max_percent")) f.max_percent = (int)m->n;
    if (const Json* m = j.get("step_percent")) f.step_percent = (int)m->n;
    return true;
}

bool schema_parse(const std::string& text, Schema& out, std::string* err) {
    Json root;
    if (!json_parse(text, root, err)) return false;
    out = Schema();
    out.default_preset = root.str("default_preset");
    const Json* tabs = root.get("tabs");
    if (!tabs) { if (err) *err = "no tabs"; return false; }
    for (const Json& jt : tabs->a) {
        Tab t; t.id = jt.str("id"); t.title = jt.str("title");
        if (const Json* gs = jt.get("groups")) for (const Json& jg : gs->a) {
            Group g; g.id = jg.str("id"); g.title = jg.str("title");
            if (const Json* fs = jg.get("fields")) for (const Json& jf : fs->a) {
                Field f;
                if (!parse_field(jf, f, err)) return false;
                g.fields.push_back(f);
            }
            t.groups.push_back(g);
        }
        out.tabs.push_back(t);
    }
    if (const Json* ps = root.get("presets")) for (const Json& jp : ps->a) {
        Preset p; p.id = jp.str("id"); p.label = jp.str("label");
        if (const Json* v = jp.get("values")) for (const auto& kv : v->o) p.values.emplace_back(kv.first, kv.second.s);
        out.presets.push_back(p);
    }
    return true;
}

const Field* Schema::find(const std::string& id) const {
    for (const Tab& t : tabs) for (const Group& g : t.groups) for (const Field& f : g.fields) if (f.id == id) return &f;
    return nullptr;
}

const Preset* Schema::preset(const std::string& id) const {
    for (const Preset& p : presets) if (p.id == id) return &p;
    return nullptr;
}

const char* schema_embedded_text() {
    static const char text[] =
#include "settings_schema.inc"
    ;
    return text;
}
