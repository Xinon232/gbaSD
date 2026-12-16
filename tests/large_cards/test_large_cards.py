#!/usr/bin/env python3
"""gbaSD's large-card test (see docs/large-cards.md). On every standard card of
card.py (exFAT 64 GiB .. 2 TiB - 8 MiB with 128 KiB clusters and with the SD
Association's 256 / 512 KiB, FAT32 32 GiB and 2 TiB - 8 MiB), made with
card.py's standard tree at the far end and the filler kept (so new data
goes near the end too):

  1. card.py check: SD layout, fsck, the files at the end, read without FatFs;
     the image takes no more disk space than its metadata;
  2. host: card_check.c through FatFs, gbaSD's diskio.c and the real
     SuperCard driver on a scripted SDHC/SDXC card (host_card.c), in the
     FatFs configurations off and on (ffbuild.py) and, on FAT32 cards, with
     FF_FS_EXFAT 0; the CSD block count must be the card's;
  3. emulator (needs libmgba-dev and devkitARM; else SKIP): rom_main.c (cart_io,
     the three drivers, FatFs) on mGBA with the SuperCard, EZ-Flash Omega
     (also with the kernel's in-game IRQ hook) and EverDrive models;
     once, the SuperCard model of gbaSD 9cc52f8 must fail the CSD check
     (it reported 4 GiB for every SDHC card);
card_check.c makes the first allocation after the mount (after
gbasd_alloc_hint(&fs, "/LARGE"), fatfs/alloc_hint.c) and reports what it read;
on exFAT, with the hint, at most FIRST_MAX sectors (hint + allocation). The
host also runs R0.15's search (GBASD_FF_FAST_EXFAT_FREE 0) and the fast one
without the hint (window only, 8-sector buffer) for the table printed at the end.
After every run: RESULT PASS, reads and writes reached the last 1 % of the
card, fsck clean, the new file read back without FatFs, /LARGE/DEL.BIN gone.

  python3 tests/large_cards/test_large_cards.py [--quick] [--no-emu] [--timing] [--only NAME,...] [--keep DIR]
    --quick   exfat-64g, exfat-2t-sda, fat32-32g, fat32-2t only
    --timing  also ROMs with R0.15's free-cluster search, with the fast one
              without gbasd_alloc_hint (window only; 8-sector buffer in EWRAM),
              and with GBASD_FF_MULTI_BUF 4 / 8 / 32 (folder clearing), on the
              SuperCard, Omega and EverDrive models (exFAT)
    --keep    leave the cards (after the runs) in DIR
Env LARGE_CARDS_TMP: where the sparse cards go (default: the system's temp
folder; needs sparse files and about 1 GiB free)."""
from pathlib import Path
import os, shutil, subprocess, sys, tempfile, time

HERE = Path(__file__).resolve().parent
R = HERE.parents[1]
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(R / 'tests' / 'fatfs'))
import card  # noqa: E402
import ffbuild  # noqa: E402

QUICK = ('exfat-64g', 'exfat-2t-sda', 'fat32-32g', 'fat32-2t')
DEVKITARM = os.environ.get('DEVKITARM', '/opt/devkitpro/devkitARM')
GBAFIX = Path(os.environ.get('DEVKITPRO', '/opt/devkitpro')) / 'tools' / 'bin' / 'gbafix'
MOVED = '/LARGE/SUB/Written near the end.txt'
EMU_MODELS = {'supercard': ([], {'SDHC': '1'}), 'omega': (['-DEZFO_MODEL'], {}),
              'omega-irq-hook': (['-DEZFO_MODEL'], {'EZFO_IRQ_HOOK': '1'}), 'omega-blue': (['-DEZFO_MODEL'], {'EZFO_BLUE': '1'}), 'everdrive': (['-DEDGBA_MODEL'], {'SDHC': '1'})}
# --timing: ROMs with R0.15's search and with the fast search without the hint,
# on these models and exFAT cards (the default ROM: fast search with the hint)
EWRAM_BUF = '-DGBASD_FF_MULTI_BUF_ATTR=__attribute__((section(".sbss")))'
TIMING_ROMS = {'r015': ['-DGBASD_FF_FAST_EXFAT_FREE=0', '-DCARD_CHECK_HINT=0'], 'fast-nohint': ['-DCARD_CHECK_HINT=0'],
               'fast-nohint-buf8': ['-DCARD_CHECK_HINT=0', '-DGBASD_FF_MULTI_BUF=8', EWRAM_BUF],
               'buf4': ['-DGBASD_FF_MULTI_BUF=4', EWRAM_BUF], 'buf8': ['-DGBASD_FF_MULTI_BUF=8', EWRAM_BUF], 'buf32': ['-DGBASD_FF_MULTI_BUF=32', EWRAM_BUF]}
