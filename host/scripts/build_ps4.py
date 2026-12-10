#!/usr/bin/env python3
"""Phase 2a: lift the game's code from the user's dump and compile every lifted translation unit for the PS4 target.

    python host/scripts/build_ps4.py verify  [--dump DIR]
    python host/scripts/build_ps4.py lift    [--dump DIR] [--jobs N]
    python host/scripts/build_ps4.py compile [--jobs N]
    python host/scripts/build_ps4.py link    [--jobs N]          # ONE ELF: lifted objects + runtime + settings app + game main
    python host/scripts/build_ps4.py pkg                          # fself + pkg of that ELF -> out/pkg/fefwps4.pkg
    python host/scripts/build_ps4.py all     [--dump DIR] [--jobs N]

Everything generated goes under the git-ignored out/ps4build/:  exefs/ (unpacked NSOs), lift/<module>/ (generated C++, with a
.lifted marker per finished module), obj/<module>/<unit>.o (+ <unit>.o.key, the hash of flags + compiler + sources + headers).
Each stage is resumable: finished modules and up-to-date objects are skipped.
`link` writes out/ps4build/undefined.txt (every unresolved symbol, demangled, with reference counts) from a first link with
--error-limit=0, then generates and compiles out/ps4build/autostubs.c (one logging, aborting function per undefined symbol) and links
again so a loadable ELF exists for measurement. Runtime objects come from ps4_runtime.compile_runtime(jobs) when that module exists.

Upstream is patched (patches/upstream, via apply_patches.py) around the lift and the runtime compile in `link`: both apply the
patches and unapply them again afterwards, so the submodule is clean when the script ends. `verify`/`compile` never touch upstream.
The lifter needs toolchain/py313 (unicorn, capstone, zbic, ...): the script re-runs itself under it when started by another Python.
"""
import argparse
import glob
import hashlib
import json
import os
import shutil
import subprocess
import sys
import re
import threading
import time
from concurrent.futures import ThreadPoolExecutor, FIRST_COMPLETED, wait

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))     # ps4pkg, ps4_runtime (python -I does not add the script folder)
ENV = json.load(open(os.path.join(ROOT, 'toolchain', 'env.json'), encoding='utf-8'))
PY313 = ENV['python']
UP = os.path.join(ROOT, 'upstream')
RELEASE = os.path.join(UP, 'game-build', 'release')
RECOMP = os.path.join(UP, 'recomp')
SITES = os.path.join(RECOMP, 'games', 'fefw', 'main.sites')
OUT = os.path.join(ROOT, 'out', 'ps4build')
EXEFS, LIFT, OBJ = (os.path.join(OUT, d) for d in ('exefs', 'lift', 'obj'))
# the dump folder: --dump, else $FEFWPS4_DUMP, else "dump" in the git-ignored host/device.json
def _default_dump():
    if os.environ.get('FEFWPS4_DUMP'):
        return os.environ['FEFWPS4_DUMP']
    dev = os.path.join(ROOT, 'host', 'device.json')
    if os.path.exists(dev):
        return json.load(open(dev, encoding='utf-8')).get('dump')
    return None


DEFAULT_DUMP = _default_dump()
OO = ENV['OO_PS4_TOOLCHAIN']
CLANGXX = ENV['clang++']

# flags for the lifted code (upstream's release flags, retargeted: Jaguar has AVX/F16C/BMI1/MOVBE/CX16, no AVX2/FMA/BMI2)
CXXFLAGS = ['--target=x86_64-pc-freebsd12-elf', '-march=btver2', '-mno-fma', '-fPIC', '-funwind-tables', '-std=c++20', '-O2',
            '-g0', '-fomit-frame-pointer', '-w', '-fno-exceptions', '-fno-rtti', '-fno-strict-aliasing', '-ffp-contract=off',
            '-fno-math-errno', '-fno-threadsafe-statics', '-DNX_INLINE_INDIRECT', '-DNX_NOESCAPE_CTX', '-mcx16',
            '-mllvm', '-capture-tracking-max-uses-to-explore=100000']
