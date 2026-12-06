"""Packs a RomFS folder into one .nup package file, so the PS4 gets one large file instead of ~250k small ones (copying small files
to a USB stick or over FTP is very slow). The runtime serves the RomFS straight from the package, nothing is unpacked
(upstream runtime/src/loader/nup.cpp, nxrt/nup.h). Files are stored, never compressed: the reader refuses compressed entries.

    python host/scripts/pack_nup.py --romfs <dump>/romfs --out out/data/fefw.nup [--version 131072]
    python host/scripts/pack_nup.py --check out/data/fefw.nup --romfs <dump>/romfs     # re-reads the table, compares sizes and a sample

Layout, as the upstream reader parses it (format 1 of github.com/a55uka/nup):
  superblock 0x80   "NUP\\x01", u64 toc_offset @0x08, u64 toc_size @0x10, u64 file_size @0x40, u32 feature flags @0x4C = 0
  file data         from 0x1000, each file 16-byte aligned, in file-record order
  TOC               "TOC\\x01", u32 packages @4, u64 dirs @8, u64 files @0x10, u64 pool_offset @0x18, u64 pool_size @0x20 (header 0x30),
                    package records 0x40 (exefs dir @0x0C, romfs dir @0x10, version @0x14, kind @0x18: 0 base, 1 update),
                    dir records 0x18 (name offset, name length, first child, child count, parent), file records 0x50 (name offset,
                    name length, size @8, offset @0x10, stored size @0x18, codec @0x40 = 0 stored), the u32 children array (an id below
                    the dir count is a dir, else dirs + file index), then the UTF-8 string pool. All offsets in the TOC are TOC-relative,
                    the file data offsets are absolute.
Writes go to <out>.part and are renamed at the end, so an interrupted run never leaves a package that looks complete.
"""
import argparse
import os
import random
import struct
import sys
import time

NO_DIR = 0xFFFFFFFF
DATA_START = 0x1000
BUF = 8 << 20


def log(*a):
    print(time.strftime('%H:%M:%S'), *a, flush=True)


def scan(root):
    """Breadth-first list of dirs [(rel_path, name, parent, [child entries])] and files [(rel_path, name, size)], names byte-sorted."""
    dirs = [['', '', NO_DIR, []]]
    files = []
    i = 0
    while i < len(dirs):
        rel = dirs[i][0]
        with os.scandir(os.path.join(root, rel) if rel else root) as it:
            ents = sorted(it, key=lambda e: e.name.encode('utf-8'))
        for e in ents:
            r = rel + '/' + e.name if rel else e.name
            if e.is_dir(follow_symlinks=False):
                dirs[i][3].append(('d', len(dirs)))
                dirs.append([r, e.name, i, []])
            elif e.is_file(follow_symlinks=False):
                dirs[i][3].append(('f', len(files)))
                files.append((r, e.name, e.stat().st_size))
        i += 1
    return dirs, files


def build_toc(dirs, files, offsets, version, kind):
    pool, pool_at = bytearray(), {}

    def name(s):
        b = s.encode('utf-8')
        if b not in pool_at:
            pool_at[b] = len(pool)
            pool.extend(b)
        return pool_at[b], len(b)

    nd, nf = len(dirs), len(files)
    children, drec = [], bytearray()
    for rel, nm, parent, kids in dirs:
        off, ln = name(nm) if nm else (0, 0)
        drec += struct.pack('<IIIII4x', off, ln, len(children), len(kids), parent)
        children += [k if t == 'd' else nd + k for t, k in kids]
    frec = bytearray()
    for (rel, nm, size), off in zip(files, offsets):
        o, ln = name(nm)
        frec += struct.pack('<IIQQQ', o, ln, size, off, size) + bytes(0x50 - 0x20)    # codec @0x40 = 0 (stored)
    pkg = struct.pack('<12xIII', NO_DIR, 0, version) + bytes([kind]) + bytes(0x40 - 0x19)
    pool_off = 0x30 + len(pkg) + len(drec) + len(frec) + 4 * len(children)
    head = b'TOC\x01' + struct.pack('<IQQQQ', 1, nd, nf, pool_off, len(pool)) + bytes(0x30 - 0x28)
    return head + pkg + bytes(drec) + bytes(frec) + struct.pack('<%dI' % len(children), *children) + bytes(pool)


