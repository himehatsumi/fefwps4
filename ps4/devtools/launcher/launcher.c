/*
 * fefwps4 dev launcher: a freestanding GoldHEN BinLoader payload (flat binary, entry at offset 0).
 *
 * Reads /data/fefwps4/launcher.cfg, optionally (re)installs /data/pkg/fefwps4.pkg and waits for the install to finish,
 * then launches the app. Every step is logged with return codes to /data/fefwps4/launcher.log.
 *
 * Config (text, one key=value per line, all optional):
 *   install=1                    install the pkg first (default 0: launch only)
 *   kill=1                       kill the app if it is running before installing/launching (default 1)
 *   pkg=/data/pkg/fefwps4.pkg    pkg to install
 *
 * Design rules (a flat binary has no loader fixups and no .bss):
 *   - no writable globals: all state lives in `struct ctx` on the stack; no static initialisers that hold addresses;
 *   - no libc: library functions are resolved at run time through the two syscalls the payload SDKs use;
 *   - the entry function is placed first by linker.ld, so the loader jumps straight into it.
 *
 * Sources of every API and struct used (all real, working PS4 code):
 *   - syscalls 594 (sys_dynlib_load_prx) and 591 (sys_dynlib_dlsym), error reported in the carry flag:
 *       Scene-Collective/ps4-payload-sdk  libPS4/source/module.c (loadModule, getFunctionAddressByName),
 *       libPS4/source/syscall.s (mov r10,rcx; syscall; jb error), libPS4/source/kernel.c (initKernel: libkernel.sprx,
 *       libkernel_web.sprx, libkernel_sys.sprx), libPS4/crt0.s (_start: jmp _main, i.e. entry at offset 0).
 *   - raw-binary payloads work with the GoldHEN BinLoader: bdsmop-tech/ps4-downloader vendor/dpi_payload.bin
 *       (the DirectPackageInstaller payload) starts with a jmp at offset 0 and resolves libSceBgft/libSceAppInstUtil/
 *       libSceUserService/libSceSysUtil through sceKernelLoadStartModule + dlsym exactly like this file.
 *   - installing a local pkg through the private BGFT service (libSceBgft.sprx):
 *       cy33hc/ps4-ezremote-client  source/payload_modules.cpp (GoldHEN payload: symbol names sceBgftServiceIntInit,
 *       sceBgftServiceDownloadStartTask, sceBgftServiceDownloadGetProgress, sceBgftServiceIntDownloadRegisterTaskByStorageEx,
 *       module paths /system/common/lib/ *.sprx) and source/installer.cpp (InstallLocalPkg: /data -> /user/data,
 *       entitlementType 5, option FORCE_UPDATE, playgoScenarioId "0", slot 0, retry after sceAppInstUtilAppUnInstall when
 *       register returns 0x80990088 or 0x80990015, then StartTask and poll GetProgress).
 *       LightningMods/PS4-Store  Store/src/platform_ps4.c (struct layouts bgft_download_param / _ex / task_progress with
 *       64-bit length fields, 1 MiB BGFT heap, same retry logic).
 *       flatz/ps4_stub_lib_maker_v2 include/bgft.h (via OpenOrbis include/orbis/_types/bgft.h): SceBgftDownloadParam layout.
 *   - launching: sceLncUtilLaunchApp(titleId, argv, LncAppParam*) with LncAppParam {u32 size; i32 userId; u32 appOpt;
 *       u64 crashReport; u32 checkFlag}: etaHEN/etaHEN Source Code/util/include/common_utils.h and daemon/source/commands.cpp
 *       (param{sizeof(LncAppParam), foregroundUser, 0, 0, Flag_None}, argv NULL); OpenOrbis include/orbis/SystemService.h.
 *       Foreground user: sceUserServiceGetForegroundUser (same files). Error codes 0x8094000c ALREADY_RUNNING and
 *       0x80940031 APP_NOT_FOUND from etaHEN common_utils.h.
 *   - kill: sceSystemServiceGetAppId / sceLncUtilKillApp, declared in etaHEN common_utils.h and daemon/source/commands.cpp.
 *       Their presence on PS4 libSceSystemService is NOT verified; the payload treats them as optional.
 */

typedef unsigned char u8;
typedef unsigned int u32;
typedef int i32;
typedef unsigned long u64;
typedef long i64;

#define NULL ((void *)0)