SHIM = os.path.join(ROOT, 'host', 'scripts', 'ps4_compat', 'ps4_cxx_shim.h')   # std::bit_cast etc. missing from OpenOrbis' libc++
INCLUDES = ['-I', os.path.join(RECOMP, 'include'), '-isystem', os.path.join(OO, 'include', 'c++', 'v1'),
            '-isystem', os.path.join(OO, 'include')]

# name, NSO, guest base, NxModule.index, translation units (upstream fefw_build.MODULES)
MODULES = [('main', 'main', 0x7100000000, 0, 153), ('sdk', 'sdk', 0x7500000000, 1, 50), ('subsdk0', 'subsdk0', 0x7600000000, 2, 5),
           ('subsdk1', 'subsdk1', 0x7640000000, 3, 14), ('subsdk2', 'subsdk2', 0x7680000000, 4, 3), ('rtld', 'rtld', 0x7700000000, 5, 1)]
EXEFS_FILES = ['main', 'sdk', 'subsdk0', 'subsdk1', 'subsdk2', 'rtld', 'main.npdm']


def log(*a):
    print(time.strftime('%H:%M:%S'), *a, flush=True)


def fb():
    """upstream's fefw_build module (verify, NSO unpack, hashing, free_memory). Imported, with its path globals pointed here."""
    if 'fefw_build' not in sys.modules:
        sys.path.insert(0, RELEASE)
        sys.path.insert(0, os.path.join(UP, 'tools', 'nso'))     # nso_unpack, which write_exefs imports
        import fefw_build
        fefw_build.RECOMP = RECOMP
        fefw_build.progress = lambda phase, done, total, text: log('[%s %d/%d] %s' % (phase, done, total, text))
    return sys.modules['fefw_build']


def sha(path):
    return fb().sha256(path)


# ---- verify ---------------------------------------------------------------------------------------------------------------
def cmd_verify(dump):
    exefs = os.path.join(dump, 'exefs')
    t = time.time()
    try:
        want = fb().verify(exefs)
    except fb().Fail as e:
        sys.exit('verify: ' + str(e))
    log('verify ok: %s, main build id %s (%.1f s)' % (want['version'], want['main_build_id'], time.time() - t))
    return exefs


def unpack(exefs):
    t = time.time()
    fb().write_exefs(exefs, EXEFS)
    log('unpacked NSOs -> %s (%.1f s)' % (os.path.relpath(EXEFS, ROOT), time.time() - t))


# ---- lift -----------------------------------------------------------------------------------------------------------------
LIFT_CMD = 'import sys; sys.path.insert(0, "."); from nxrecomp.__main__ import main; sys.exit(main(sys.argv[1:]) or 0)'


def run_patches(*args):
    r = subprocess.run([sys.executable, os.path.join(ROOT, 'host', 'scripts', 'apply_patches.py'), *args])
    if r.returncode:
        sys.exit('apply_patches failed')


def cmd_lift(dump, jobs):
    exefs = cmd_verify(dump)
    unpack(exefs)
    todo = [m for m in MODULES if not os.path.isfile(os.path.join(LIFT, m[0], '.lifted'))]
    if not todo:
        log('lift: all %d modules already lifted' % len(MODULES))
        return
    run_patches()
    try:
        for k, (name, nso, base, index, shards) in enumerate(MODULES):
            out = os.path.join(LIFT, name)
            if os.path.isfile(os.path.join(out, '.lifted')):
                log('lift [%d/%d] %s: already lifted' % (k + 1, len(MODULES), name))
                continue
            log('lift [%d/%d] %s ...' % (k + 1, len(MODULES), name))
            t = time.time()
            shutil.rmtree(out, ignore_errors=True)
            os.makedirs(out)
            args = ['lift', os.path.join(EXEFS, nso), out, '--name', name, '--base', hex(base), '--shards', str(shards),
                    '--jobs', str(jobs), '--game', 'fefw', '--index', str(index)]
            if name == 'main':
                args += ['--sites', SITES]
            r = subprocess.run([PY313, '-I', '-c', LIFT_CMD] + args, cwd=RECOMP)
            if r.returncode:
                sys.exit('lift of %s failed (exit %d)' % (name, r.returncode))
            open(os.path.join(out, '.lifted'), 'w').write('ok\n')
            n = len([f for f in os.listdir(out) if f.endswith('.cpp')])
            log('lift [%d/%d] %s done: %d units in %.1f s' % (k + 1, len(MODULES), name, n, time.time() - t))
    finally:
        run_patches('--unapply')


