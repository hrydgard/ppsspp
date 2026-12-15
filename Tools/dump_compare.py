#!/usr/bin/env python3
# Copyright (c) 2012- PPSSPP Project.

# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, version 2.0 or later versions.

# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License 2.0 for more details.

# A copy of the GPL 2.0 should have been included with the program.
# If not, see http://www.gnu.org/licenses/

# Official git repository and contact information can be found at
# https://github.com/hrydgard/ppsspp and http://www.ppsspp.org/.

"""Check that two PPSSPPHeadless binaries render every GE frame dump in a directory the same.

Frame dumps replay deterministically, so they show a rendering change exactly, where a game run from a savestate
can land on another frame. Each dump is replayed with the baseline binary once and with the new one --runs times;
a dump whose new screenshots differ from each other is reported as nondeterministic (usually a threading race).

With --adb, the dumps replay on an Android device instead, one at a time, with two ppsspp_headless binaries from
the legacy NDK build (see docs/building.md). That's how to check a change to a driver-specific path, like a
workaround for one GPU. A dump that differs is printed as soon as it's found, and --start resumes a long run.

With --refs (a directory of NAME-psp.png, like ppsspp-framedumps/ref), a differing dump also gets the number
of pixels each binary's screenshot differs from the PSP's by, so a change that moves closer to the hardware
shows. That needs Pillow.

Examples:
    python3 Tools/dump_compare.py ~/PSP/dumps old/PPSSPPHeadless build-release/PPSSPPHeadless --runs 2
    python3 Tools/dump_compare.py ../ppsspp-framedumps/dumps base/ppsspp_headless new/ppsspp_headless \\
        --adb SERIAL --graphics gles --extra=--dump-compat --refs ../ppsspp-framedumps/ref --keep diffs
"""

import argparse
import hashlib
import os
import shlex
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEVICE_DIR = '/data/local/tmp/dump_compare'


def find_assets(binary):
    """The assets/ headless will use, or None. Without it there's no compat.ini, and games run without their
    compat flags (Motorstorm took three times as long). Keep in sync with headless_bench.py."""
    # Headless looks next to the executable and up to four directories above it (Headless.cpp).
    for start in {os.path.abspath(binary), os.path.realpath(binary)}:
        d = os.path.dirname(start)
        for _ in range(5):
            assets = os.path.join(d, 'assets')
            if os.path.isdir(os.path.join(assets, 'flash0')):
                return assets if os.path.isfile(os.path.join(assets, 'compat.ini')) else None
            d = os.path.dirname(d)
    if sys.platform.startswith('linux'):
        for assets in ('/usr/local/share/ppsspp/assets', '/usr/local/share/games/ppsspp/assets',
                       '/usr/share/ppsspp/assets', '/usr/share/games/ppsspp/assets'):
            if os.path.isfile(os.path.join(assets, 'compat.ini')):
                return assets
    return None


def md5(path):
    if not os.path.exists(path):
        return 'none'
    return hashlib.md5(open(path, 'rb').read()).hexdigest()


def screenshot(binary, dump, out, graphics, timeout, extra):
    if os.path.exists(out):
        os.remove(out)
    try:
        subprocess.run([binary, '--graphics=' + graphics, '--screenshot-save=' + out] + extra + [dump], capture_output=True, timeout=timeout)
    except subprocess.TimeoutExpired:
        return 'timeout'
    return md5(out)


class Device:
    def __init__(self, serial):
        self.serial = serial

    def adb(self, *args, timeout=None):
        return subprocess.run(['adb', '-s', self.serial] + list(args), capture_output=True, text=True, errors='replace', timeout=timeout)

    def push(self, local, remote):
        r = self.adb('push', local, remote)
        if r.returncode:
            sys.exit('adb push of %s failed, stopping: %s' % (local, r.stderr.strip()))

    def setup(self, baseline, new):
        # Headless looks for assets/ next to the executable.
        self.adb('shell', 'mkdir -p %s/memstick %s/assets' % (DEVICE_DIR, DEVICE_DIR))
        self.push(os.path.join(REPO, 'assets', 'compat.ini'), DEVICE_DIR + '/assets/')
        self.push(os.path.join(REPO, 'assets', 'flash0'), DEVICE_DIR + '/assets/')
        for local, name in ((baseline, 'base'), (new, 'new')):
            self.push(local, '%s/%s' % (DEVICE_DIR, name))
            remote = self.adb('shell', 'chmod 755 %s/%s && md5sum %s/%s' % (DEVICE_DIR, name, DEVICE_DIR, name)).stdout.split()[:1]
            if remote != [md5(local)]:
                sys.exit('%s on the device is not %s' % (name, local))

    def screenshot(self, name, out, graphics, timeout, extra):
        if os.path.exists(out):
            os.remove(out)
        cmd = 'cd %s && rm -f shot.png && ./%s dump.ppdmp --graphics=%s --memstick=%s/memstick --screenshot-save=%s/shot.png %s >/dev/null 2>&1' % (
            DEVICE_DIR, name, graphics, DEVICE_DIR, DEVICE_DIR, ' '.join(shlex.quote(e) for e in extra))
        try:
            self.adb('shell', cmd, timeout=timeout)
        except subprocess.TimeoutExpired:
            self.adb('shell', 'pkill -f %s/%s' % (DEVICE_DIR, name))
            return 'timeout'
        self.adb('pull', DEVICE_DIR + '/shot.png', out)
        return md5(out)


