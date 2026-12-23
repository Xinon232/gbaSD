#!/usr/bin/env python3
"""Folders renamed on the EverDrive GBA Pro: the real driver (rom.c) on mGBA
with the cart's model. Needs devkitARM (DEVKITARM), libmgba, mtools, dosfstools.
Usage: tests/pro_rename/test.py [WORKDIR]
1. A folder with subfolders, empty folders, long and accented names: the same
   tree under the new name, every byte.
2. Only capitals changed; into another folder; the new name taken; into
   itself; a path too long; a write-protected file: refused, nothing changed.
3. Every step fails once, or from there on: an error, or done; no file lost.
   A step that fails once: the old folder is whole again.
4. The power goes at every step: every file whole in one folder or the other.
5. A nearly full card: room for the largest file only is enough; less: all as
   before."""
import os
import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
W = Path(sys.argv[1] if len(sys.argv) > 1 else tempfile.mkdtemp(prefix='pro-rename-')).resolve()
W.mkdir(parents=True, exist_ok=True)
A = Path(os.environ.get('DEVKITARM', '/opt/devkitpro/devkitARM')) / 'bin'
ENV = dict(os.environ, MTOOLS_SKIP_CHECK='1', LC_ALL='C.UTF-8')
bad = 0


def sh(*a, **k):
    return subprocess.run([str(x) for x in a], check=True, capture_output=True, text=True, cwd=ROOT, env=ENV, **k).stdout


def check(name, ok, info=''):
    global bad
    bad += not ok
    print('ok  ' if ok else 'FAIL', name, info if not ok else '', flush=True)


def build():
    sh(A / 'arm-none-eabi-gcc', *'-mthumb -mthumb-interwork -mcpu=arm7tdmi -Os -std=gnu11 -Wall -Wextra'.split(),
       '-DGBASD_EVERDRIVE_PRO=1', '-DGBASD_PRO_MOVE_FN=moved', '-DGBASD_FFCONF="ffconf_example.h"', '-Iinclude', '-Ifatfs',
       '-specs=gba.specs', '-o', W / 't.elf', HERE / 'rom.c', *sorted((ROOT / 'src').glob('*.c')),
       'fatfs/ff.c', 'fatfs/ffunicode.c', 'fatfs/diskio.c', '-x', 'assembler-with-cpp', *sorted((ROOT / 'src').glob('*.s')))
    sh(A / 'arm-none-eabi-objcopy', '-O', 'binary', W / 't.elf', W / 't.gba')
    sh('cc', '-O2', '-w', '-o', W / 'runner', HERE / 'runner.c', '-lmgba')
    return next(l.split()[0] for l in sh(A / 'arm-none-eabi-nm', W / 't.elf').splitlines() if l.endswith(' box'))


def data(n, k):
    return bytes((i * 7 + k * 31 + (i >> 8)) & 255 for i in range(n))


TREE = {'song 1.mp3': data(70000, 1), 'Ärger & Café.mp3': data(33000, 2), 'empty.txt': b'',
        'CD 1/a long name with many letters, 01.gb3': data(40000, 3), 'CD 1/02.gb3': data(512, 4),
        'CD 1/Scans/deep/x.bin': data(1, 5), 'CD 2/01.gb3': data(32768, 6), 'last.mp3': data(100, 7)}
EMPTY = ['nothing here', 'CD 2/none']


def card(name, tree=TREE, size=16, top='Music/Old', fill=None, more={}):
    img, d = W / f'{name}.img', W / f'{name}.src'
    shutil.rmtree(d, ignore_errors=True)
    img.unlink(missing_ok=True)
    for p, b in {**{f'{top}/{p}': b for p, b in tree.items()}, **more}.items():
        (d / p).parent.mkdir(parents=True, exist_ok=True)
        (d / p).write_bytes(b)
    for p in EMPTY:
        (d / top / p).mkdir(parents=True, exist_ok=True)
    with open(img, 'wb') as f:
        f.truncate(size << 20)
    sh('mkfs.fat', '-F', '16', '-s', '4', img)
    for p in sorted(d.iterdir()):
        sh('mcopy', '-s', '-i', img, p, '::/')
    if fill is not None:             # so many bytes stay free
        free = int(''.join(c for c in next(l for l in sh('mdir', '-i', img, '::/').splitlines() if 'free' in l) if c.isdigit()))
        (d.with_suffix('.fill')).write_bytes(bytes(free - fill))
        sh('mcopy', '-i', img, d.with_suffix('.fill'), '::/fill.bin')
    return img


def rename(img, a, b, box, **env):
    job = img.with_suffix('.job')
    job.write_text(f'{a}\n{b}\n')
    sh('mcopy', '-o', '-i', img, job, '::/job.txt')
    p = subprocess.run([str(W / 'runner'), str(W / 't.gba'), box], capture_output=True, text=True,
                       env=dict(ENV, SD_IMAGE=str(img), SD_ALLOW_INDEX_WRITES='1', **{k: str(v) for k, v in env.items()}))
    if p.returncode == 77:
        return 'cut'
    assert p.returncode == 0, (p.returncode, p.stderr[-300:])
    return [int(x) for x in p.stdout.split()]


