#!/usr/bin/env python3
"""Apply (or --unapply) patches/upstream/NNNN-*.patch on the upstream/ submodule working tree, idempotently.

    python host/scripts/apply_patches.py [--unapply] [--status]
"""
import argparse
import glob
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
UP = os.path.join(ROOT, 'upstream')
PATCHES = os.path.join(ROOT, 'patches', 'upstream')


def git(*args):
    return subprocess.run(['git', '-C', UP, *args], capture_output=True, text=True).returncode


def apply_all(unapply=False, status=False):
    files = sorted(glob.glob(os.path.join(PATCHES, '[0-9][0-9][0-9][0-9]-*.patch')))
    if unapply:
        files.reverse()
    for p in files:
        name = os.path.basename(p)
        applied = git('apply', '--reverse', '--check', p) == 0
        if status:
            print('%s: %s' % (name, 'applied' if applied else 'not applied'))
        elif unapply:
            if applied:
                if git('apply', '--reverse', p):
                    sys.exit('apply_patches: cannot unapply ' + name)
                print('unapplied ' + name)
        elif applied:
            print('already applied ' + name)
        else:
            if git('apply', '--check', p):
                sys.exit('apply_patches: %s does not apply to upstream/' % name)
            if git('apply', p):
                sys.exit('apply_patches: failed to apply ' + name)
            print('applied ' + name)
    return 0


if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('--unapply', action='store_true')
    ap.add_argument('--status', action='store_true')
    a = ap.parse_args()
    sys.exit(apply_all(a.unapply, a.status))
