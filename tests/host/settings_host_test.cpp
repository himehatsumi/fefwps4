// Host-side test of the boot app's ini and settings logic (ps4/boot/{json,schema,settings}.cpp, ps4/common/ini.cpp).
// Usage: settings_host_test <path to settings_schema.json>. Exit code 0 = all checks passed.
#include "ini.h"
#include "schema.h"
#include "settings.h"
#include <stdio.h>
#include <fstream>
#include <sstream>

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); g_fail++; } } while (0)
#define CHECK_EQ(a, b) do { std::string x_ = (a), y_ = (b); if (x_ != y_) { printf("FAIL line %d: %s\n  got      [%s]\n  expected [%s]\n", __LINE__, #a, x_.c_str(), y_.c_str()); g_fail++; } } while (0)

static void test_ini() {
    const char* text = "; header comment\r\n[fefw]\r\nrender_ratio = 0.67\r\nunknown_key=7\r\n\r\n# note\r\n[Other]\r\nx = 1\r\n";
    IniFile ini;
    ini.parse(text);
    std::string v;
    CHECK(ini.get("FEFW", "Render_Ratio", v) && v == "0.67");        // case-insensitive names
    CHECK(!ini.get("fefw", "missing", v));
    // untouched round trip (CRLF becomes LF)
    CHECK_EQ(ini.serialize(), "; header comment\n[fefw]\nrender_ratio = 0.67\nunknown_key=7\n\n# note\n[Other]\nx = 1\n");
    ini.set("fefw", "unknown_key", "7");                               // same value: line untouched (keeps "unknown_key=7")
    ini.set("fefw", "render_ratio", "0.5");                            // changed in place
    ini.set("fefw", "shadow_size", "1024");                            // new key goes to the end of its section
    ini.set("new", "k", "v");                                          // new section at the end
    CHECK_EQ(ini.serialize(), "; header comment\n[fefw]\nrender_ratio = 0.5\nunknown_key=7\nshadow_size = 1024\n\n# note\n[Other]\nx = 1\n\n[new]\nk = v\n");
    IniFile again;
    again.parse(ini.serialize());
    CHECK_EQ(again.serialize(), ini.serialize());
    IniFile empty;
    empty.set("a", "b", "c");
    CHECK_EQ(empty.serialize(), "[a]\nb = c\n");
}

static std::string read_file(const char* path) {
    std::ifstream f(path, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

static void test_settings(const Schema& s) {
    // Fresh install: every key takes the PS4 Slim value
    Settings st(s);
    st.load_text("", "");
    const Field* ratio = s.find("render_ratio");
    const Field* fps = s.find("fps_target");
    const Field* cache = s.find("file_cache_mb");
    const Field* vol = s.find("volume");
    CHECK(ratio && fps && cache && vol);
    CHECK_EQ(st.value(*ratio), "0.5");
    CHECK_EQ(st.value(*fps), "30");
    CHECK_EQ(st.value(*cache), "1536");
    CHECK_EQ(st.value(*s.find("app_memory_mb")), "6144");
    CHECK_EQ(st.current_preset(), "ps4_slim");
    st.write_to_ini();
    std::string v;
    CHECK(st.game().get("fefw", "output", v) && v == "1080p");
    CHECK(st.game().get("fefw", "fps60", v) && v == "0");
    CHECK(st.game().get("fefw", "file_cache_mb", v) && v == "1536");
    CHECK(st.game().get("memory", "app_memory_mb", v) && v == "6144");
    CHECK(!st.game().get("dlss", "upscaler", v));                      // PC-only and still at its default: not written
    CHECK(st.controls().get("audio", "volume", v) && v == "1.00");
    CHECK(!st.game().get("dlss", "frame_gen", v));                     // unchanged PC-only fields are not written

    // Existing files: keep unknown keys, comments, the user's spelling; read other values
    std::string game = "; mine\n[fefw]\nrender_ratio = 0.67\nshadow_size = 4096\nfps60 = 1\nfps120 = 0\nextra = keep\n[memory]\nscale_limits = auto\n";
    st.load_text(game, "[audio]\nvolume = 0.5\n");
    CHECK_EQ(st.value(*ratio), "0.67");
    CHECK_EQ(st.value(*fps), "60");
    CHECK_EQ(st.value(*vol), "50");
    CHECK_EQ(st.warning(*s.find("shadow_size")), "Too heavy for the PS4: may run out of memory");
    CHECK_EQ(st.current_preset(), "");
    st.step(*ratio, +1);                                               // 0.67 -> 0.75
    CHECK_EQ(st.value(*ratio), "0.75");
    st.step(*fps, +1);                                                 // 60 -> 120 is unavailable on PS4, so wraps to 30
    CHECK_EQ(st.value(*fps), "30");
    st.step(*vol, -1);
    CHECK_EQ(st.value(*vol), "40");
    st.write_to_ini();
    std::string out = st.game().serialize();
    CHECK(out.find("; mine\n") == 0);
    CHECK(out.find("extra = keep") != std::string::npos);
    CHECK(out.find("scale_limits = auto") != std::string::npos);
    CHECK(st.game().get("fefw", "render_ratio", v) && v == "0.75");
    CHECK(st.game().get("fefw", "fps60", v) && v == "0");
    CHECK(st.game().get("fefw", "shadow_size", v) && v == "4096");   // unchanged: untouched
    CHECK(st.controls().get("audio", "volume", v) && v == "0.40");

    // Preset apply and reset
    st.apply_preset("ultra");
    CHECK_EQ(st.value(*ratio), "1.0");
    CHECK_EQ(st.current_preset(), "ultra");
    st.apply_preset(s.default_preset);
    CHECK_EQ(st.value(*ratio), "0.5");
    CHECK_EQ(st.current_preset(), "ps4_slim");

    // Round trip through files
    const char* dir = ".";
    st.save(dir);
    Settings st2(s);
    CHECK(st2.load(dir));
    CHECK_EQ(st2.value(*s.find("shadow_size")), "1024");
    CHECK_EQ(st2.value(*fps), "30");
    CHECK_EQ(st2.current_preset(), "ps4_slim");
    CHECK(read_file("./fefw.ini").find("extra = keep") != std::string::npos);
    remove("./fefw.ini"); remove("./controls.ini");
}

static void test_schema(const Schema& s) {
    CHECK_EQ(s.default_preset, "ps4_slim");
    CHECK(s.tabs.size() == 5);
    CHECK(s.find("window_mode") && s.find("window_mode")->unavailable);
    CHECK(s.find("output") && !s.find("output")->unavailable);
}

int main(int argc, char** argv) {
    if (argc < 2) { printf("usage: %s settings_schema.json\n", argv[0]); return 2; }
    Schema schema;
    std::string err;
    if (!schema_parse(read_file(argv[1]), schema, &err)) { printf("schema parse failed: %s\n", err.c_str()); return 1; }
    test_ini();
    test_schema(schema);
    test_settings(schema);
    printf(g_fail ? "%d check(s) FAILED\n" : "all checks passed\n", g_fail);
    return g_fail ? 1 : 0;
}
