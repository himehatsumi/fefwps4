#!/usr/bin/env python3
"""Phase 2b part A: compile the upstream fefw-recomp runtime for the PS4 target through the Win32 shim.

    python host/scripts/ps4_runtime.py compile   [--jobs N] [--only SUBSTR] [--keep-going]
    python host/scripts/ps4_runtime.py list      per-source dispositions (the Phase 3 work list)
    python host/scripts/ps4_runtime.py undefined Win32/shim functions the runtime objects still reference but nothing defines

What is compiled is decided by ps4/platform/runtime_manifest.json (one disposition per upstream source):
  as_is     compiled unchanged; the Windows API it uses comes from ps4/platform/win32/include (fake windows.h ...)
  replaced  upstream file excluded; a file in ps4/platform/replace/ provides its symbols
  stubbed   like replaced, with logging stubs that fail (real PS4 versions are Phase 3)
  excluded  not compiled; nothing references it
plus every file in ps4/platform/win32/*.cpp (the shim's implementation) and ps4/platform/replace/*.
Objects go to the git-ignored out/ps4build/rtobj/ (+ .o.key, the hash of flags + compiler + source + headers). No linking here:
build_ps4.py imports compile_runtime() and RUNTIME_LINK_FLAGS. Upstream is patched only while build_ps4.py compiles it (patches/upstream, applied and unapplied around compile_runtime).
Runs under toolchain/py313 like build_ps4.py (re-executes itself).
"""
import argparse
import fnmatch
import glob
import hashlib
import json
import os
import re
import subprocess
import sys
import threading
import time
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
ENV = json.load(open(os.path.join(ROOT, 'toolchain', 'env.json'), encoding='utf-8'))
UP = os.path.join(ROOT, 'upstream')
PLAT = os.path.join(ROOT, 'ps4', 'platform')
MANIFEST = os.path.join(PLAT, 'runtime_manifest.json')
OUT = os.path.join(ROOT, 'out', 'ps4build')
RTOBJ = os.path.join(OUT, 'rtobj')
RTGEN = os.path.join(OUT, 'rtgen')
OO = ENV['OO_PS4_TOOLCHAIN']
CLANGXX, CLANG = ENV['clang++'], ENV['clang']
NM = os.path.join(os.path.dirname(CLANG), 'llvm-nm.exe' if os.name == 'nt' else 'llvm-nm')
SHIM_CXX = os.path.join(ROOT, 'host', 'scripts', 'ps4_compat', 'ps4_cxx_shim.h')
WIN32_INC = os.path.join(PLAT, 'win32', 'include')

# Libraries and flags the final link needs on top of build_ps4's own (toolchain/env.json link_flags/link_libs).
RUNTIME_LINK_FLAGS = []
RUNTIME_LINK_LIBS = []

# Source trees of the runtime (relative to upstream/); every .cpp/.c below is a manifest candidate.
SOURCE_ROOTS = ['runtime/src', 'runtime/games/fefw', 'game-build/fefw/src', 'game-build/fefw/third_party/zstd', 'tools/tiling/src']
SOURCE_SKIP = ('runtime/games/fefw/tests/',)       # test code is not part of the runtime

CXXFLAGS = ['--target=x86_64-pc-freebsd12-elf', '-march=btver2', '-mno-fma', '-mcx16', '-fPIC', '-funwind-tables', '-std=c++20',
            '-O2', '-g0', '-w', '-fdeclspec', '-fno-char8_t', '-fexceptions', '-frtti', '-fno-strict-aliasing', '-fno-math-errno',
            '-DNXRT_PS4=1', '-D_GNU_SOURCE', '-DNOMINMAX', '-DWIN32_LEAN_AND_MEAN', '-D_CRT_SECURE_NO_WARNINGS']
# the fma/fmaf of fefw_fma.c must round exactly once per operation; zstd is the decoder-only copy the release package carries
CFLAGS = ['--target=x86_64-pc-freebsd12-elf', '-march=btver2', '-mno-fma', '-mcx16', '-fPIC', '-funwind-tables', '-std=gnu11', '-O2',
          '-g0', '-w', '-ffp-contract=off', '-fno-math-errno', '-DNXRT_PS4=1', '-DZSTD_DISABLE_ASM', '-DZSTD_LEGACY_SUPPORT=0',
          '-DZSTD_TRACE=0']                                 # no weak trace hooks: create-fself rejects unresolved weak symbols


def log(*a):
    print(time.strftime('%H:%M:%S'), *a, flush=True)


def up(*p):
    return os.path.join(UP, *p)