# ---- compile --------------------------------------------------------------------------------------------------------------
def compile_cmd(src, dst):
    return [CLANGXX] + CXXFLAGS + INCLUDES[:2] + ['-include', SHIM, '-I', os.path.dirname(src)] + INCLUDES[2:] + ['-c', src, '-o', dst]


def cmd_compile(jobs):
    r = subprocess.run([CLANGXX, '--version'], capture_output=True, text=True)
    shared = [r.stdout, CXXFLAGS, INCLUDES, sha(SHIM), fb().tree_hash(RECOMP, ['include'])]
    units, total_by = [], {}
    for name, *_ in MODULES:
        d = os.path.join(LIFT, name)
        if not os.path.isfile(os.path.join(d, '.lifted')):
            sys.exit('compile: module %s is not lifted (run lift first)' % name)
        hdrs = [(f, sha(os.path.join(d, f))) for f in sorted(os.listdir(d)) if not f.endswith('.cpp') and f != '.lifted']
        os.makedirs(os.path.join(OBJ, name), exist_ok=True)
        keep = set()
        for f in sorted(os.listdir(d)):
            if f.endswith('.cpp'):
                src = os.path.join(d, f)
                dst = os.path.join(OBJ, name, f[:-4] + '.o')
                key = hashlib.sha256(json.dumps([shared, hdrs, sha(src)]).encode()).hexdigest()[:20]
                units.append((name, src, dst, key))
                keep.update((os.path.basename(dst), os.path.basename(dst) + '.key'))
        for f in os.listdir(os.path.join(OBJ, name)):       # stale objects and half-written files
            if f not in keep:
                os.remove(os.path.join(OBJ, name, f))
    total = len(units)
    todo = []
    for u in units:
        _, _, dst, key = u
        try:
            if os.path.isfile(dst) and open(dst + '.key').read() == key:
                continue
        except OSError:
            pass
        todo.append(u)
    done = total - len(todo)
    log('compile: %d units, %d up to date, %d to build' % (total, done, len(todo)))
    todo.sort(key=lambda u: -os.path.getsize(u[1]))        # biggest first
    failed, lock, t0 = [], threading.Lock(), time.time()
    state = {'done': done}

    def one(u):
        name, src, dst, key = u
        t = time.time()
        tmp = dst + '.tmp'
        p = subprocess.run(compile_cmd(src, tmp), capture_output=True, text=True, errors='replace')
        with lock:
            if p.returncode:
                failed.append(u)
                log('FAIL %s/%s (exit %d, %.0f s)\n%s' % (name, os.path.basename(src), p.returncode, time.time() - t,
                                                         '\n'.join((p.stdout + p.stderr).splitlines()[:40])))
                if os.path.exists(tmp):
                    os.remove(tmp)
                return
            os.replace(tmp, dst)
            open(dst + '.key', 'w').write(key)
            state['done'] += 1
            log('[%d/%d] %s/%s %.0f s (%.2f MiB)' % (state['done'], total, name, os.path.basename(dst), time.time() - t,
                                                    os.path.getsize(dst) / 1048576))

    per_job = 2 << 30
    queue = list(todo)
    with ThreadPoolExecutor(max_workers=jobs) as ex:
        pending = set()
        while queue or pending:
            if queue and len(pending) < jobs:
                avail = fb().free_memory()
                if not pending or avail is None or avail >= per_job:
                    pending.add(ex.submit(one, queue.pop(0)))
                    time.sleep(1.0)       # a job that just started has not taken its memory yet
                    pending = {f for f in pending if not f.done()}
                    continue
            fin, pending = wait(pending, timeout=1.0, return_when=FIRST_COMPLETED)
            pending = set(pending)
    if failed:
        # retry failures alone, with all the memory (a bad_alloc under load is not a real failure)
        again, failed[:] = list(failed), []
        log('retrying %d failed units one at a time' % len(again))
        for u in again:
            one(u)
    log('compile finished in %.0f s: %d/%d objects, %d failed' % (time.time() - t0, state['done'], total, len(failed)))
    for name, *_ in MODULES:
        d = os.path.join(OBJ, name)
        objs = [f for f in os.listdir(d) if f.endswith('.o')]
        log('  %-8s %3d objects  %8.1f MiB' % (name, len(objs), sum(os.path.getsize(os.path.join(d, f)) for f in objs) / 1048576))
    if failed:
        sys.exit('compile: %d units failed' % len(failed))


