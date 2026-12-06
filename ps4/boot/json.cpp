#include "json.h"
#include <stdlib.h>
#include <string.h>

const Json* Json::get(const char* key) const {
    if (type != Obj) return nullptr;
    for (const auto& kv : o) if (kv.first == key) return &kv.second;
    return nullptr;
}

std::string Json::str(const char* key, const char* def) const {
    const Json* j = get(key);
    return j && j->type == Str ? j->s : std::string(def);
}

bool Json::flag(const char* key) const {
    const Json* j = get(key);
    return j && j->type == Bool && j->b;
}

namespace {
struct Parser {
    const std::string& t;
    size_t i = 0;
    std::string err;
    explicit Parser(const std::string& text) : t(text) {}

    bool fail(const char* m) { if (err.empty()) err = std::string(m) + " at offset " + std::to_string(i); return false; }
    void ws() { while (i < t.size() && (t[i] == ' ' || t[i] == '\n' || t[i] == '\r' || t[i] == '\t')) i++; }
    bool lit(const char* w) { size_t n = strlen(w); if (t.compare(i, n, w) == 0) { i += n; return true; } return false; }

    bool str(std::string& out) {
        if (i >= t.size() || t[i] != '"') return fail("expected string");
        i++;
        while (i < t.size() && t[i] != '"') {
            char c = t[i++];
            if (c != '\\') { out += c; continue; }
            if (i >= t.size()) return fail("bad escape");
            c = t[i++];
            switch (c) {
                case 'n': out += '\n'; break;
                case 't': out += '\t'; break;
                case 'r': out += '\r'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'u': {
                    if (i + 4 > t.size()) return fail("bad \\u escape");
                    unsigned v = (unsigned)strtoul(t.substr(i, 4).c_str(), nullptr, 16);
                    i += 4;
                    out += v < 0x80 ? (char)v : '?';
                    break;
                }
                default: out += c;
            }
        }
        if (i >= t.size()) return fail("unterminated string");
        i++;
        return true;
    }

    bool value(Json& j, int depth) {
        if (depth > 64) return fail("too deep");
        ws();
        if (i >= t.size()) return fail("unexpected end");
        char c = t[i];
        if (c == '{') {
            j.type = Json::Obj; i++; ws();
            if (i < t.size() && t[i] == '}') { i++; return true; }
            for (;;) {
                ws();
                std::string k;
                if (!str(k)) return false;
                ws();
                if (i >= t.size() || t[i++] != ':') return fail("expected ':'");
                Json v;
                if (!value(v, depth + 1)) return false;
                j.o.emplace_back(std::move(k), std::move(v));
                ws();
                if (i < t.size() && t[i] == ',') { i++; continue; }
                if (i < t.size() && t[i] == '}') { i++; return true; }
                return fail("expected ',' or '}'");
            }
        }
        if (c == '[') {
            j.type = Json::Arr; i++; ws();
            if (i < t.size() && t[i] == ']') { i++; return true; }
            for (;;) {
                Json v;
                if (!value(v, depth + 1)) return false;
                j.a.push_back(std::move(v));
                ws();
                if (i < t.size() && t[i] == ',') { i++; continue; }
                if (i < t.size() && t[i] == ']') { i++; return true; }
                return fail("expected ',' or ']'");
            }
        }
        if (c == '"') { j.type = Json::Str; return str(j.s); }
        if (lit("true")) { j.type = Json::Bool; j.b = true; return true; }
        if (lit("false")) { j.type = Json::Bool; j.b = false; return true; }
        if (lit("null")) { j.type = Json::Null; return true; }
        char* end = nullptr;
        double d = strtod(t.c_str() + i, &end);
        if (end == t.c_str() + i) return fail("unexpected character");
        i = (size_t)(end - t.c_str());
        j.type = Json::Num; j.n = d;
        return true;
    }
};
}  // namespace

bool json_parse(const std::string& text, Json& out, std::string* err) {
    Parser p(text);
    out = Json();
    bool ok = p.value(out, 0);
    if (ok) { p.ws(); if (p.i != text.size()) { ok = false; p.fail("trailing data"); } }
    if (!ok && err) *err = p.err;
    return ok;
}