/* ---- the app we manage --------------------------------------------------------------------------------------------- */
#define TITLE_ID "FWPS00001"
#define CONTENT_ID "IV0000-FWPS00001_00-FEFWPS4GAME00000"
#define DEFAULT_PKG "/data/pkg/fefwps4.pkg"
#define LOG_DIR "/data/fefwps4"
#define LOG_PATH "/data/fefwps4/launcher.log"
#define CFG_PATH "/data/fefwps4/launcher.cfg"

#define BGFT_HEAP_SIZE (1024 * 1024)
#define BGFT_ERR_ALREADY_INSTALLED_A 0x80990088u /* ps4-ezremote-client installer.cpp, PS4-Store platform_ps4.c */
#define BGFT_ERR_ALREADY_INSTALLED_B 0x80990015u
#define LNC_ERR_ALREADY_RUNNING 0x8094000cu /* etaHEN common_utils.h */
#define LNC_ERR_APP_NOT_FOUND 0x80940031u
#define BGFT_OPT_FORCE_UPDATE 0x8 /* OpenOrbis _types/bgft.h ORBIS_BGFT_TASK_OPT_FORCE_UPDATE */

/* FreeBSD open flags */
#define O_WRONLY 0x1
#define O_APPEND 0x8
#define O_CREAT 0x200
#define O_TRUNC 0x400

/* ---- private structs (see header comment for sources) -------------------------------------------------------------- */
struct bgft_init_params {
    void *heap;
    u64 heap_size;
};
struct bgft_download_param {
    i32 user_id;
    i32 entitlement_type;
    const char *id; /* content id, max 0x30 */
    const char *content_url;
    const char *content_ex_url;
    const char *content_name;
    const char *icon_path;
    const char *sku_id;
    i32 option;
    const char *playgo_scenario_id;
    const char *release_date;
    const char *package_type;
    const char *package_sub_type;
    u64 package_size;
};
struct bgft_download_param_ex {
    struct bgft_download_param param;
    u32 slot;
};
/* PS4-Store layout (64-bit sizes). OpenOrbis' header says u32 here; the raw words are logged so a mismatch is visible. */
struct bgft_task_progress {
    u32 bits;
    i32 error_result;
    u64 length;
    u64 transferred;
    u64 length_total;
    u64 transferred_total;
    u32 num_index;
    u32 num_total;
    u32 rest_sec;
    u32 rest_sec_total;
    i32 preparing_percent;
    i32 local_copy_percent;
    u8 spare[0x80]; /* slack in case the real struct is larger */
};
struct lnc_app_param {
    u32 size;
    i32 user_id;
    u32 app_opt;
    u64 crash_report;
    u32 check_flag;
};

/* ---- run-time state: lives on the stack, never in globals ----------------------------------------------------------- */
struct ctx {
    /* libkernel */
    i32 (*k_open)(const char *, i32, i32);
    i64 (*k_write)(i32, const void *, u64);
    i64 (*k_read)(i32, void *, u64);
    i32 (*k_close)(i32);
    i32 (*k_mkdir)(const char *, i32);
    i32 (*k_usleep)(u32);
    i32 (*k_load_start)(const char *, u64, const void *, u32, void *, i32 *);
    /* libSceAppInstUtil */
    i32 (*ai_init)(void);
    i32 (*ai_uninstall)(const char *);
    i32 (*ai_exists)(const char *, i32 *);
    /* libSceBgft */
    i32 (*bg_init)(struct bgft_init_params *);
    i32 (*bg_register)(struct bgft_download_param_ex *, i32 *);
    i32 (*bg_start)(i32);
    i32 (*bg_progress)(i32, struct bgft_task_progress *);
    /* libSceUserService */
    i32 (*us_init)(void *);
    i32 (*us_fg_user)(i32 *);
    i32 (*us_init_user)(i32 *);
    /* libSceSystemService */
    i32 (*ss_launch)(const char *, const char **, struct lnc_app_param *);
    i32 (*ss_get_app_id)(const char *);
    i32 (*ss_kill)(u32);

    i32 want_install;
    i32 want_kill;
    char pkg[256];
    char url[300];
    char cfg[512];
    char line[320];
    struct bgft_init_params bgft_params;
    struct bgft_download_param_ex dp;
    struct bgft_task_progress pr;
    struct lnc_app_param lp;
};