# ---- link -----------------------------------------------------------------------------------------------------------------
LLVM_BIN = os.path.dirname(CLANGXX)
APP_OUT = os.path.join(OUT, 'app')                      # boot/settings app objects built with FEFWPS4_WITH_GAME, game main
ELF = os.path.join(OUT, 'fefwps4.elf')
UNDEFINED_TXT = os.path.join(OUT, 'undefined.txt')
AUTOSTUBS_C = os.path.join(OUT, 'autostubs.c')
GAME_DIR = os.path.join(ROOT, 'ps4', 'game')
BOOT_DIR = os.path.join(ROOT, 'ps4', 'boot')
# Sce libraries of the settings app + the game's likely needs; only those present in the toolchain are linked
SCE_LIBS = ['SceVideoOut', 'ScePad', 'SceUserService', 'SceSystemService', 'SceAudioOut', 'SceSysmodule']


def tool_env():
    import ps4pkg
    return ps4pkg.tool_environment(ENV)


def compile_game_main():
    """ps4/game/*.cpp: nxrt public headers + recomp headers, the lifted code's flags."""
    objs = []
    os.makedirs(os.path.join(APP_OUT, 'game'), exist_ok=True)
    for src in sorted(glob.glob(os.path.join(GAME_DIR, '*.cpp'))):
        dst = os.path.join(APP_OUT, 'game', os.path.basename(src)[:-4] + '.o')
        flags = [f for f in CXXFLAGS if f not in ('-fno-exceptions', '-fno-rtti', '-std=c++20', '-w')] + ['-std=gnu++20', '-Wall']
        cmd = ([CLANGXX] + flags + ['-include', SHIM, '-I', GAME_DIR, '-I', os.path.join(RECOMP, 'include'),
               '-I', os.path.join(UP, 'runtime', 'include'), '-I', os.path.join(UP, 'runtime', 'games'),
               '-I', os.path.join(UP, 'runtime', 'src')] + [      # gfx/play/pad_map.h (pad_source.cpp)
               '-isystem', os.path.join(OO, 'include', 'c++', 'v1'), '-isystem', os.path.join(OO, 'include'),
               '-c', src, '-o', dst])
        p = subprocess.run(cmd, capture_output=True, text=True, errors='replace')
        if p.returncode:
            sys.exit('compile %s failed:\n%s' % (src, (p.stdout + p.stderr)[:6000]))
        if p.stderr.strip():
            log(p.stderr.strip()[:3000])
        objs.append(dst)
    log('game main: %d object(s)' % len(objs))
    return objs


def compile_app_objs():
    """The settings app (ps4/boot + ps4/common) with -DFEFWPS4_WITH_GAME, compiled like ps4pkg does."""
    import ps4pkg
    from pathlib import Path
    spec = json.load(open(os.path.join(BOOT_DIR, 'spike.json'), encoding='utf-8'))
    spec['include_dirs'] = spec.get('include_dirs', []) + ['../game']
    objs = ps4pkg.compile_all(ENV, spec, Path(BOOT_DIR), Path(APP_OUT), ['FEFWPS4_WITH_GAME'], tool_env())
    return [str(o) for o in objs]


