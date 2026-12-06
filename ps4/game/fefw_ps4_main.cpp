// PS4 game entry (Phase 2b). Mirrors fefw_run in upstream game-build/fefw/src/fefw_main.cpp (steps 1-5) using only the nxrt public
// API plus POSIX. No window, no GPU device: [boot] gfx = none semantics (nvn::install() gives the game its NVN entry points, logging
// stubs only; the back end is the runtime's nvn_gpu_stub). The settings app writes fefw.ini and controls.ini next to this.
#include "fefw_ps4.h"

#include <cpuid.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <string>

#include "nxrt/config.h"
#include "nxrt/cpu_info.h"
#include "nxrt/dispatch.h"
#include "nxrt/game.h"
#include "nxrt/kernel.h"
#include "nxrt/log.h"
#include "nxrt/memory.h"
#include "nxrt/module.h"
#include "nxrt/nvn.h"
#include "nxrt/nxmodule.h"
#include "nxrt/runtime.h"
#include "fefw/fefw_game.h"

// the lifted libraries' module tables (recomp output, out/ps4build/lift/<module>/module_<module>.cpp)
extern "C" {
extern const NxModule nxmod_main, nxmod_sdk, nxmod_subsdk0, nxmod_subsdk1, nxmod_subsdk2, nxmod_rtld;
extern const uint32_t nxmod_main_abi, nxmod_sdk_abi, nxmod_subsdk0_abi, nxmod_subsdk1_abi, nxmod_subsdk2_abi, nxmod_rtld_abi;
}