/* ---- tiny libc (clang may emit calls to these even with -ffreestanding) ---------------------------------------------- */
void *memset(void *d, int c, u64 n) {
    u8 *p = d;
    while (n--) *p++ = (u8)c;
    return d;
}
void *memcpy(void *d, const void *s, u64 n) {
    u8 *a = d;
    const u8 *b = s;
    while (n--) *a++ = *b++;
    return d;
}
static u64 slen(const char *s) {
    u64 n = 0;
    while (s[n]) n++;
    return n;
}
static void scopy(char *dst, u64 cap, const char *src) {
    u64 i = 0;
    while (src[i] && i + 1 < cap) { dst[i] = src[i]; i++; }
    dst[i] = 0;
}
static void scat(char *dst, u64 cap, const char *src) {
    u64 n = slen(dst);
    if (n + 1 < cap) scopy(dst + n, cap - n, src);
}
static void shex(char *dst, u64 cap, u64 v) { /* appends 0x%x */
    static const char digits[] = "0123456789abcdef";
    char tmp[20];
    int n = 0;
    do { tmp[n++] = digits[v & 15]; v >>= 4; } while (v && n < 16);
    scat(dst, cap, "0x");
    u64 base = slen(dst);
    for (int i = 0; i < n && base + i + 1 < cap; i++) dst[base + i] = tmp[n - 1 - i];
    if (base + n < cap) dst[base + n] = 0;
}
static int starts_with(const char *s, const char *p) {
    while (*p) if (*s++ != *p++) return 0;
    return 1;
}

/* ---- syscalls (ps4-payload-sdk syscall.s: result in rax, carry flag set on error) ----------------------------------- */
static i64 sys4(i64 n, i64 a, i64 b, i64 c, i64 d) {
    i64 ret;
    u8 err;
    register i64 r10 __asm__("r10") = d;
    __asm__ volatile("syscall\n\tsetc %1" : "=a"(ret), "=q"(err) : "0"(n), "D"(a), "S"(b), "d"(c), "r"(r10) : "rcx", "r11", "memory");
    return err ? -ret : ret;
}
static i64 sys6(i64 n, i64 a, i64 b, i64 c, i64 d, i64 e, i64 f) {
    i64 ret;
    u8 err;
    register i64 r10 __asm__("r10") = d;
    register i64 r8 __asm__("r8") = e;
    register i64 r9 __asm__("r9") = f;
    __asm__ volatile("syscall\n\tsetc %1" : "=a"(ret), "=q"(err) : "0"(n), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9) : "rcx", "r11", "memory");
    return err ? -ret : ret;
}
/* module.c: loadModule(name, &id) = syscall(594, name, 0, &id, 0); getFunctionAddressByName(id, name, &dest) = syscall(591, ...) */
static i64 load_prx(const char *path, i32 *handle) { return sys4(594, (i64)path, 0, (i64)handle, 0); }
static i64 dlsym_sys(i32 handle, const char *name, void *dest) { return sys4(591, handle, (i64)name, (i64)dest, 0); }

/* ---- logging -------------------------------------------------------------------------------------------------------- */
static void log_raw(struct ctx *c, const char *s, int truncate) {
    if (!c->k_open) return;
    i32 fd = c->k_open(LOG_PATH, O_WRONLY | O_CREAT | (truncate ? O_TRUNC : O_APPEND), 0777);
    if (fd < 0) return;
    c->k_write(fd, s, slen(s));
    c->k_close(fd);
}
static void logl(struct ctx *c, const char *s) { /* one line */
    scopy(c->line, sizeof c->line, s);
    scat(c->line, sizeof c->line, "\n");
    log_raw(c, c->line, 0);
}
static void logv(struct ctx *c, const char *s, u64 v) { /* "text 0x..." */
    scopy(c->line, sizeof c->line, s);
    scat(c->line, sizeof c->line, " ");
    shex(c->line, sizeof c->line, v);
    scat(c->line, sizeof c->line, "\n");
    log_raw(c, c->line, 0);
}
static void logs(struct ctx *c, const char *s, const char *t) { /* "text value" */
    scopy(c->line, sizeof c->line, s);
    scat(c->line, sizeof c->line, " ");
    scat(c->line, sizeof c->line, t);
    scat(c->line, sizeof c->line, "\n");
    log_raw(c, c->line, 0);
}