TIMING_MODELS = ('supercard', 'omega', 'everdrive')
failures = []


def fail(what):
    print(f'   FAIL {what}', flush=True)
    failures.append(what)


def new_byte(i):
    return (i * 29 + (i >> 11) * 3 + 1) & 255


def parse(out):
    d = {'ls': [], 'lba': {}}
    for line in out.splitlines():
        w = line.split()
        if not w:
            continue
        if w[0] == 'lba':
            d['lba'][line[4:].rsplit(' ', 1)[0]] = int(w[-1])
        elif w[0] == 'ls':
            d['ls'].append(line[3:])
        elif w[0] == 'RESULT':
            d['result'] = line
        elif w[0] in ('init', 'host', 'model', 'csd', 'mount', 'hint', 'first', 'mkdir'):
            d.setdefault(w[0], {}).update(x.split('=', 1) for x in w[1:] if '=' in x)
    return d


def judge(label, img, out, writes_key, extra=()):
    """Checks one run's output and the card after it."""
    d = parse(out)
    sectors = os.path.getsize(img) // 512
    near = int(sectors * 0.99)
    ok = True

    def bad(what):
        nonlocal ok
        ok = False
        fail(f'{label}: {what}')
    if d.get('result') != 'RESULT PASS':
        bad(d.get('result', 'no RESULT line') + '\n' + out[-3000:])
        return
    for k, v in extra:
        if k(d) != v:
            bad(f'{v!r} expected, got {k(d)!r}')
    if int(d[writes_key[0]][writes_key[1]]) < near:
        bad(f'highest LBA {d[writes_key[0]][writes_key[1]]} not in the last 1 % of {sectors}')
    if d['lba'].get(MOVED, 0) < near:
        bad(f'new file at LBA {d["lba"].get(MOVED)}, not near the end')
    if card.fsck(img, quiet=True):
        bad('fsck after the run')
        card.fsck(img)
    clsize = int(d['mount']['cluster'])
    want = bytes(new_byte(i) for i in range(2 * clsize + 1234))
    if card.read_independent(img, MOVED) != want:
        bad('new file differs when read without FatFs')
    if card.read_independent(img, '/LARGE/DEL.BIN') is not None:
        bad('/LARGE/DEL.BIN still there')
    if card.read_independent(img, '/LARGE/HELLO.TXT') != card.HELLO:
        bad('/LARGE/HELLO.TXT differs after the run')
    if ok:
        print(f'   ok {label}', flush=True)


# Host builds: the configurations judged (FatFs off / on / FAT only, gbaSD's defaults:
# fast free-cluster search, card_check calls gbasd_alloc_hint) and, for the
# first-allocation numbers, R0.15's search (GBASD_FF_FAST_EXFAT_FREE 0) and the
# fast search without the hint, with the window only and with an 8-sector buffer.
HOST_CFGS = {'off': ('off', []), 'on': ('on', []), 'fat-only': ('off', []),
             'r015': ('off', ['-DGBASD_FF_FAST_EXFAT_FREE=0', '-DCARD_CHECK_HINT=0']),
             'r015-hint': ('off', ['-DGBASD_FF_FAST_EXFAT_FREE=0']),
             'fast-nohint': ('off', ['-DCARD_CHECK_HINT=0']),
             'fast-nohint-buf8': ('off', ['-DCARD_CHECK_HINT=0', '-DGBASD_FF_MULTI_BUF=8']),
             'fast-hint-buf8': ('off', ['-DGBASD_FF_MULTI_BUF=8']),
             'small-clusters': ('off', ['-DGBASD_FF_BIG_CLUSTERS=0'])}
FIRST_CFGS = ('r015', 'r015-hint', 'fast-nohint', 'fast-nohint-buf8', 'off', 'fast-hint-buf8')
BIG = 32 * card.MiB   # clusters of this size: FatFs with GBASD_FF_BIG_CLUSTERS 0 must refuse the card
FIRST_MAX = 300   # sectors the first allocation after a mount may read with the hint (exFAT)