def runtime_objs(jobs):
    try:
        import ps4_runtime
    except ImportError:
        log('link: ps4_runtime.py not found: linking without the runtime (its symbols will be auto-stubbed)')
        return [], []
    t = time.time()
    run_patches()               # runtime fixes live in patches/upstream too (e.g. 0002, TLS size): applied for the compile only
    try:
        objs = [str(o) for o in ps4_runtime.compile_runtime(jobs)]
    finally:
        run_patches('--unapply')
    log('runtime: %d objects (%.0f s)' % (len(objs), time.time() - t))
    return objs, list(getattr(ps4_runtime, 'LIBS', []))


def link_libs(extra):
    have = set(os.listdir(os.path.join(OO, 'lib')))
    libs = list(ENV['link_libs'])
    if any(n.startswith('lib') and n.endswith('.a') for n in have):
        for n in ('c++abi', 'unwind'):                  # the runtime throws and catches; harmless when unused
            if 'lib%s.a' % n in have:
                libs.append('-l' + n)
    libs += ['-l' + n for n in SCE_LIBS if 'lib%s.so' % n in have]
    for l in extra:
        if l not in libs:
            libs.append(l)
    return libs


def run_lld(objs, libs, elf):
    os.makedirs(os.path.dirname(elf), exist_ok=True)
    rsp = os.path.join(OUT, 'link.rsp')
    # fefw_fma.c defines fma/fmaf to the game's rounding: it must be defined before any object references them, or lld
    # fetches libc.a's fma.lo first and reports a duplicate symbol
    # Same for wchar32.cpp (4-byte wchar_t versions of musl's wide functions; musl here is built with a 2-byte wchar_t) and
    # host_heap.cpp (musl's __mmap/__munmap: malloc's memory from direct memory instead of flexible memory).
    # In this order: an object listed earlier may reference what a later one defines, never the reverse.
    first = ('/host_heap.cpp.o', '/wchar32.cpp.o', '/fefw_fma.c.o')
    rank = lambda o: next((i for i, f in enumerate(first) if o.replace('\\', '/').endswith(f)), len(first))
    objs = sorted(objs, key=rank)
    with open(rsp, 'w') as f:                           # 500+ long paths: past the Windows command-line limit
        for o in objs:
            f.write('"%s"\n' % o.replace('\\', '/'))
    cmd = ([ENV['ld.lld']] + ENV['link_flags'] + ['--sort-section=name', '--no-dependent-libraries', '--wrap=__cxa_throw', '--wrap=pthread_create', '--wrap=clock_gettime', '--wrap=clock_getres', '--error-limit=0', '--no-demangle', '-o', elf] + libs +
           [ENV['link_crt'], '@' + rsp])
    t = time.time()
    p = subprocess.run(cmd, capture_output=True, text=True, errors='replace', env=tool_env())
    return p, time.time() - t


def parse_undefined(text):
    """{mangled name: [reference count, first referencing object]} and the other error lines."""
    und, other, cur = {}, [], None
    for line in text.splitlines():
        m = re.match(r'ld\.lld: error: undefined symbol: (.+)$', line)
        if m:
            cur = und.setdefault(m.group(1).strip(), [0, ''])
            continue
        if line.startswith('ld.lld: error:'):
            other.append(line)
            cur = None
            continue
        if cur is None:
            continue
        m = re.match(r'>>> referenced by (.+?)(?::\(.*\))?$', line)
        if m:
            cur[0] += 1
            if not cur[1]:
                cur[1] = os.path.basename(m.group(1).split('(')[0].strip().rstrip(':'))
            continue
        m = re.match(r'>>> referenced (\d+) more times', line)
        if m:
            cur[0] += int(m.group(1))
    return und, other


def demangle(names):
    if not names:
        return []
    p = subprocess.run([os.path.join(LLVM_BIN, 'llvm-cxxfilt.exe')], input='\n'.join(names) + '\n', capture_output=True, text=True,
                       errors='replace')
    out = p.stdout.splitlines()
    return out if len(out) == len(names) else list(names)