/* ---- module loading ------------------------------------------------------------------------------------------------- */
static i32 resolve(struct ctx *c, i32 mod, const char *name, void *dest) {
    i64 r = dlsym_sys(mod, name, dest);
    if (r != 0) logs(c, "  dlsym failed:", name), logv(c, "    rc", (u64)r);
    return (i32)r;
}
static void sleep_ms(struct ctx *c, u32 ms) {
    if (c->k_usleep) c->k_usleep(ms * 1000);
}
/* Load a system module through libkernel's sceKernelLoadStartModule (runs its init), trying two directories. */
static i32 load_sys_module(struct ctx *c, const char *file) {
    char path[96];
    for (int i = 0; i < 2; i++) { /* no pointer tables: they would need load-time relocations */
        scopy(path, sizeof path, i == 0 ? "/system/common/lib/" : "/system/priv/lib/");
        scat(path, sizeof path, file);
        i32 h = c->k_load_start(path, 0, NULL, 0, NULL, NULL);
        if (h > 0) { logs(c, "module loaded:", path); logv(c, "  handle", (u64)h); return h; }
        logs(c, "module load failed:", path);
        logv(c, "  rc", (u64)(u32)h);
    }
    return -1;
}

static i32 bootstrap_libkernel(i32 *kernel) {
    i32 h = 0;
    for (int i = 0; i < 3; i++) {
        i64 r = load_prx(i == 0 ? "libkernel.sprx" : i == 1 ? "libkernel_web.sprx" : "libkernel_sys.sprx", &h);
        if (r == 0 && h > 0) { *kernel = h; return 0; }
    }
    return -1;
}

/* ---- config --------------------------------------------------------------------------------------------------------- */
/* Find "key=" at line start; copy the value (to end of line) into out. Returns 1 if found. */
static int cfg_get(const char *cfg, const char *key, char *out, u64 cap) {
    u64 klen = slen(key);
    for (const char *p = cfg; *p;) {
        if (starts_with(p, key) && p[klen] == '=') {
            p += klen + 1;
            u64 i = 0;
            while (*p && *p != '\n' && *p != '\r' && i + 1 < cap) out[i++] = *p++;
            out[i] = 0;
            return 1;
        }
        while (*p && *p != '\n') p++;
        if (*p == '\n') p++;
    }
    return 0;
}
static void read_config(struct ctx *c) {
    char val[260];
    c->want_install = 0;
    c->want_kill = 1;
    scopy(c->pkg, sizeof c->pkg, DEFAULT_PKG);
    i32 fd = c->k_open(CFG_PATH, 0 /* O_RDONLY */, 0);
    if (fd < 0) { logv(c, "no launcher.cfg (open rc), using defaults: launch only; rc", (u64)(u32)fd); return; }
    i64 n = c->k_read(fd, c->cfg, sizeof c->cfg - 1);
    c->k_close(fd);
    if (n < 0) { logv(c, "launcher.cfg read failed", (u64)n); return; }
    c->cfg[n] = 0;
    if (cfg_get(c->cfg, "install", val, sizeof val)) c->want_install = val[0] == '1';
    if (cfg_get(c->cfg, "kill", val, sizeof val)) c->want_kill = val[0] != '0';
    if (cfg_get(c->cfg, "pkg", val, sizeof val) && val[0]) scopy(c->pkg, sizeof c->pkg, val);
}

/* ---- app control ---------------------------------------------------------------------------------------------------- */
static void kill_app(struct ctx *c) {
    if (!c->ss_get_app_id || !c->ss_kill) { logl(c, "kill: GetAppId/KillApp not available, skipped"); return; }
    i32 id = c->ss_get_app_id(TITLE_ID);
    logv(c, "sceSystemServiceGetAppId", (u64)(u32)id);
    if (id <= 0) { logl(c, "kill: app not running"); return; }
    i32 rc = c->ss_kill((u32)id);
    logv(c, "sceLncUtilKillApp rc", (u64)(u32)rc);
    sleep_ms(c, 3000);
}