def psp_distance(refs, dump, pngs):
    ref = os.path.join(refs, os.path.splitext(os.path.basename(dump))[0] + '-psp.png')
    if not os.path.exists(ref):
        return ''
    from PIL import Image, ImageChops
    r = Image.open(ref).convert('RGB')
    counts = []
    for p in pngs:
        if not os.path.exists(p):
            counts.append('-')
            continue
        im = Image.open(p).convert('RGB')
        box = (0, 0, min(r.width, im.width), min(r.height, im.height))
        diff = ImageChops.difference(r.crop(box), im.crop(box)).convert('L')
        counts.append(str(sum(v > 8 for v in diff.getdata())))
    return '  pixels off the PSP: base %s new %s' % (counts[0], ' '.join(counts[1:]))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('dumps', help='a directory of .ppdmp (or zipped) frame dumps, searched recursively')
    parser.add_argument('baseline', help='the PPSSPPHeadless to compare against')
    parser.add_argument('new', help='the PPSSPPHeadless to check')
    parser.add_argument('--runs', type=int, default=1, help='replays with the new binary per dump (default 1)')
    parser.add_argument('--only', action='append', default=[], help='only dumps whose path contains this (repeatable)')
    parser.add_argument('--graphics', default='software', help='backend (default software)')
    parser.add_argument('--jobs', type=int, default=4, help='dumps replayed at once (default 4; always 1 with --adb)')
    parser.add_argument('--timeout', type=int, default=120, help='seconds per replay (default 120)')
    parser.add_argument('--keep', help='keep the screenshots of differing dumps in this directory')
    parser.add_argument('--adb', metavar='SERIAL', help='replay on this Android device')
    parser.add_argument('--start', type=int, default=0, help='skip the first N dumps of the sorted list, to resume a run')
    parser.add_argument('--extra', action='append', default=[], help='an option for headless, like --extra=--dump-compat (repeatable)')
    parser.add_argument('--refs', help='a directory of NAME-psp.png references, to compare differing dumps with')
    args = parser.parse_args()
    for b in (args.baseline, args.new):
        if not os.path.isfile(b) or (not args.adb and not os.access(b, os.X_OK)):
            parser.error('not an executable: ' + b)
        if not args.adb and not find_assets(b):
            parser.error('no assets/compat.ini next to %s or above it: headless would run without compat flags. '
                         'Run it from its build directory, or put a link to assets/ next to it.' % b)

    root = os.path.expanduser(args.dumps)
    dumps = []
    for d, _, files in os.walk(root):
        for f in files:
            if f.lower().endswith(('.ppdmp', '.zip')):
                dumps.append(os.path.join(d, f))
    dumps = sorted(d for d in dumps if not args.only or any(o in d for o in args.only))
    work = tempfile.mkdtemp(prefix='dump_compare_')

    device = None
    if args.adb:
        device = Device(args.adb)
        device.setup(args.baseline, args.new)
        args.jobs = 1

    def one(item):
        index, dump = item
        key = hashlib.md5(dump.encode()).hexdigest()[:12]
        base_png = os.path.join(work, key + '_base.png')
        new_pngs = [os.path.join(work, '%s_new%d.png' % (key, i)) for i in range(args.runs)]
        if device:
            if dump.lower().endswith('.zip'):
                return 'SKIP', index, dump, key, 'zip', []
            device.push(dump, DEVICE_DIR + '/dump.ppdmp')
            base = device.screenshot('base', base_png, args.graphics, args.timeout, args.extra)
            news = [device.screenshot('new', p, args.graphics, args.timeout, args.extra) for p in new_pngs]
        else:
            base = screenshot(args.baseline, dump, base_png, args.graphics, args.timeout, args.extra)
            news = [screenshot(args.new, dump, p, args.graphics, args.timeout, args.extra) for p in new_pngs]
        if base in ('none', 'timeout') and all(n == base for n in news):
            status = 'NOSHOT'
        elif all(n == base for n in news):
            status = 'same'
        elif len(set(news)) == 1:
            status = 'DIFF'
        else:
            status = 'NONDET'
        if status != 'same':
            note = psp_distance(args.refs, dump, [base_png] + new_pngs) if args.refs and status in ('DIFF', 'NONDET') else ''
            print('%4d %-6s %s  base %s  new %s%s' % (index, status, os.path.relpath(dump, root), base[:8], ' '.join(n[:8] for n in news), note), flush=True)
            if args.keep:
                os.makedirs(args.keep, exist_ok=True)
                for f in os.listdir(work):
                    if f.startswith(key):
                        os.replace(os.path.join(work, f), os.path.join(args.keep, f.replace(key, os.path.basename(dump))))
        for f in [base_png] + new_pngs:
            if os.path.exists(f):
                os.remove(f)
        if device and index % 50 == 0:
            print('.. %d of %d' % (index, len(dumps)), flush=True)
        return status, index, dump, key, base, news

    todo = list(enumerate(dumps))[args.start:]
    with ThreadPoolExecutor(args.jobs) as ex:
        results = list(ex.map(one, todo))
    differing = [r for r in results if r[0] != 'same']
    print('%d dumps, %d differ' % (len(results), len(differing)))


if __name__ == '__main__':
    main()