def build_host(t):
    """host_card per configuration (HOST_CFGS): {name: exe}."""
    s = (R / 'src' / 'supercard_driver.c').read_text()
    a = s.index('void write_supercard_mode(')
    b = s.index('void set_supercard_mode(', a)
    drv = Path(t) / 'supercard_host.c'
    drv.write_text(s[:a] + 'void write_supercard_mode(uint16_t m){(void)m;}\n' + s[b:])
    exes = {}
    for cfg, (base, defs) in HOST_CFGS.items():
        conf = ffbuild.make_conf(Path(t) / cfg, base, mkfs=False)
        if cfg == 'fat-only':
            h = conf / 'ffconf.h'
            h.write_text(ffbuild.sub(h.read_text(), 'FF_FS_EXFAT', 0))
        exe = Path(t) / f'host_card-{cfg}'
        cmd = ['gcc', '-std=gnu11', '-O1', '-g', *ffbuild.SAN, '-fwrapv', '-DSDDRV_TIMEOUT_MULT=4096', *defs, f'-I{R / "include"}',
               f'-I{R / "fatfs"}', f'-I{conf}', f'-I{HERE}', str(drv), str(R / 'src' / 'crc.c'), str(R / 'fatfs' / 'diskio.c'),
               str(R / 'fatfs' / 'ff.c'), str(R / 'fatfs' / 'ffunicode.c'), str(R / 'fatfs' / 'alloc_hint.c'),
               str(HERE / 'card_check.c'), str(HERE / 'host_card.c'), '-o', str(exe)]
        p = subprocess.run(cmd, capture_output=True, text=True)
        if p.returncode:
            sys.exit(f'build failed: {" ".join(cmd)}\n{p.stdout}{p.stderr}')
        exes[cfg] = exe
    return exes


def build_rom(t, name='rom', defs=()):
    """The GBA ROM (gbaSD's default configuration: Thumb, ROM; FatFs off; defs: -D options), or None."""
    cc = Path(DEVKITARM) / 'bin' / 'arm-none-eabi-gcc'
    if not cc.exists() or not GBAFIX.exists():
        return None
    t = Path(t) / name
    t.mkdir(parents=True, exist_ok=True)
    conf = ffbuild.make_conf(t / 'rom-conf', 'off', mkfs=False)
    flags = ['-mcpu=arm7tdmi', '-mthumb-interwork', '-mthumb', '-O2', '-std=gnu11', '-Wall', '-Wextra', '-Werror', *defs,
             f'-I{R / "include"}', f'-I{R / "fatfs"}', f'-I{conf}', f'-I{HERE}']
    objs = []
    for s in sorted((R / 'src').glob('*.s')):
        o = t / f'{s.name}.o'
        subprocess.run([str(cc), *flags, '-x', 'assembler-with-cpp', '-c', str(s), '-o', str(o)], check=True)
        objs.append(str(o))
    srcs = [*sorted((R / 'src').glob('*.c')), R / 'fatfs' / 'ff.c', R / 'fatfs' / 'ffunicode.c', R / 'fatfs' / 'diskio.c',
            R / 'fatfs' / 'alloc_hint.c', HERE / 'card_check.c', HERE / 'rom_main.c']
    elf, rom = t / 'large_cards.elf', t / 'large_cards.gba'
    p = subprocess.run([str(cc), *flags, '-specs=gba.specs', '-Wl,--wrap=cart_read,--wrap=cart_write', *map(str, srcs), *objs, '-o', str(elf)], capture_output=True, text=True)
    if p.returncode:
        sys.exit(f'ROM build failed:\n{p.stdout}{p.stderr}')
    subprocess.run([str(Path(DEVKITARM) / 'bin' / 'arm-none-eabi-objcopy'), '-O', 'binary', str(elf), str(rom)], check=True)
    subprocess.run([str(GBAFIX), str(rom), '-tLARGECARD'], check=True, capture_output=True)
    return rom


def build_runner(t, name, defines, model_dir=None):
    exe = Path(t) / f'emu_runner-{name}'
    src = HERE / 'emu_runner.c'
    if model_dir:   # a copy of the runner next to another tests/models
        (Path(model_dir) / 'large_cards').mkdir(parents=True, exist_ok=True)
        src = Path(model_dir) / 'large_cards' / 'emu_runner.c'
        shutil.copy(HERE / 'emu_runner.c', src)
    p = subprocess.run(['cc', '-O2', *defines, str(src), '-lmgba', '-o', str(exe)], capture_output=True, text=True)
    if p.returncode:
        sys.exit(f'runner build failed:\n{p.stdout}{p.stderr}')
    return exe