static i32 do_install(struct ctx *c) {
    i32 rc;
    i32 mod_ai = load_sys_module(c, "libSceAppInstUtil.sprx");
    i32 mod_bg = load_sys_module(c, "libSceBgft.sprx");
    if (mod_ai < 0 || mod_bg < 0) return -1;
    if (resolve(c, mod_ai, "sceAppInstUtilInitialize", &c->ai_init) || resolve(c, mod_ai, "sceAppInstUtilAppUnInstall", &c->ai_uninstall) ||
        resolve(c, mod_ai, "sceAppInstUtilAppExists", &c->ai_exists) || resolve(c, mod_bg, "sceBgftServiceIntInit", &c->bg_init) ||
        resolve(c, mod_bg, "sceBgftServiceIntDownloadRegisterTaskByStorageEx", &c->bg_register) ||
        resolve(c, mod_bg, "sceBgftServiceDownloadStartTask", &c->bg_start) ||
        resolve(c, mod_bg, "sceBgftServiceDownloadGetProgress", &c->bg_progress))
        return -1;

    rc = c->ai_init();
    logv(c, "sceAppInstUtilInitialize rc", (u64)(u32)rc); /* non-zero (already initialised) is tolerated */

    c->bgft_params.heap = (void *)sys6(477, 0, BGFT_HEAP_SIZE, 3 /* RW */, 0x1002 /* MAP_PRIVATE|MAP_ANON */, -1, 0); /* mmap */
    c->bgft_params.heap_size = BGFT_HEAP_SIZE;
    if ((i64)c->bgft_params.heap < 0 && (i64)c->bgft_params.heap > -4096) { logl(c, "mmap for BGFT heap failed"); return -1; }
    rc = c->bg_init(&c->bgft_params);
    logv(c, "sceBgftServiceIntInit rc", (u64)(u32)rc); /* non-zero (already initialised by the shell) is tolerated */

    /* /data is /user/data from this process (ps4-ezremote-client installer.cpp InstallLocalPkg) */
    if (starts_with(c->pkg, "/data/")) { scopy(c->url, sizeof c->url, "/user"); scat(c->url, sizeof c->url, c->pkg); }
    else scopy(c->url, sizeof c->url, c->pkg);
    logs(c, "install url:", c->url);

    i32 task = -1;
    for (int attempt = 0; attempt < 3; attempt++) {
        memset(&c->dp, 0, sizeof c->dp);
        c->dp.param.entitlement_type = 5;
        c->dp.param.id = CONTENT_ID;
        c->dp.param.content_url = c->url;
        c->dp.param.content_name = "fefwps4";
        c->dp.param.icon_path = "";
        c->dp.param.playgo_scenario_id = "0";
        c->dp.param.option = BGFT_OPT_FORCE_UPDATE;
        c->dp.slot = 0;
        task = -1;
        rc = c->bg_register(&c->dp, &task);
        logv(c, "sceBgftServiceIntDownloadRegisterTaskByStorageEx rc", (u64)(u32)rc);
        if ((u32)rc == BGFT_ERR_ALREADY_INSTALLED_A || (u32)rc == BGFT_ERR_ALREADY_INSTALLED_B) {
            rc = c->ai_uninstall(TITLE_ID);
            logv(c, "sceAppInstUtilAppUnInstall rc", (u64)(u32)rc);
            sleep_ms(c, 3000);
            continue;
        }
        break;
    }
    if (rc != 0) return rc;
    logv(c, "install task id", (u64)(u32)task);

    rc = c->bg_start(task);
    logv(c, "sceBgftServiceDownloadStartTask rc", (u64)(u32)rc);
    if (rc != 0) return rc;

    /* Poll until the copy has finished (Store / ezremote use transferred >= length) or the task reports an error. */
    u32 quiet = 0;
    for (u32 i = 0; i < 3600; i++) { /* 3600 * 500 ms = 30 min */
        memset(&c->pr, 0, sizeof c->pr);
        rc = c->bg_progress(task, &c->pr);
        if (rc != 0) { logv(c, "GetProgress rc", (u64)(u32)rc); return rc; }
        if (c->pr.error_result != 0) { logv(c, "install task error", (u64)(u32)c->pr.error_result); return c->pr.error_result; }
        if (quiet++ % 10 == 0) { /* every 5 s: raw words so a struct-width mismatch is visible */
            u32 *w = (u32 *)&c->pr;
            scopy(c->line, sizeof c->line, "progress w2..w5:");
            for (int k = 2; k < 6; k++) { scat(c->line, sizeof c->line, " "); shex(c->line, sizeof c->line, w[k]); }
            scat(c->line, sizeof c->line, "\n");
            log_raw(c, c->line, 0);
        }
        if (c->pr.length > 0 && c->pr.transferred >= c->pr.length) { logl(c, "install: transfer complete"); break; }
        sleep_ms(c, 500);
    }

    /* The copy is done; the app may take a moment more to appear. Wait for AppExists (best effort, 2 min). */
    for (int i = 0; i < 120; i++) {
        i32 exists = 0;
        rc = c->ai_exists(TITLE_ID, &exists);
        if (rc == 0 && exists) { logl(c, "install: app exists"); return 0; }
        sleep_ms(c, 1000);
    }
    logl(c, "install: app did not appear within 120 s (will still try to launch)");
    return 0;
}