def vulkan_include():
    """Vulkan headers (types and enums only; no Vulkan code runs): $VULKAN_SDK, toolchain/env.json 'vulkan_include', or C:/VulkanSDK/*."""
    cands = []
    if ENV.get('vulkan_include'):
        cands.append(ENV['vulkan_include'])
    if os.environ.get('VULKAN_SDK'):
        cands.append(os.path.join(os.environ['VULKAN_SDK'], 'Include'))
        cands.append(os.path.join(os.environ['VULKAN_SDK'], 'include'))
    cands += sorted(glob.glob('C:/VulkanSDK/*/Include'), reverse=True) + ['/usr/include']
    for c in cands:
        if os.path.isfile(os.path.join(c, 'vulkan', 'vulkan.h')):
            return c
    return None


def include_flags():
    inc = [WIN32_INC, os.path.join(PLAT, 'win32', 'vk'), RTGEN,
           up('runtime', 'include'), up('recomp', 'include'), up('runtime', 'src'), up('runtime', 'games'),
           up('runtime', 'games', 'fefw'), up('runtime', 'src', 'gfx'), up('runtime', 'src', 'gfx', 'nvn'),
           up('runtime', 'src', 'gfx', 'play'), up('runtime', 'src', 'gfx', 'nvn', 'third_party'),
           up('tools', 'tiling', 'include'), up('tools', 'textures', 'include'), up('game-build', 'fefw', 'third_party', 'zstd')]
    r = []
    for d in inc:
        r += ['-I', d]
    vk = vulkan_include()
    if vk:
        r += ['-isystem', vk]
    r += ['-isystem', os.path.join(OO, 'include', 'c++', 'v1'), '-isystem', os.path.join(OO, 'include')]
    return r


# ---- manifest -------------------------------------------------------------------------------------------------------------
def load_manifest():
    return json.load(open(MANIFEST, encoding='utf-8'))


def enumerate_sources():
    """Every candidate upstream source, as paths relative to upstream/ with '/'."""
    out = []
    for r in SOURCE_ROOTS:
        for d, _dirs, names in os.walk(up(*r.split('/'))):
            for n in names:
                if n.endswith(('.cpp', '.c')):
                    rel = os.path.relpath(os.path.join(d, n), UP).replace('\\', '/')
                    if not rel.startswith(SOURCE_SKIP):
                        out.append(rel)
    return sorted(out)


def classify(man, sources):
    """-> {rel: rule}: the first manifest rule whose glob matches (fnmatch, '*' crosses '/'); a source with none is an error."""
    res, missing = {}, []
    for s in sources:
        for rule in man['sources']:
            if fnmatch.fnmatchcase(s, rule['glob']):
                res[s] = rule
                break
        else:
            missing.append(s)
    if missing:
        sys.exit('manifest: no rule for:\n  ' + '\n  '.join(missing))
    return res


def ps4_units():
    """The PS4-side files compiled for every build: the shim implementation and the replacement sources."""
    u = []
    for sub in ('win32', 'replace'):
        for ext in ('*.cpp', '*.c'):
            u += sorted(glob.glob(os.path.join(PLAT, sub, ext)))
    return u


def plan(man=None):
    """-> list of units {src, rel, lang, flags, obj}: what compile_runtime builds."""
    man = man or load_manifest()
    cls = classify(man, enumerate_sources())
    units = []
    vk = vulkan_include()
    for rel, rule in cls.items():
        if rule['disposition'] in ('excluded', 'replaced', 'stubbed'):
            continue
        if rule.get('needs') == 'vulkan_headers' and not vk:
            continue
        units.append(dict(src=up(*rel.split('/')), rel='up/' + rel, flags=rule.get('cflags', [])))
    for p in ps4_units():
        units.append(dict(src=p, rel='ps4/' + os.path.relpath(p, PLAT).replace('\\', '/'), flags=[]))
    for u in units:
        u['lang'] = 'c' if u['src'].endswith('.c') else 'c++'
        u['obj'] = os.path.join(RTOBJ, u['rel'] + '.o')
    return units


# ---- generated files ------------------------------------------------------------------------------------------------------
def gen_config_keys():
    """src/diag/config.cpp includes config_keys.inc: the ini keys read by name (port of runtime/cmake/config_keys.cmake)."""
    pat = re.compile(r'config_(?:get_(?:str|int|bool|double)|has|source)\("([a-z0-9_]*)", *"([a-z0-9_]+)"')
    keys = set()
    for root in (up('runtime', 'src'), up('runtime', 'games'), up('game-build', 'fefw', 'src')):
        for d, _dirs, names in os.walk(root):
            for n in names:
                if n.endswith(('.cpp', '.h')):
                    for m in pat.finditer(open(os.path.join(d, n), encoding='utf-8', errors='replace').read()):
                        keys.add('%s/%s' % m.groups())
    doc = up('runtime', 'docs', 'CONFIG.md')
    if os.path.isfile(doc):
        for m in re.finditer(r'^\| `([a-z0-9_]+)` \| `([a-z0-9_]+)` \|', open(doc, encoding='utf-8').read(), re.M):
            keys.add('%s/%s' % m.groups())
    text = '// Generated by ps4_runtime.py (port of cmake/config_keys.cmake).\n' + ''.join('"%s",\n' % k for k in sorted(keys))
    write_if_changed(os.path.join(RTGEN, 'config_keys.inc'), text)