def tree(img, top):
    """Files and folders below top; None: not there."""
    d = img.with_suffix('.out')
    shutil.rmtree(d, ignore_errors=True)
    d.mkdir()
    p = subprocess.run(['mcopy', '-s', '-n', '-i', str(img), f'::/{top}', str(d)], env=ENV, capture_output=True)
    r = d / Path(top).name
    if p.returncode or not r.is_dir():
        return None
    return {str(x.relative_to(r)): x.read_bytes() if x.is_file() else None for x in r.rglob('*')}


def names(img, folder):
    return sh('mdir', '-b', '-i', img, f'::/{folder}')


def lost(img, a, b):
    """Files of TREE that are whole in neither folder."""
    x, y = tree(img, a) or {}, tree(img, b) or {}
    return [p for p, d in TREE.items() if x.get(p) != d and y.get(p) != d]


def main():
    box = build()
    want = None

    img = card('plain')
    want = tree(img, 'Music/Old')
    assert len(want) == len(TREE) + len(EMPTY) + 4, sorted(want)
    r = rename(img, '/Music/Old', '/Music/Ünew name', box)
    check('a folder with subfolders: the same tree under the new name', r[0] == 0 and tree(img, 'Music/Ünew name') == want
          and tree(img, 'Music/Old') is None, r)
    check('the progress counts the files', r[1:] == [len(TREE) - 1, len(TREE)], r)
    steps = 2 * len(TREE) + 2 * (len(want) - len(TREE) + 1)

    r = rename(card('caps'), '/Music/Old', '/Music/OLD', box)
    img = W / 'caps.img'
    check('only capitals changed', r[0] == 0 and '/Music/OLD' in names(img, 'Music') and tree(img, 'Music/OLD') == want, r)
    img = card('move', more={'Other/x.txt': b'x'})
    r = rename(img, '/Music/Old', '/Other/New', box)
    check('into another folder', r[0] == 0 and tree(img, 'Other/New') == want and tree(img, 'Music/Old') is None, r)

    img = card('taken', more={'Music/New/x.txt': b'x', 'Music/File': b'f'})
    for b, code in (('/Music/New', 8), ('/Music/File', 8), ('/Music/Old/In', 6), ('/Music/' + 'n' * 215, 6)):
        r = rename(img, '/Music/Old', b, box)
        check(f'refused, nothing changed: {b[:20]}', r[0] == code and tree(img, 'Music/Old') == want
              and tree(img, 'Music/New') == {'x.txt': b'x'}, r)
    sh('mattrib', '+r', '-i', img, '::/Music/Old/CD 1/02.gb3')
    r = rename(img, '/Music/Old', '/Music/N2', box)
    check('a write-protected file: refused, nothing changed', r[0] == 10 and tree(img, 'Music/Old') == want
          and tree(img, 'Music/N2') is None, r)

    many = {f'track {i:03}.mp3': data(600 + i, i) for i in range(300)}
    img = card('many', tree=many)
    w300 = tree(img, 'Music/Old')
    r = rename(img, '/Music/Old', '/Music/New', box)
    check('300 files', r[0] == 0 and tree(img, 'Music/New') == w300 and tree(img, 'Music/Old') is None, r)

    base = card('base')

    def one(kind, k):
        img = W / f'{kind}{k}.img'
        shutil.copy(base, img)
        env = {'once': {'EDPRO_FAIL_CHANGE': k}, 'on': {'EDPRO_FAIL_CHANGE': k, 'EDPRO_FAIL_COUNT': 100000},
               'cut': {'EDPRO_CUT': k}}[kind]
        r = rename(img, '/Music/Old', '/Music/New', box, **env)
        gone = lost(img, 'Music/Old', 'Music/New')
        old, new = tree(img, 'Music/Old'), tree(img, 'Music/New')
        img.unlink()
        shutil.rmtree(img.with_suffix('.out'))
        return kind, k, r, gone, old, new

    with ThreadPoolExecutor(4) as ex:
        res = list(ex.map(lambda x: one(*x), [(kind, k) for kind in ('once', 'on', 'cut') for k in range(1, steps + 2)]))
    for kind, what in (('once', 'a step fails'), ('on', 'nothing works any more'), ('cut', 'the power goes')):
        R = [x for x in res if x[0] == kind]
        check(f'{what}, at each of {steps} steps: no file lost', not any(x[3] for x in R), [x[:4] for x in R if x[3]][:3])
        check(f'  (the last step was reached: {what})', R[-1][2] != 'cut' and R[-1][2][0] == 0, R[-1][2])
    R = [x for x in res if x[0] == 'once']
    check('a step fails: the old folder whole, or the new one', all(want in (x[4], x[5]) for x in R),
          [x[:3] for x in R if want not in (x[4], x[5])][:5])
    check('  an error is told whenever the old one stays', all(x[2][0] or x[5] == want for x in R))

    for room, ok in ((80000, True), (60000, False)):
        img = card(f'full{room}', fill=room)
        r = rename(img, '/Music/Old', '/Music/New', box)
        new, old = tree(img, 'Music/New'), tree(img, 'Music/Old')
        check(f'{room} bytes free, the largest file 70000: ' + ('renamed' if ok else 'an error, all as before'),
              (r[0] == 0 and new == want and old is None) if ok else (r[0] != 0 and old == want and new is None), r)
    print('all passed' if not bad else f'{bad} failed')
    return bad != 0


sys.exit(main())