static i32 do_launch(struct ctx *c) {
    i32 mod_ss = load_sys_module(c, "libSceSystemService.sprx");
    i32 mod_us = load_sys_module(c, "libSceUserService.sprx");
    if (mod_ss < 0 || mod_us < 0) return -1;
    if (resolve(c, mod_ss, "sceLncUtilLaunchApp", &c->ss_launch) || resolve(c, mod_us, "sceUserServiceGetForegroundUser", &c->us_fg_user))
        return -1;
    i32 user = -1;
    i32 rc = c->us_fg_user(&user);
    logv(c, "sceUserServiceGetForegroundUser rc", (u64)(u32)rc);
    logv(c, "  user id", (u64)(u32)user);
    if (rc != 0 || user <= 0) { /* fall back to the initial user */
        if (resolve(c, mod_us, "sceUserServiceGetInitialUser", &c->us_init_user) == 0) {
            rc = c->us_init_user(&user);
            logv(c, "sceUserServiceGetInitialUser rc", (u64)(u32)rc);
            logv(c, "  user id", (u64)(u32)user);
        }
    }
    for (int attempt = 0; attempt < 30; attempt++) {
        memset(&c->lp, 0, sizeof c->lp);
        c->lp.size = sizeof c->lp;
        c->lp.user_id = user;
        rc = c->ss_launch(TITLE_ID, NULL, &c->lp);
        logv(c, "sceLncUtilLaunchApp rc", (u64)(u32)rc);
        if ((u32)rc == LNC_ERR_APP_NOT_FOUND) { sleep_ms(c, 2000); continue; } /* right after install the app can lag behind */
        if ((u32)rc == LNC_ERR_ALREADY_RUNNING) logl(c, "app is already running (kill=0 or kill unavailable)");
        break;
    }
    return rc;
}

/* ---- entry: first function in .text.start, the BinLoader jumps here -------------------------------------------------- */
__attribute__((section(".text.start"), used)) int payload_main(void) {
    struct ctx c;
    memset(&c, 0, sizeof c);
    i32 kernel = 0;
    if (bootstrap_libkernel(&kernel) != 0) return -1; /* nothing can be logged yet */
    if (resolve(&c, kernel, "sceKernelLoadStartModule", &c.k_load_start) || resolve(&c, kernel, "sceKernelOpen", &c.k_open) ||
        resolve(&c, kernel, "sceKernelWrite", &c.k_write) || resolve(&c, kernel, "sceKernelRead", &c.k_read) ||
        resolve(&c, kernel, "sceKernelClose", &c.k_close) || resolve(&c, kernel, "sceKernelMkdir", &c.k_mkdir) ||
        resolve(&c, kernel, "sceKernelUsleep", &c.k_usleep))
        return -2;
    c.k_mkdir(LOG_DIR, 0777);
    log_raw(&c, "launcher: start\n", 1); /* truncates the previous log */
    logv(&c, "libkernel handle", (u64)(u32)kernel);

    read_config(&c);
    logv(&c, "cfg install", (u64)c.want_install);
    logv(&c, "cfg kill", (u64)c.want_kill);
    logs(&c, "cfg pkg", c.pkg);

    /* optional symbols for killing a running instance */
    i32 mod_ss = load_sys_module(&c, "libSceSystemService.sprx");
    if (mod_ss > 0) {
        void *p = NULL;
        if (dlsym_sys(mod_ss, "sceSystemServiceGetAppId", &p) == 0) c.ss_get_app_id = p;
        p = NULL;
        if (dlsym_sys(mod_ss, "sceLncUtilKillApp", &p) == 0) c.ss_kill = p;
    }
    if (c.want_kill) kill_app(&c);

    if (c.want_install) {
        i32 rc = do_install(&c);
        logv(&c, "install result", (u64)(u32)rc);
        if (rc != 0) { logl(&c, "launcher: install FAILED, not launching"); return rc; }
    }
    i32 rc = do_launch(&c);
    logv(&c, "launch result", (u64)(u32)rc);
    logl(&c, rc == 0 ? "launcher: done OK" : "launcher: done with launch error");
    return rc;
}