def report(first, emu_ms, mkdirs):
    """The first allocation after a mount, per card: sectors read (hint + allocation) and read calls;
    a new folder: sectors written (write calls)."""
    if first:
        print('First allocation after a mount (host, filler kept): sectors read by gbasd_alloc_hint + by the allocation, '
              '(disk_read calls)')
        print('   ' + f'{"card":15s}' + ''.join(f'{c:>20s}' for c in FIRST_CFGS))
        for name, row in first.items():
            print('   ' + f'{name:15s}' + ''.join(f'{(f"{row[c][0]}+{row[c][1]} ({row[c][2]})" if c in row else "-"):>20s}'
                                                  for c in FIRST_CFGS))
    if mkdirs:
        print('New folder (host): sectors written (disk_write calls), window only / GBASD_FF_MULTI_BUF 8')
        for name, row in mkdirs.items():
            print(f'   {name:15s} ' + ' / '.join(f'{row[c][0]} ({row[c][1]})' for c in ('off', 'fast-hint-buf8') if c in row))
    if emu_ms:
        print('Emulator: ms in gbasd_alloc_hint + the first allocation; ms for a new folder')
        for name, row in emu_ms.items():
            print(f'   {name:15s} ' + ', '.join(f'{m} {r}: {h}+{f} ms, mkdir {k} ms' for (m, r), (h, f, k) in sorted(row.items())))


def have_mgba():
    with tempfile.TemporaryDirectory() as t:
        c = Path(t) / 'c.c'
        c.write_text('#include <mgba/core/core.h>\nint main(void){return mCoreFind(0)!=0;}\n')
        return subprocess.run(['cc', str(c), '-lmgba', '-o', str(Path(t) / 'c')], capture_output=True).returncode == 0