def write_if_changed(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    if not os.path.isfile(path) or open(path, encoding='utf-8').read() != text:
        open(path, 'w', encoding='utf-8', newline='\n').write(text)


def gen_files():
    gen_config_keys()
    # where fefw.exe looks for the dump; the PS4 main overrides these through [fs] keys, so the defaults only have to exist
    write_if_changed(os.path.join(RTGEN, 'fefw_paths.h'),
                     '#pragma once\n#define FEFW_EXEFS_DEFAULT "/data/fefwps4/game/exefs"\n#define FEFW_MAIN_DEFAULT ""\n'
                     '#define FEFW_ROMFS_DEFAULT "/data/fefwps4/game/romfs"\n')


# ---- compile --------------------------------------------------------------------------------------------------------------
def sha_file(p):
    return hashlib.sha256(open(p, 'rb').read()).hexdigest()


def header_digest():
    """One hash over every header/.inc a runtime TU can include (upstream runtime + recomp include + the shim)."""
    h = hashlib.sha256()
    roots = [up('runtime', 'include'), up('runtime', 'src'), up('runtime', 'games'), up('recomp', 'include'), WIN32_INC,
             os.path.join(PLAT, 'win32', 'vk'), os.path.join(PLAT, 'replace'), os.path.join(PLAT, 'win32'), RTGEN]
    for r in roots:
        for d, dirs, names in os.walk(r):
            dirs.sort()
            for n in sorted(names):
                if n.endswith(('.h', '.inc', '.hpp')):
                    p = os.path.join(d, n)
                    h.update(('%s\0%s\0' % (os.path.relpath(p, ROOT), sha_file(p))).encode())
    return h.hexdigest()


def compile_cmd(u):
    c = u['lang'] == 'c'
    base = (CFLAGS if c else CXXFLAGS) + include_flags() + u['flags']
    if not c:
        base += ['-include', SHIM_CXX, '-include', os.path.join(WIN32_INC, 'nxw_crt.h'), '-include', os.path.join(WIN32_INC, 'nxw_std.h')]
    return [CLANG if c else CLANGXX] + base + ['-c', u['src'], '-o', u['obj'] + '.tmp'], base


def compile_runtime(jobs=None, only=None, keep_going=True, quiet=False):
    """Compile every manifest source to out/ps4build/rtobj. Returns the list of all object paths (the units that failed raise
    SystemExit unless keep_going)."""
    jobs = jobs or max(1, (os.cpu_count() or 2) - 1)
    t0 = time.time()
    gen_files()
    units = plan()
    ver = subprocess.run([CLANGXX, '--version'], capture_output=True, text=True).stdout
    hdr = header_digest()
    todo = []
    for u in units:
        _cmd, base = compile_cmd(u)
        u['key'] = hashlib.sha256(json.dumps([ver, base, hdr, sha_file(u['src'])]).encode()).hexdigest()[:20]
        os.makedirs(os.path.dirname(u['obj']), exist_ok=True)
        ok = False
        try:
            ok = os.path.isfile(u['obj']) and open(u['obj'] + '.key').read() == u['key']
        except OSError:
            pass
        if not ok and (not only or only in u['rel']):
            todo.append(u)
    keep = set(os.path.normpath(u['obj']) for u in units) | set(os.path.normpath(u['obj'] + '.key') for u in units)
    for d, _dirs, names in os.walk(RTOBJ):         # objects of sources that left the build (excluded, renamed)
        for n in names:
            if os.path.normpath(os.path.join(d, n)) not in keep:
                os.remove(os.path.join(d, n))
    total = len(units)
    done = [total - len(todo)]
    log('runtime: %d units, %d up to date, %d to build' % (total, done[0], len(todo)))
    todo.sort(key=lambda u: -os.path.getsize(u['src']))
    failed, lock = [], threading.Lock()

    def one(u):
        t = time.time()
        cmd, _ = compile_cmd(u)
        p = subprocess.run(cmd, capture_output=True, text=True, errors='replace')
        with lock:
            if p.returncode:
                failed.append(u['rel'])
                msg = '\n'.join((p.stdout + p.stderr).splitlines()[:30])
                log('FAIL %s (exit %d)\n%s' % (u['rel'], p.returncode, msg))
                if os.path.exists(u['obj'] + '.tmp'):
                    os.remove(u['obj'] + '.tmp')
                return
            os.replace(u['obj'] + '.tmp', u['obj'])
            open(u['obj'] + '.key', 'w').write(u['key'])
            done[0] += 1
            if not quiet:
                log('[%d/%d] %s %.1f s' % (done[0], total, u['rel'], time.time() - t))

    with ThreadPoolExecutor(max_workers=jobs) as ex:
        list(ex.map(one, todo))
    log('runtime compile: %d/%d objects, %d failed, %.0f s' % (done[0], total, len(failed), time.time() - t0))
    if failed and not keep_going:
        sys.exit('runtime compile: %d units failed' % len(failed))
    return [u['obj'] for u in units if os.path.isfile(u['obj'])]


# ---- undefined ------------------------------------------------------------------------------------------------------------
def cmd_undefined(show_all=False):
    """Symbols the runtime objects reference that no runtime object defines (the link's open ends), and duplicate definitions.
    Win32/shim names (CamelCase) are the Phase 3 work list; libc/libc++/libkernel names resolve at link time and are shown with --all."""
    objs = compile_runtime(quiet=True)
    defined, undefined = {}, {}
    for o in objs:
        r = subprocess.run([NM, '-g', '--no-demangle', o], capture_output=True, text=True, errors='replace')
        rel = os.path.relpath(o, RTOBJ).replace(os.sep, '/')[:-2]
        for line in r.stdout.splitlines():
            f = line.split()
            if len(f) == 2 and f[0] == 'U':
                undefined.setdefault(f[1], set()).add(rel)
            elif len(f) == 3 and f[1] in 'TDBRS':
                defined.setdefault(f[2], set()).add(rel)
    defined_any = set(defined)
    miss = sorted(s for s in undefined if s not in defined_any and not s.startswith(('_ZNSt', '_ZNKSt', '_ZSt', '_ZTVSt', '_ZTISt', '_ZTSSt', '_ZTv0_n24_NSt', '_ZTv0_n')))
    cxxfilt = os.path.join(os.path.dirname(CLANG), 'llvm-cxxfilt.exe' if os.name == 'nt' else 'llvm-cxxfilt')
    dem = subprocess.run([cxxfilt], input=chr(10).join(miss), capture_output=True, text=True).stdout.splitlines()
    runtime_side = [(d, s) for s, d in zip(miss, dem) if d.startswith('nxrt') or d.startswith('tegra') or re.match(r'^[A-Z][A-Za-z0-9]*$', d)]
    log('open ends in nxrt/Win32/tegra names: %d' % len(runtime_side))
    for d, s in runtime_side:
        print('  %-70s <- %s' % (d[:70], ', '.join(sorted(undefined[s]))[:80]))
    other = [d for s, d in zip(miss, dem) if (d, s) not in runtime_side]
    log('libc / libc++ / libkernel / link-script names left to the link: %d' % len(other))
    if show_all:
        for d in other:
            print('  ', d)
    dups = sorted(s for s, f in defined.items() if len(f) > 1 and not s.startswith(('_ZT', '_ZGV', '_ZZ')))
    log('symbols defined twice: %d' % len(dups))
    for s in dups[:50]:
        print('  ', s, sorted(defined[s]))


def cmd_list():
    man = load_manifest()
    cls = classify(man, enumerate_sources())
    counts = {}
    for s, r in sorted(cls.items()):
        counts[r['disposition']] = counts.get(r['disposition'], 0) + 1
        if r['disposition'] != 'as_is':
            print('%-9s %-60s %s' % (r['disposition'], s, r.get('note', '')))
    print(counts, 'plus', len(ps4_units()), 'ps4 shim/replacement units')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('cmd', choices=['compile', 'list', 'undefined'])
    ap.add_argument('--jobs', type=int, default=max(1, (os.cpu_count() or 2) - 1))
    ap.add_argument('--only', help='compile only units whose path contains this text')
    ap.add_argument('--keep-going', action='store_true', help='report failures but exit 0')
    ap.add_argument('--all', action='store_true', help='undefined: also list libc/libc++ names')
    a = ap.parse_args()
    py = ENV['python']
    if os.path.normcase(os.path.abspath(sys.executable)) != os.path.normcase(os.path.abspath(py)):
        sys.exit(subprocess.run([py, '-I', os.path.abspath(__file__)] + sys.argv[1:]).returncode)
    if a.cmd == 'compile':
        compile_runtime(a.jobs, a.only, keep_going=a.keep_going)
    elif a.cmd == 'list':
        cmd_list()
    else:
        cmd_undefined('--all' in sys.argv)


if __name__ == '__main__':
    main()