namespace {

struct GameModule {
    const char* file;
    const NxModule* nx;
    const uint32_t* abi;
};

// Load order = the console loader's: rtld (the entry), main, subsdk0..2, sdk.
const GameModule kModules[6] = {{"rtld", &nxmod_rtld, &nxmod_rtld_abi}, {"main", &nxmod_main, &nxmod_main_abi},
                                {"subsdk0", &nxmod_subsdk0, &nxmod_subsdk0_abi}, {"subsdk1", &nxmod_subsdk1, &nxmod_subsdk1_abi},
                                {"subsdk2", &nxmod_subsdk2, &nxmod_subsdk2_abi}, {"sdk", &nxmod_sdk, &nxmod_sdk_abi}};

bool file_exists(const std::string& p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}
bool dir_exists(const std::string& p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

// NSO header flags (0x0C): bit 7 = ZBIC (Switch 2's patched zstd). 0xFFFFFFFF when unreadable.
uint32_t nso_flags(const std::string& path) {
    uint32_t flags = 0xFFFFFFFFu;
    if (FILE* f = fopen(path.c_str(), "rb")) {
        uint8_t h[16] = {};
        if (fread(h, 1, sizeof h, f) == sizeof h && !memcmp(h, "NSO0", 4)) memcpy(&flags, h + 12, 4);
        fclose(f);
    }
    return flags;
}

// The compat build of the lifted code needs SSE4.2, POPCNT, CMPXCHG16B and (the Jaguar variant) AVX with the OS saving YMM; no FMA.
// Returns "" when fine, else the names of what is missing.
std::string cpu_missing() {
    std::string s;
    unsigned a = 0, b = 0, c = 0, d = 0;
    if (!__get_cpuid(1, &a, &b, &c, &d)) return "cpuid";
    auto need = [&](bool ok, const char* n) { if (!ok) s += s.empty() ? n : std::string(", ") + n; };
    need((c >> 20) & 1, "SSE4.2");
    need((c >> 23) & 1, "POPCNT");
    need((c >> 13) & 1, "CMPXCHG16B");
    bool ymm = false;
    if ((c >> 27) & 1) {
        unsigned lo = 0, hi = 0;
        __asm__ volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
        ymm = (lo & 6) == 6;
    }
    need(((c >> 28) & 1) && ymm, "AVX");
    return s;
}

struct Paths {
    std::string ini, exefs, main_nso, romfs;
};

Paths paths_for(const FefwPs4Options& opt) {
    Paths p;
    const std::string d = opt.data_dir;
    p.ini = d + "/fefw.ini";
    p.exefs = d + "/exefs";
    p.main_nso = p.exefs + "/main";    // build_ps4.py lift unpacks main uncompressed
    p.romfs = d + "/romfs";                                      // a loose RomFS folder, or else
    if (!dir_exists(p.romfs) && file_exists(d + "/fefw.nup")) p.romfs = d + "/fefw.nup";   // one package (host/scripts/pack_nup.py)
    return p;
}

int fail(const char* fmt, const char* a = "", const char* b = "") {
    NXLOG_E("boot", fmt, a, b);
    nxrt::log_flush();
    fprintf(stderr, "fefw: ");
    fprintf(stderr, fmt, a, b);
    fprintf(stderr, "\n");
    return 1;
}

}  // namespace

bool fefw_ps4_preflight(const FefwPs4Options& opt, char* why, int n) {
    const Paths p = paths_for(opt);
    auto no = [&](const char* fmt, const std::string& x) { snprintf(why, n, fmt, x.c_str()); return false; };
    if (const std::string m = cpu_missing(); !m.empty()) return no("CPU lacks: %s", m);
    if (!dir_exists(p.exefs)) return no("exefs folder missing: %s", p.exefs);
    if (!dir_exists(p.romfs) && !file_exists(p.romfs)) return no("romfs missing: %s", p.romfs);
    for (const GameModule& g : kModules) {
        const std::string path = !strcmp(g.file, "main") ? p.main_nso : p.exefs + "/" + g.file;
        if (!file_exists(path)) return no("module file missing: %s", path);
        const uint32_t fl = nso_flags(path);
        if (fl != 0xFFFFFFFFu && (fl & 0x80u)) return no("ZBIC-compressed (needs unpacked): %s", path);
    }
    return true;
}

int fefw_ps4_run(const FefwPs4Options& opt) {
    nxrt_register_game_fefw();          // before anything reads it (nxrt::init, the services)
    const Paths p = paths_for(opt);

    nxrt::InitOptions io;
    io.ini_path = file_exists(p.ini) ? p.ini.c_str() : nullptr;
    const std::string logp = std::string(opt.data_dir) + "/fefw.log";
    io.log_path = logp.c_str();
    io.app_build = "fefwps4";
    if (!nxrt::init(io)) return fail("runtime start-up failed (address-space layout)");

    // [fs] overrides in the ini win; else the PS4 locations
    auto fs_path = [&](const char* key, const std::string& def) {
        if (!nxrt::config_has("fs", key)) nxrt::config_set("fs", key, def.c_str());
        return nxrt::config_get_str("fs", key, def.c_str());
    };
    const std::string exefs = fs_path("exefs", p.exefs);
    const std::string main_nso = fs_path("main", p.main_nso);
    const std::string romfs = fs_path("romfs", p.romfs);
    nxrt::config_set("process", "program_id", "0x04007EF01F8AE000");
    if (!nxrt::config_has("fs", "romfs_files")) nxrt::config_set("fs", "romfs_files", "252686");
    nxrt::config_set("boot", "gfx", "none");     // no device, renderer or window on the PS4 (yet)

    if (const std::string m = cpu_missing(); !m.empty()) NXLOG_W("boot", "CPU is missing: %s (the lifted code may fault)", m.c_str());
    nxrt::cpu::set_game_build("ps4 compat (SSE4.2+POPCNT+AVX, no FMA)");
    NXLOG_I("boot", "CPU: %s", nxrt::cpu::summary_line().c_str());
    NXLOG_I("boot", "%s (update %s): exefs '%s', main '%s', romfs '%s'", nxrt::game::info().title, nxrt::game::info().version,
            exefs.c_str(), main_nso.c_str(), romfs.c_str());
    if (!dir_exists(romfs) && !file_exists(romfs)) return fail("RomFS folder '%s' cannot be read", romfs.c_str());

    const bool nvn = nxrt::config_get_bool("boot", "nvn", true);
    if (nvn) nxrt::nvn::install();       // nvnBootstrapLoader and the NVN entry points (logging stubs, no back end)
    // no play::start: play mode is the PC's SDL/ImGui front end (excluded). The PS4 input source (scePad) comes in Phase 3.

    // 1. map, 2. register
    for (const GameModule& g : kModules) {
        const bool is_main = !strcmp(g.file, "main");
        const std::string path = is_main && !main_nso.empty() ? main_nso : exefs + "/" + g.file;
        if (!file_exists(path)) return fail("module file %s not found (set [fs] exefs, and [fs] main for the uncompressed main)", path.c_str());
        const uint32_t flags = nso_flags(path);
        if (flags != 0xFFFFFFFFu && (flags & 0x80u)) return fail("%s is ZBIC-compressed: set [fs] main to the uncompressed NSO", path.c_str());
        nxrt::LoadOptions lo;
        lo.name = g.file;
        lo.base = g.nx->base;
        std::string err;
        nxrt::Module* m = nxrt::module_load_nso_file(path.c_str(), lo, &err);
        if (!m) return fail("cannot load %s", path.c_str(), err.c_str());
        if (m->base() != g.nx->base) return fail("module %s is mapped at a base different from the one it was lifted for", g.file);
        const nxrt::RegResult r = nxrt::nxmodule_register(m, g.nx, *g.abi);
        if (!r.ok()) return fail("lifted module %s refused: %s", g.file, r.message.c_str());
        NXLOG_I("boot", "module %s at 0x%llx (%s)", g.file, (unsigned long long)m->base(), path.c_str());
    }

    if (nvn) {
        nxrt::module_override_symbol("nvnBootstrapLoader");
        if (const uint64_t def = nxrt::nxmodule_find_export("nvnBootstrapLoader"))
            if (nxrt::HleFn fn = nxrt::hle_lookup("nvnBootstrapLoader")) nxrt::fn_register(def, fn);
    }

    // 3. link: the game's own rtld relocates ([boot] link = rtld, default); the host only protects
    if (nxrt::config_get_str("boot", "link", "rtld") == "host") {
        if (!nxrt::module_link_all()) return fail("linking the modules failed (see the log)");
    } else {
        nxrt::module_protect_all();
    }

    // 4. the main thread: main.npdm says 1 MiB of stack
    const uint64_t stack = static_cast<uint64_t>(nxrt::config_get_int("boot", "main_stack_kb", 1024)) << 10;
    const uint32_t h = nxrt::kernel::main_thread_adopt(stack, "main");
    if (!h) return fail("cannot create the main thread");
    ::Ctx* ctx = nxrt::kernel::current_ctx();
    const uint64_t entry = kModules[0].nx->base;
    if (!nxrt::fn_lookup(entry)) return fail("the lifted rtld has no function at its entry");

    // 5. the first instruction: rtld offset 0, x0 = 0, x1 = the main thread's handle
    ctx->x[0] = 0;
    ctx->x[1] = h;
    ctx->x[30] = 0;
    NXLOG_I("boot", "entering rtld at 0x%llx (x1 = main thread handle 0x%x)", (unsigned long long)entry, h);
    nxrt::log_flush();
    nxrt::dispatch_call(ctx, entry);

    NXLOG_I("boot", "the entry function returned (x0 = 0x%llx): ending", (unsigned long long)ctx->x[0]);
    nxrt::kernel::main_thread_release();
    nxrt::shutdown();
    return static_cast<int>(ctx->x[0] & 0xff);
}
