// PS4 game entry (Phase 2b). Mirrors fefw_run in upstream game-build/fefw/src/fefw_main.cpp (steps 1-5) using only the nxrt public
// API plus POSIX. No window, no GPU device: [boot] gfx = none semantics (nvn::install() gives the game its NVN entry points, logging
// stubs only; the back end is the runtime's nvn_gpu_stub). The settings app writes fefw.ini and controls.ini next to this.
#include "fefw_ps4.h"

#include <cpuid.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <pthread.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <exception>
#include <string>
#include <system_error>
#include <typeinfo>

#include <orbis/libkernel.h>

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
#include "../platform/win32/vm_api.h"

void ps4_pad_install();   // pad_source.cpp

// the lifted libraries' module tables (recomp output, out/ps4build/lift/<module>/module_<module>.cpp)
extern "C" {
uint64_t nxw_host_heap_bytes(void);                                            // host_heap.cpp
void nxw_sentinel_start(void);                                                 // sentinel.cpp
int sysctlbyname(const char* name, void* oldp, size_t* oldlenp, const void* newp, size_t newlen);   // libkernel
extern const NxModule nxmod_main, nxmod_sdk, nxmod_subsdk0, nxmod_subsdk1, nxmod_subsdk2, nxmod_rtld;
extern const uint32_t nxmod_main_abi, nxmod_sdk_abi, nxmod_subsdk0_abi, nxmod_subsdk1_abi, nxmod_subsdk2_abi, nxmod_rtld_abi;
}
namespace nxrt::nvn {
void register_all_impls();    // runtime/src/gfx/nvn/nvn_register.cpp (declared in the internal nvn_impl.h)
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

// "vm: 12 MiB physical / 4500 MiB pool / 3.5 GiB reserved" at the three points the guest's memory is interesting.
void log_vm(const char* when) {
    NxwVmStats s;
    nxw_vm_stats(&s);
    size_t flex = 0;
    ((int (*)(size_t*))&sceKernelAvailableFlexibleMemorySize)(&flex);     // the OpenOrbis prototype lacks the '*'
    NXLOG_I("vm", "%s: %llu MiB physical used / %llu MiB pool / %.2f GiB reserved (%llu blocks backed, %llu faults, %llu stacks leaked); host heap %llu MiB; flexible free %zu MiB", when,
            (unsigned long long)(s.phys_bytes_in_use >> 20), (unsigned long long)(s.pool_bytes >> 20), (double)s.reserved_bytes / (1024.0 * 1024 * 1024),
            (unsigned long long)s.blocks_backed, (unsigned long long)s.faults_served, (unsigned long long)s.leaked_stacks,
            (unsigned long long)(nxw_host_heap_bytes() >> 20), flex >> 20);
}

// [diag] thread_probe: how many more threads this process may create. The game needs about 65 at once (the PC log reaches guest-143)
// and the console refused the 27th guest thread with EAGAIN while flexible memory and mmap were fine. Idle threads are started until
// pthread_create fails (or 400), once with 64 KiB stacks of our own and once with libkernel's default stacks, then released.
struct ProbeGate {
    pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
    pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
    bool go = false;
};
void* probe_idle(void* p) {
    ProbeGate* g = static_cast<ProbeGate*>(p);
    pthread_mutex_lock(&g->mu);
    while (!g->go) pthread_cond_wait(&g->cv, &g->mu);
    pthread_mutex_unlock(&g->mu);
    return nullptr;
}
// kern.threads.* if the kernel has them (FreeBSD: max_threads_per_proc, max_threads_hits); -1 when the sysctl is missing
long sysctl_long(const char* name) {
    long v = 0;
    size_t len = sizeof v;
    if (sysctlbyname(name, &v, &len, nullptr, 0) != 0) return -1;
    if (len == sizeof(int)) return (long)*reinterpret_cast<int*>(&v);
    return v;
}
void log_thread_sysctls(const char* when) {
    NXLOG_I("diag", "%s: kern.threads.max_threads_per_proc %ld, kern.threads.max_threads_hits %ld", when,
            sysctl_long("kern.threads.max_threads_per_proc"), sysctl_long("kern.threads.max_threads_hits"));
}

// FreeBSD thr_new (455) straight to the kernel, past libkernel's pthread layer. The child touches no TLS and no libc: it calls
// thr_exit (431) with the state word, which the kernel sets to 1 when the thread is gone.
struct ThrParam {
    void (*start_func)(void*);
    void* arg;
    char* stack_base;
    size_t stack_size;
    char* tls_base;
    size_t tls_size;
    long* child_tid;
    long* parent_tid;
    int flags;
    void* rtp;
    void* spare[3];
};
__attribute__((naked)) void raw_thread_exit_now(void*) {
    __asm__ volatile("movl $431, %eax\n\tsyscall\n1:\n\thlt\n\tjmp 1b\n");     // thr_exit(arg = &state)
}
long raw_syscall2(long n, long a1, long a2, bool* failed) {
    long ret;
    unsigned char cf;
    __asm__ volatile("syscall\n\tsetc %1" : "=a"(ret), "=r"(cf) : "a"(n), "D"(a1), "S"(a2) : "rcx", "r11", "memory");
    *failed = cf != 0;
    return ret;
}
void raw_thr_new_test() {
    static long state = 0, child_tid = 0, parent_tid = 0;
    constexpr size_t kStack = 64 * 1024;
    char* stack = static_cast<char*>(aligned_alloc(16384, kStack));    // kept: freed only if the thread is known to be gone
    ThrParam p{};
    p.start_func = raw_thread_exit_now;
    p.arg = &state;
    p.stack_base = stack;
    p.stack_size = kStack;
    p.child_tid = &child_tid;
    p.parent_tid = &parent_tid;
    NXLOG_I("diag", "raw thr_new test: calling the kernel directly (a crash right after this line means direct syscalls are refused)");
    nxrt::log_flush();
    bool failed = false;
    const long r = raw_syscall2(455, (long)&p, (long)sizeof p, &failed);
    for (int i = 0; i < 100 && !failed && __atomic_load_n(&state, __ATOMIC_ACQUIRE) == 0; i++) usleep(1000);
    NXLOG_I("diag", "raw thr_new: %s (%ld), child tid %ld, thread %s", failed ? "FAILED errno" : "ok", r, child_tid,
            failed ? "-" : (__atomic_load_n(&state, __ATOMIC_ACQUIRE) ? "ran and exited" : "did not report back in 100 ms"));
    if (!failed && state) free(stack);
}

void thread_probe_pass(bool own_stacks) {
    constexpr int kMax = 400;
    constexpr size_t kStack = 64 * 1024;
    static pthread_t th[kMax];
    static void* stk[kMax];
    ProbeGate g;
    int n = 0, rc = 0;
    for (; n < kMax; n++) {
        pthread_attr_t a;
        pthread_attr_init(&a);
        stk[n] = nullptr;
        if (own_stacks) {
            stk[n] = aligned_alloc(16384, kStack);
            pthread_attr_setstack(&a, stk[n], kStack);
        } else {
            pthread_attr_setstacksize(&a, kStack);
        }
        rc = pthread_create(&th[n], &a, probe_idle, &g);
        pthread_attr_destroy(&a);
        if (rc != 0) {
            free(stk[n]);
            break;
        }
    }
    size_t flex = 0;
    ((int (*)(size_t*))&sceKernelAvailableFlexibleMemorySize)(&flex);
    NXLOG_I("diag", "thread probe (%s 64 KiB stacks): %d threads created%s%s (rc %d), flexible free %zu MiB at the peak",
            own_stacks ? "own" : "default", n, n < kMax ? ", then pthread_create failed: " : " (probe limit)",
            n < kMax ? strerror(rc) : "", rc, flex >> 20);
    if (own_stacks && n < kMax) {               // at the limit, with the probe threads still alive: who enforces it?
        log_thread_sysctls("at the limit");
        if (nxrt::config_get_bool("diag", "thread_probe_raw", true)) raw_thr_new_test();
    }
    pthread_mutex_lock(&g.mu);
    g.go = true;
    pthread_cond_broadcast(&g.cv);
    pthread_mutex_unlock(&g.mu);
    for (int i = 0; i < n; i++) {
        pthread_join(th[i], nullptr);
        free(stk[i]);
    }
}
void thread_probe() {
    if (!nxrt::config_get_bool("diag", "thread_probe", false)) return;     // answered: 35 threads at 36 KiB TLS, 400+ at 3.6 KiB
    log_thread_sysctls("before the thread probe");
    thread_probe_pass(true);
    thread_probe_pass(false);
    nxrt::log_flush();
}

// Upstream's terminate handler (crash.cpp) reports "STD::TERMINATE" without saying which exception: name it first, then chain.
std::terminate_handler g_prev_terminate = nullptr;
[[noreturn]] void on_terminate_named() {
    if (std::exception_ptr ep = std::current_exception()) {
        try {
            std::rethrow_exception(ep);
        } catch (const std::system_error& e) {
            NXLOG_E("crash", "uncaught std::system_error: code %d (%s): %s", e.code().value(), e.code().category().name(), e.what());
        } catch (const std::exception& e) {
            NXLOG_E("crash", "uncaught %s: %s", typeid(e).name(), e.what());
        } catch (...) {
            NXLOG_E("crash", "uncaught exception of a non-std type");
        }
    } else {
        NXLOG_E("crash", "std::terminate with no exception in flight (a noexcept function, or an explicit call)");
    }
    nxrt::log_flush();
    if (g_prev_terminate) g_prev_terminate();
    abort();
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

static int run_game(const FefwPs4Options& opt) {
    nxrt_register_game_fefw();          // before anything reads it (nxrt::init, the services)
    const Paths p = paths_for(opt);

    nxrt::InitOptions io;
    io.ini_path = file_exists(p.ini) ? p.ini.c_str() : nullptr;

    // PS4 defaults for what the user's ini does not set. nxrt::init reloads the ini (dropping config_set values), so the defaults go in
    // as environment variables, which config_get_* reads too: read the ini once here to see what it sets.
    if (chdir(opt.data_dir) != 0) fprintf(stderr, "fefw: chdir(%s) failed\n", opt.data_dir);
    if (io.ini_path) nxrt::config_load_file(io.ini_path);
    auto env_default = [](const char* sec, const char* key, const char* val) {
        if (!nxrt::config_has(sec, key)) setenv(nxrt::config_env_name(sec, key).c_str(), val, 0);
    };
    env_default("memory", "heap_section", "0");               // private heap: no section objects on the PS4
    env_default("memory", "heap_lazy_commit", "false");       // the VM shim backs memory lazily itself
    const std::string save_default = std::string(opt.data_dir) + "/save";
    env_default("fs", "save_dir", save_default.c_str());

    const std::string logp = std::string(opt.data_dir) + "/fefw.log";
    io.log_path = logp.c_str();
    io.app_build = "fefwps4";
    if (!nxrt::init(io)) return fail("runtime start-up failed (address-space layout)");
    g_prev_terminate = std::set_terminate(on_terminate_named);     // after init: crash.cpp installs its own there
    log_vm("after mem init");
    nxw_sentinel_start();               // hang dumps to hang.log when fefw.log stops (sentinel.cpp)
    thread_probe();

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
    if (nvn) {
        nxrt::nvn::install();            // nvnBootstrapLoader and the NVN entry points (logging stubs at first)
        // The NVN front end (builders, pools, textures, command buffers, programs) over be::gpu, which is nvn_gpu_stub (no GPU) for
        // now. Upstream does this in install_backend after the Vulkan bring-up; with the logging stubs alone every getter returns 0
        // and the game reads through the zeroed objects (first console crash past the RomFS: nvnMemoryPoolBuilder* -> read of -1).
        if (nxrt::config_get_bool("boot", "nvn_impls", true)) {
            nxrt::nvn::register_all_impls();
            NXLOG_I("boot", "NVN front end registered over the no-GPU back end");
        }
    }
    // no play::start: play mode is the PC's SDL/ImGui front end (excluded). The pad goes straight to the hid service.
    ps4_pad_install();                  // pad_source.cpp: the DualShock 4 as player 1, rumble, [ps4] auto_press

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

    log_vm("after modules loaded");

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
    log_vm("before the entry function");
    nxrt::log_flush();
    nxrt::dispatch_call(ctx, entry);

    NXLOG_I("boot", "the entry function returned (x0 = 0x%llx): ending", (unsigned long long)ctx->x[0]);
    nxrt::kernel::main_thread_release();
    nxrt::shutdown();
    return static_cast<int>(ctx->x[0] & 0xff);
}

// The game body runs on its own thread: 128 MiB of lazily backed stack (the console's main thread has far less, and flexible memory could
// not hold it). The caller waits for it.
namespace {
struct RunJob {
    const FefwPs4Options* opt;
    int rc;
};
void* run_thread(void* p) {
    nxw_thread_prepare();
    RunJob* j = static_cast<RunJob*>(p);
    j->rc = run_game(*j->opt);
    return nullptr;
}
}  // namespace

int fefw_ps4_run(const FefwPs4Options& opt) {
    nxw_thread_prepare();
    constexpr size_t kStack = 128u << 20;
    void* stk = nxw_stack_alloc(kStack);
    if (!stk) {
        fprintf(stderr, "fefw: no 128 MiB stack: running on the calling thread\n");
        return run_game(opt);
    }
    RunJob job{&opt, 1};
    pthread_attr_t at;
    pthread_attr_init(&at);
    int rc = pthread_attr_setstack(&at, stk, kStack);
    pthread_t th;
    if (rc == 0) rc = pthread_create(&th, &at, run_thread, &job);
    pthread_attr_destroy(&at);
    if (rc != 0) {
        fprintf(stderr, "fefw: game thread start failed (%d): running on the calling thread\n", rc);
        nxw_stack_free(stk);
        return run_game(opt);
    }
    pthread_join(th, nullptr);
    nxw_stack_free(stk);
    return job.rc;
}