def pack(romfs, out, version, kind):
    t0 = time.time()
    log('scanning', romfs)
    dirs, files = scan(romfs)
    total = sum(f[2] for f in files)
    log('%d files in %d folders, %.2f GiB' % (len(files), len(dirs), total / 2**30))
    offsets, at = [], DATA_START
    for _r, _n, size in files:
        offsets.append(at)
        at = (at + size + 15) & ~15
    toc_off = (at + 0xFFF) & ~0xFFF
    toc = build_toc(dirs, files, offsets, version, kind)
    file_size = toc_off + len(toc)
    part = out + '.part'
    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    done, last = 0, time.time()
    with open(part, 'wb') as o:
        o.write(bytes(DATA_START))
        for (rel, _n, size), off in zip(files, offsets):
            o.seek(off)
            with open(os.path.join(romfs, rel), 'rb') as f:
                left = size
                while left:
                    b = f.read(min(BUF, left))
                    if not b:
                        sys.exit('pack: %s shrank while packing' % rel)
                    o.write(b)
                    left -= len(b)
            done += size
            if time.time() - last > 10:
                last = time.time()
                rate = done / max(last - t0, 1e-3)
                log('%5.1f%%  %.2f / %.2f GiB  %.0f MiB/s  ~%d min left' % (100 * done / max(total, 1), done / 2**30, total / 2**30,
                                                                            rate / 2**20, (total - done) / max(rate, 1) / 60))
        o.seek(toc_off)
        o.write(toc)
        o.truncate(file_size)
        o.seek(0)
        o.write(b'NUP\x01' + bytes(4) + struct.pack('<QQ', toc_off, len(toc)) + bytes(0x40 - 0x18) + struct.pack('<Q', file_size)
                + bytes(0x80 - 0x48))
    os.replace(part, out)
    log('wrote %s: %.2f GiB in %d s' % (out, file_size / 2**30, time.time() - t0))


def read_back(path):
    """The reader's view (mirrors upstream nup.cpp): {romfs path: (size, offset)}."""
    with open(path, 'rb') as f:
        sb = f.read(0x80)
        assert sb[:4] == b'NUP\x01', 'bad magic'
        toc_off, toc_size = struct.unpack_from('<QQ', sb, 8)
        assert struct.unpack_from('<Q', sb, 0x40)[0] == os.path.getsize(path), 'size mismatch'
        assert struct.unpack_from('<I', sb, 0x4C)[0] == 0
        f.seek(toc_off)
        t = f.read(toc_size)
    assert t[:4] == b'TOC\x01'
    pkgs, nd, nf, pool_at, pool_n = struct.unpack_from('<IQQQQ', t, 4)
    dir_at = 0x30 + 0x40 * pkgs
    file_at = dir_at + 0x18 * nd
    child_at = file_at + 0x50 * nf
    rom = struct.unpack_from('<I', t, 0x30 + 0x10)[0]

    def nm(rec):
        o, ln = struct.unpack_from('<II', t, rec)
        return t[pool_at + o:pool_at + o + ln].decode('utf-8')

    out = {}

    def walk(d, prefix):
        first, count = struct.unpack_from('<II', t, dir_at + 0x18 * d + 8)
        for s in range(first, first + count):
            i = struct.unpack_from('<I', t, child_at + 4 * s)[0]
            if i < nd:
                walk(i, prefix + nm(dir_at + 0x18 * i) + '/')
            else:
                fr = file_at + 0x50 * (i - nd)
                size, off, stored = struct.unpack_from('<QQQ', t, fr + 8)
                assert t[fr + 0x40] == 0 and stored == size
                out[prefix + nm(fr)] = (size, off)

    walk(rom, '')
    return out


def check(path, romfs, sample=300):
    got = read_back(path)
    _dirs, files = scan(romfs)
    want = {r: s for r, _n, s in files}
    assert set(got) == set(want), 'file lists differ: %d in package, %d in folder' % (len(got), len(want))
    bad = [r for r in want if got[r][0] != want[r]]
    assert not bad, 'size differs: %s' % bad[:5]
    pick = random.Random(1).sample(sorted(want), min(sample, len(want)))
    with open(path, 'rb') as f:
        for r in pick:
            size, off = got[r]
            f.seek(off)
            with open(os.path.join(romfs, r), 'rb') as g:
                assert f.read(size) == g.read(), 'content differs: ' + r
    log('check ok: %d files, %d compared byte for byte' % (len(got), len(pick)))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--romfs', required=True, help='the RomFS folder (read only)')
    ap.add_argument('--out', help='package to write')
    ap.add_argument('--check', help='verify an existing package against --romfs')
    ap.add_argument('--version', type=int, default=131072, help='update version recorded in the package (default 131072)')
    a = ap.parse_args()
    if a.check:
        check(a.check, a.romfs)
    elif a.out:
        pack(a.romfs, a.out, a.version, 1 if a.version else 0)
        check(a.out, a.romfs)
    else:
        ap.error('give --out or --check')


if __name__ == '__main__':
    main()