def write_undefined(und):
    names = sorted(und)
    dem = demangle(names)
    rows = sorted(zip(dem, names), key=lambda r: r[0])
    total_refs = sum(v[0] for v in und.values())
    with open(UNDEFINED_TXT, 'w', encoding='utf-8') as f:
        f.write('%d undefined symbols, %d references\n# demangled | references | first referencing object\n' % (len(rows), total_refs))
        for d, n in rows:
            f.write('%s | %d | %s\n' % (d, und[n][0], und[n][1]))
    return rows


def write_autostubs(names):
    with open(AUTOSTUBS_C, 'w', encoding='ascii', errors='replace') as f:
        f.write('/* generated by build_ps4.py link: one stub per symbol that no object defines */\n'
                'extern int puts(const char*);\nextern void abort(void);\n'
                'static void __attribute__((noreturn)) fw_unresolved(const char* n) { puts("fefwps4: unresolved symbol called:"); puts(n); abort(); }\n')
        for i, n in enumerate(names):
            lit = n.replace('\\', '\\\\').replace('"', '\\"')
            f.write('void fw_stub_%d(void) __asm__("%s");\nvoid fw_stub_%d(void) { fw_unresolved("%s"); }\n' % (i, lit, i, lit))
    dst = AUTOSTUBS_C[:-2] + '.o'
    cmd = [ENV['clang']] + ENV['compile_flags'] + ['-O1', '-w', '-c', AUTOSTUBS_C, '-o', dst]
    p = subprocess.run(cmd, capture_output=True, text=True, errors='replace')
    if p.returncode:
        sys.exit('autostubs compile failed:\n' + (p.stdout + p.stderr)[:4000])
    return dst


def elf_sizes(elf):
    """Section sizes summed by family (.data includes .data.rel.ro, .eh_frame includes the header, ...)."""
    p = subprocess.run([os.path.join(LLVM_BIN, 'llvm-size.exe'), '-A', elf], capture_output=True, text=True)
    sizes = {}
    for line in p.stdout.splitlines():
        parts = line.split()
        if len(parts) >= 2 and parts[0].startswith('.') and parts[1].isdigit():
            for fam in ('.text', '.rodata', '.data', '.bss', '.eh_frame', '.gcc_except_table', '.rela.dyn', '.tls'):
                if parts[0] == fam or parts[0].startswith(fam + '.') or (fam == '.eh_frame' and parts[0] == '.eh_frame_hdr'):
                    sizes[fam] = sizes.get(fam, 0) + int(parts[1])
                    break
    return sizes


def cmd_link(jobs):
    t0 = time.time()
    lifted = sorted(glob.glob(os.path.join(OBJ, '*', '*.o')))
    if not lifted:
        sys.exit('link: no lifted objects in %s (run compile first)' % OBJ)
    rt, rt_libs = runtime_objs(jobs)
    app = compile_app_objs() + compile_game_main()
    objs = lifted + rt + app
    libs = link_libs(rt_libs)
    log('link: %d lifted + %d runtime + %d app objects, libs: %s' % (len(lifted), len(rt), len(app), ' '.join(libs)))
    p, dt = run_lld(objs, libs, ELF)
    log('link pass 1: %.1f s, exit %d' % (dt, p.returncode))
    und, other = parse_undefined(p.stderr)
    if p.returncode and not und and not other:
        sys.exit('link failed:\n' + p.stderr[:6000])
    if other:
        log('link: %d error(s) that are not undefined symbols (first 15):' % len(other))
        for l in other[:15]:
            log('  ' + l)
        sys.exit('link: fix those first')
    link_time = dt
    if und:
        rows = write_undefined(und)
        log('link: %d undefined symbols (%d references) -> %s' % (len(rows), sum(v[0] for v in und.values()), os.path.relpath(UNDEFINED_TXT, ROOT)))
        for d, n in sorted(rows, key=lambda r: -und[r[1]][0])[:15]:
            log('  %6d  %s' % (und[n][0], d[:150]))
        stub = write_autostubs(sorted(und))
        log('link: autostubs for %d symbols -> %s' % (len(und), os.path.relpath(AUTOSTUBS_C, ROOT)))
        p, dt = run_lld(objs + [stub], libs, ELF)
        link_time += dt
        log('link pass 2 (with stubs): %.1f s, exit %d' % (dt, p.returncode))
        if p.returncode:
            sys.exit('link with autostubs failed:\n' + p.stderr[:6000])
    sz = elf_sizes(ELF)
    log('ELF %s: %.1f MiB' % (os.path.relpath(ELF, ROOT), os.path.getsize(ELF) / 1048576))
    log('sections: ' + ', '.join('%s %.1f MiB' % (k, sz.get(k, 0) / 1048576) for k in ('.text', '.rodata', '.data', '.bss', '.eh_frame', '.rela.dyn')))
    log('link total %.1f s (lld %.1f s)' % (time.time() - t0, link_time))


