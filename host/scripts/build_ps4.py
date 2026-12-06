#!/usr/bin/env python3
"""Phase 2a: lift the game's code from the user's dump and compile every lifted translation unit for the PS4 target.

    python host/scripts/build_ps4.py verify  [--dump DIR]
    python host/scripts/build_ps4.py lift    [--dump DIR] [--jobs N]
    python host/scripts/build_ps4.py compile [--jobs N]
    python host/scripts/build_ps4.py all     [--dump DIR] [--jobs N]

Everything generated goes under the git-ignored out/ps4build/:  exefs/ (unpacked NSOs), lift/<module>/ (generated C++, with a
.lifted marker per finished module), obj/<module>/<unit>.o (+ <unit>.o.key, the hash of flags + compiler + sources + headers).
Each stage is resumable: finished modules and up-to-date objects are skipped. No linking here.

Upstream is patched (patches/upstream, via apply_patches.py) around the lift only: `lift` applies the patches, lifts, and
unapplies them again afterwards, so the submodule is clean when the script ends. `verify`/`compile` never touch upstream.
The lifter needs toolchain/py313 (unicorn, capstone, zbic, ...): the script re-runs itself under it when started by another Python.
"""
import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
import threading
import time
from concurrent.futures import ThreadPoolExecutor, FIRST_COMPLETED, wait

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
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


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('cmd', choices=['verify', 'lift', 'compile', 'all'])
    ap.add_argument('--dump', default=DEFAULT_DUMP, help='dump folder holding exefs/ (default: %(default)s)')
    ap.add_argument('--jobs', type=int, default=max(1, (os.cpu_count() or 2) - 1))
    a = ap.parse_args()
    if a.cmd != 'compile' and not a.dump:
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
    log('total %.0f s' % (time.time() - t))


if __name__ == '__main__':
    main()