def main():
    a = sys.argv[1:]
    missing = [x for x in ('gcc', 'mkfs.exfat', 'fsck.exfat', 'mkfs.fat', 'fsck.fat') if not shutil.which(x)]
    if missing:
        print(f'SKIP: large-card test needs {", ".join(missing)}')
        return
    names = list(QUICK) if '--quick' in a else list(card.STANDARD)
    if '--only' in a:
        names = a[a.index('--only') + 1].split(',')
    keep = a[a.index('--keep') + 1] if '--keep' in a else None
    emu = '--no-emu' not in a
    t0 = time.time()
    with tempfile.TemporaryDirectory(dir=os.environ.get('LARGE_CARDS_TMP')) as t:
        t = Path(t)
        os.environ.setdefault('LARGE_CARDS_BUILD', str(t / 'build'))
        hosts = build_host(t)
        rom = runners = None
        first, emu_ms, roms, mkdirs = {}, {}, {}, {}
        if emu:
            rom = build_rom(t)
            roms['default'] = rom
            if '--timing' in a and rom:
                roms.update({n: build_rom(t, n, d) for n, d in TIMING_ROMS.items()})
            if rom is None or not have_mgba():
                print('SKIP: emulator part (needs devkitARM and libmgba-dev)')
                rom = None
            else:
                runners = {m: build_runner(t, m, d) for m, (d, _) in EMU_MODELS.items()}
        base_dir, run_img = t / 'cards', t / 'run.img'
        base_dir.mkdir()
        for name in names:
            base = card.make(base_dir / f'{name}.img', standard=True, end=True, keep_fill=True, quiet=True, **card.STANDARD[name])
            sectors = os.path.getsize(base) // 512
            i = card.info(base)
            used = card.disk_bytes(base)
            fat_bytes = 2 * 4 * i['clusters'] if i['fs'] == 'fat32' else 4 * i['clusters']
            print(f'== {name}: {os.path.getsize(base)} bytes, {i["fs"]}, cluster {i["cluster"]}, '
                  f'{used // 1024} KiB on disk', flush=True)
            bad = card.check(base)
            for b in bad:
                fail(f'{name}: {b}')
            if not bad:
                print(f'   ok {name}: card.py check', flush=True)
            if used > fat_bytes + 16 * card.MiB + 4 * i['cluster']:   # (+ the folders' zeroed clusters)
                fail(f'{name}: {used} bytes on disk, more than its FAT / bitmap')
            cfgs = ['off', 'on'] + (['fat-only'] if i['fs'] == 'fat32' else []) + [c for c in FIRST_CFGS if c not in ('off', 'on')]
            cfgs.append('small-clusters')
            for cfg in cfgs:
                if run_img.exists():
                    run_img.unlink()
                card.copy_sparse(base, run_img)
                p = subprocess.run([str(hosts[cfg]), str(run_img)], capture_output=True, text=True)
                if cfg == 'small-clusters' and i['cluster'] >= BIG:   # R0.15's 16-bit cluster size
                    if 'RESULT FAIL mount 13' in p.stdout:
                        print(f'   ok {name} host GBASD_FF_BIG_CLUSTERS 0: mount refused (FR_NO_FILESYSTEM), as R0.15', flush=True)
                    else:
                        fail(f'{name} host GBASD_FF_BIG_CLUSTERS 0: the card was not refused')
                    continue
                judge(f'{name} host FatFs {cfg}', run_img, p.stdout + p.stderr, ('host', 'max_write_lba'),
                      [(lambda d: int(d['init']['block_cnt']), sectors)])
                d = parse(p.stdout)
                if 'first' in d:
                    hs = int(d.get('hint', {}).get('sectors', 0))
                    first.setdefault(name, {})[cfg] = (hs, int(d['first']['sectors']), int(d['first']['calls']))
                if 'mkdir' in d:
                    mkdirs.setdefault(name, {})[cfg] = (int(d['mkdir']['wsectors']), int(d['mkdir']['wcalls']))
                    if i['fs'] == 'exfat' and cfg in ('off', 'on', 'fast-hint-buf8') and hs + int(d['first']['sectors']) > FIRST_MAX:
                        fail(f'{name} host {cfg}: first allocation after the mount read {hs} + {d["first"]["sectors"]} sectors '
                             f'(at most {FIRST_MAX})')
            if rom:
                for m, (_, env) in EMU_MODELS.items():
                    for rname, r in roms.items():
                        if rname != 'default' and (i['fs'] != 'exfat' or m not in TIMING_MODELS):
                            continue
                        if run_img.exists():
                            run_img.unlink()
                        card.copy_sparse(base, run_img)
                        frames = str(36000 if i['cluster'] < 4 * card.MiB else 432000)   # 32 MiB clusters: 64 MiB written
                        p = subprocess.run([str(runners[m]), str(r), frames], capture_output=True, text=True,
                                           env={**os.environ, **env, 'SD_IMAGE': str(run_img)}, timeout=7200)
                        extra = [(lambda d: int(d['csd']['block_cnt']), sectors)] if m == 'supercard' else []
                        judge(f'{name} emulator {m}' + ('' if rname == 'default' else f' ({rname})'), run_img,
                              p.stdout + p.stderr, ('model', 'max_lba'), extra)
                        d = parse(p.stdout)
                        if 'first' in d:
                            emu_ms.setdefault(name, {})[(m, rname)] = (int(d.get('hint', {}).get('ms', 0)), int(d['first']['ms']),
                                                                       int(d['mkdir']['ms']))
                            print(f'      ms: hint {emu_ms[name][(m, rname)][0]}, first allocation {emu_ms[name][(m, rname)][1]}, '
                                  f'new folder {emu_ms[name][(m, rname)][2]}', flush=True)
            if keep:
                Path(keep).mkdir(parents=True, exist_ok=True)
                dst = Path(keep) / f'{name}.img'
                if dst.exists():
                    dst.unlink()
                card.copy_sparse(run_img, dst)
            base.unlink()
        if rom and 'exfat-64g' in names:
            # The SuperCard model as it was (gbaSD 9cc52f8): CSD 4 GiB for any SDHC card.
            old = subprocess.run(['git', '-C', str(R), 'show', '9cc52f8:tests/models/scsd_model.h'], capture_output=True, text=True)
            if old.returncode:
                print('SKIP: old SuperCard model (git show 9cc52f8 failed)')
            else:
                (t / 'old' / 'models').mkdir(parents=True)
                (t / 'old' / 'models' / 'scsd_model.h').write_text(old.stdout)
                exe = build_runner(t, 'old-supercard', [], model_dir=t / 'old')
                base = card.make(base_dir / 'old.img', standard=True, end=True, keep_fill=True, quiet=True, **card.STANDARD['exfat-64g'])
                p = subprocess.run([str(exe), str(rom)], capture_output=True, text=True,
                                   env={**os.environ, 'SDHC': '1', 'SD_IMAGE': str(base)})
                got = parse(p.stdout).get('csd', {}).get('block_cnt')
                if got == str(os.path.getsize(base) // 512):
                    fail('old SuperCard model: the CSD check did not catch its 4 GiB block count')
                else:
                    print(f'   ok old SuperCard model caught: CSD block count {got} on a 64 GiB card', flush=True)
    report(first, emu_ms, mkdirs)
    print(f'large-card test: {len(failures)} failure(s), {time.time() - t0:.0f} s')
    if failures:
        sys.exit('FAIL: large-card test')
    print('large-card test PASS')


if __name__ == '__main__':
    main()