def cmd_pkg():
    import ps4pkg
    from pathlib import Path
    if not os.path.isfile(ELF):
        sys.exit('pkg: %s missing (run link first)' % ELF)
    spec = json.load(open(os.path.join(BOOT_DIR, 'spike.json'), encoding='utf-8'))
    dev = os.path.join(ROOT, 'host', 'device.json')
    if os.path.exists(dev):                      # local home-screen title, e.g. the game's own name (git-ignored, like out/art)
        spec['title'] = json.load(open(dev, encoding='utf-8')).get('pkg_title') or spec['title']
    ps4pkg.validate_spec(spec)
    te = tool_env()
    stage = Path(OUT) / 'stage'
    if stage.exists():
        shutil.rmtree(stage)
    stage.mkdir(parents=True)
    work = Path(OUT)
    try:
        t = time.time()
        ps4pkg.make_fself(ENV, Path(ELF), stage, te)
        eboot = stage / 'eboot.bin'
        log('eboot.bin: %.1f MiB (%.0f s)' % (eboot.stat().st_size / 1048576, time.time() - t))
        ps4pkg.stage_assets(ENV, spec, Path(BOOT_DIR), stage, Path(ROOT) / 'out' / 'art')   # make_art.py
        ps4pkg.make_sfo(ENV, spec, stage, te)
        pkg_dir = work / 'pkgout'
        pkg_dir.mkdir(exist_ok=True)
        pkg = ps4pkg.make_pkg(ENV, spec, stage, pkg_dir, te)
    except ps4pkg.BuildError as e:
        sys.exit('pkg: %s' % e)
    dst = os.path.join(ROOT, 'out', 'pkg', 'fefwps4.pkg')
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    shutil.copyfile(str(pkg), dst)
    log('pkg: %s (%.1f MiB)' % (os.path.relpath(dst, ROOT), os.path.getsize(dst) / 1048576))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('cmd', choices=['verify', 'lift', 'compile', 'link', 'pkg', 'all'])
    ap.add_argument('--dump', default=DEFAULT_DUMP, help='dump folder holding exefs/ (default: %(default)s)')
    ap.add_argument('--jobs', type=int, default=max(1, (os.cpu_count() or 2) - 1))
    a = ap.parse_args()
    if a.cmd in ('verify', 'lift', 'all') and not a.dump:
        ap.error('no dump folder: pass --dump, set FEFWPS4_DUMP, or add "dump" to host/device.json')
    if os.path.normcase(os.path.abspath(sys.executable)) != os.path.normcase(os.path.abspath(PY313)):
        sys.exit(subprocess.run([PY313, '-I', os.path.abspath(__file__)] + sys.argv[1:]).returncode)
    t = time.time()
    if a.cmd == 'verify':
        cmd_verify(a.dump)
    if a.cmd in ('lift', 'all'):
        tl = time.time()
        cmd_lift(a.dump, a.jobs)
        log('== lift stage: %.0f s' % (time.time() - tl))
    if a.cmd in ('compile', 'all'):
        tc = time.time()
        cmd_compile(a.jobs)
        log('== compile stage: %.0f s' % (time.time() - tc))
    if a.cmd in ('link', 'all'):
        cmd_link(a.jobs)
    if a.cmd in ('pkg', 'all'):
        cmd_pkg()
    log('total %.0f s' % (time.time() - t))


if __name__ == '__main__':
    main()
