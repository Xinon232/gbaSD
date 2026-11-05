#!/usr/bin/env python3
"""Large SD card images for tests: sparse whole-card images (MBR + one
partition) of 32 GiB to 2 TiB, FAT32 or exFAT, laid out the way SD cards are
formatted (SD Association layout), with files placed at the far end of the
card so that reads and writes near 2 TiB are exercised. See docs/large-cards.md.

  card.py make OUT --size SIZE [--fs exfat|fat32] [--cluster BYTES]
               [--layout sd|sda] [--tree HOSTDIR[:CARDDIR]]... [--put HOSTFILE:CARDPATH]...
               [--standard] [--end] [--keep-fill] [--tail BYTES] [--label NAME]
      SIZE: bytes or 32G, 64G, 128G, 256G, 512G, 1T, 2T (2T: the largest SDXC
      card, 2 TiB - 8 MiB), a multiple of 512 KiB.
      --standard  the kit's own test tree in /LARGE (card_check.c reads it)
      --end       put --tree / --put / --standard content at the far end:
                  filler files (no data) take all the free space but the last
                  --tail bytes (default 64 MiB, at least 16 clusters), the content is written, then
                  the filler is deleted again unless --keep-fill (with it, the
                  card's free space stays at its end, so whatever an app
                  writes lands at the highest LBAs too)
  card.py set DIR [--only NAME,...] [make options]   the standard cards (names below)
  card.py fsck IMG          fsck.exfat -n / fsck.fat -n on the card's partition
                            (copied out sparsely; exit status of fsck)
  card.py check IMG         fsck, MBR / alignment / CSD-size checks, and an independent
                            read of /LARGE (exfat_read.py for exFAT, mtools for FAT32)
  card.py info IMG          layout, card_tool info, disk space the image takes
  card.py tool IMG ARGS...  card_tool (FatFs on the card: ls, tree, get, put, mv, rm, ...)
  card.py build             builds card_tool; prints its path

Standard cards (card.py set): exfat-60000m (a 64 GB card's kind of size,
not a power of two), exfat-64g, exfat-128g, exfat-256g, exfat-512g,
exfat-1t, exfat-2t (128 KiB clusters, what Windows, SD Card Formatter on cards
up to 128 GB and mkfs.exfat use), exfat-256g-sda, exfat-512g-sda,
exfat-1t-sda, exfat-2t-sda (256 / 512 KiB clusters, the SD Association
table's), fat32-32g (32 KiB clusters, SD layout), fat32-2t (64 KiB
clusters: FAT32 on the largest card, as FAT32 formatting tools allow), and
exfat-64g-1m, exfat-128g-4m, exfat-512g-16m, exfat-2t-32m (exFAT's larger
clusters, up to its limit of 32 MiB).

Needs Linux, gcc, python3, exfatprogs (mkfs.exfat, fsck.exfat), dosfstools
(mkfs.fat, fsck.fat), mtools for the FAT32 check, a file system with sparse
files (ext4, xfs, btrfs, tmpfs). Env: LARGE_CARDS_BUILD (where card_tool is
built, default tests/large_cards/build), CARD_FFCONF (ffconf.h to build it
with, default gbaSD's fatfs/ffconf_example.h)."""
from pathlib import Path
import hashlib, os, re, shutil, struct, subprocess, sys, tempfile

HERE = Path(__file__).resolve().parent
GBASD = HERE.parents[1]
FATFS = GBASD / 'fatfs'
KiB, MiB, GiB, TiB = 1 << 10, 1 << 20, 1 << 30, 1 << 40
MAX_SDXC = (0x3FFFEF + 1) * 512 * KiB          # CSD v2 C_SIZE 3FFFEFh: 2 TiB - 8 MiB
NAMED = {'32G': 32 * GiB, '64G': 64 * GiB, '128G': 128 * GiB, '256G': 256 * GiB, '512G': 512 * GiB, '1T': TiB,
         '2T': MAX_SDXC}
os.environ['PATH'] += os.pathsep + '/usr/sbin' + os.pathsep + '/sbin'

# SD Association recommendation (Part 2 File System Specification, as
# exfatprogs' mkfs.exfat(8) quotes it): (largest capacity, cluster, boundary unit).
SDA_TABLE = [(8 * MiB, 8 * KiB, 8 * KiB), (64 * MiB, 16 * KiB, 16 * KiB), (256 * MiB, 16 * KiB, 32 * KiB),
             (1 * GiB, 16 * KiB, 64 * KiB), (2 * GiB, 32 * KiB, 64 * KiB), (32 * GiB, 32 * KiB, 4 * MiB),
             (128 * GiB, 128 * KiB, 16 * MiB), (512 * GiB, 256 * KiB, 32 * MiB), (2 * TiB, 512 * KiB, 64 * MiB)]

STANDARD = {
    'exfat-60000m': dict(size=60000 * MiB, fs='exfat'),   # not a power of two, like real cards
    'exfat-64g': dict(size='64G', fs='exfat'), 'exfat-128g': dict(size='128G', fs='exfat'),
    'exfat-256g': dict(size='256G', fs='exfat'), 'exfat-512g': dict(size='512G', fs='exfat'),
    'exfat-1t': dict(size='1T', fs='exfat'), 'exfat-2t': dict(size='2T', fs='exfat'),
    'exfat-256g-sda': dict(size='256G', fs='exfat', kind='sda'), 'exfat-512g-sda': dict(size='512G', fs='exfat', kind='sda'),
    'exfat-1t-sda': dict(size='1T', fs='exfat', kind='sda'), 'exfat-2t-sda': dict(size='2T', fs='exfat', kind='sda'),
    'fat32-32g': dict(size='32G', fs='fat32'), 'fat32-2t': dict(size='2T', fs='fat32', cluster=64 * KiB),
    # exFAT's larger clusters, up to its limit of 32 MiB (mkfs.exfat -c; FatFs R0.15 refused 32 MiB)
    'exfat-64g-1m': dict(size='64G', fs='exfat', cluster=1 * MiB), 'exfat-128g-4m': dict(size='128G', fs='exfat', cluster=4 * MiB),
    'exfat-512g-16m': dict(size='512G', fs='exfat', cluster=16 * MiB), 'exfat-2t-32m': dict(size='2T', fs='exfat', cluster=32 * MiB),
}

# The standard tree (card_check.c checks exactly this).
HELLO = b'Hello from the far end of the card.\n'
LONG_NAME = 'Long file name at the far end of the card.txt'
LONG_TEXT = b'A long name, read from a high LBA.\n'
DATA_SIZE = 300000


def data_byte(i):
    return (i * 131 + (i >> 9) + 7) & 255


def standard_tree(d):
    d = Path(d)
    (d / 'SUB').mkdir(parents=True, exist_ok=True)
    (d / 'HELLO.TXT').write_bytes(HELLO)
    (d / LONG_NAME).write_bytes(LONG_TEXT)
    (d / 'SUB' / 'DATA.BIN').write_bytes(bytes(data_byte(i) for i in range(DATA_SIZE)))
    (d / 'DEL.BIN').write_bytes(bytes((i * 7) & 255 for i in range(5000)))
    return d


def parse_size(s):
    s = str(s).upper()
    if s in NAMED:
        return NAMED[s]
    m = re.fullmatch(r'(\d+)([KMGT]?)I?B?', s)
    if not m:
        sys.exit(f'card.py: bad size {s}')
    return int(m[1]) << {'': 0, 'K': 10, 'M': 20, 'G': 30, 'T': 40}[m[2]]


def sda_row(size):
    for top, cluster, bu in SDA_TABLE:
        if size <= top:
            return cluster, bu
    sys.exit('card.py: above 2 TiB (SDUC) is not supported')


def layout(size, fs, cluster=None, kind='sd'):
    """(partition start sector, cluster bytes, boundary unit bytes)."""
    if size % (512 * KiB) or size <= 4 * GiB or size > MAX_SDXC:
        sys.exit('card.py: size must be a multiple of 512 KiB, above 4 GiB (SDHC / SDXC) and at most 2 TiB - 8 MiB')
    sda_cluster, bu = sda_row(size)
    if not cluster:
        if fs == 'fat32':
            cluster = 32 * KiB
        else:
            cluster = sda_cluster if kind == 'sda' else 128 * KiB
    return bu // 512, cluster, bu


# ---------- sparse files ----------

def extents(f, start=0, end=None):
    """(offset, length) of the data (non-hole) ranges of an open file."""
    fd = f.fileno()
    end = os.fstat(fd).st_size if end is None else end
    at = start
    while at < end:
        try:
            d = os.lseek(fd, at, os.SEEK_DATA)
        except OSError:
            return
        if d >= end:
            return
        h = min(os.lseek(fd, d, os.SEEK_HOLE), end)
        yield d, h - d
        at = h


def copy_sparse(src, dst, src_off=0, dst_off=0, length=None, size=None):
    """Copies the data ranges of src[src_off:src_off+length] to dst at dst_off,
    leaving out all-zero 64 KiB blocks; dst is created (sparse, `size` bytes,
    default dst_off + length) when it does not exist."""
    with open(src, 'rb') as s:
        length = os.fstat(s.fileno()).st_size - src_off if length is None else length
        mode = 'r+b' if Path(dst).exists() else 'w+b'
        if mode == 'w+b' and size is None:
            size = dst_off + length
        with open(dst, mode) as d:
            if size is not None:
                d.truncate(size)
            zero = bytes(64 * KiB)
            for off, n in list(extents(s, src_off, src_off + length)):
                s.seek(off)
                while n:
                    chunk = s.read(min(n, 64 * KiB))
                    if chunk != zero[:len(chunk)]:
                        d.seek(dst_off + off - src_off)
                        d.write(chunk)
                    off += len(chunk)
                    n -= len(chunk)


def dig_holes(path):
    if shutil.which('fallocate'):
        subprocess.run(['fallocate', '--dig-holes', str(path)], check=False)


def disk_bytes(path):
    return os.stat(path).st_blocks * 512


# ---------- card_tool ----------

def build_tool():
    out_dir = Path(os.environ.get('LARGE_CARDS_BUILD', HERE / 'build'))
    conf_src = Path(os.environ.get('CARD_FFCONF', FATFS / 'ffconf_example.h'))
    conf = conf_src.read_text()
    for k, v in (('FF_USE_EXPAND', 1), ('FF_USE_CHMOD', 1), ('FF_FS_READONLY', 0), ('FF_FS_MINIMIZE', 0)):
        conf, n = re.subn(rf'#define\s+{k}\s+\S+', f'#define {k}\t{v}', conf)
        assert n == 1, k
    srcs = [HERE / 'card_tool.c', FATFS / 'ff.c', FATFS / 'ffunicode.c']
    key = hashlib.sha256(conf.encode() + b''.join(p.read_bytes() for p in srcs)).hexdigest()[:16]
    exe = out_dir / f'card_tool-{key}'
    if exe.exists():
        return exe
    out_dir.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as t:
        (Path(t) / 'ffconf.h').write_text(conf)
        cmd = ['gcc', '-std=gnu11', '-O2', '-g', '-Wall', '-Wextra', '-Werror', '-Wno-format-truncation', f'-I{FATFS}', f'-I{t}', *map(str, srcs),
               '-o', str(exe) + '.tmp']
        p = subprocess.run(cmd, capture_output=True, text=True)
        if p.returncode:
            sys.exit(f'card.py: build failed: {" ".join(cmd)}\n{p.stdout}{p.stderr}')
    os.replace(str(exe) + '.tmp', exe)
    return exe


def tool(img, *args, check=True, capture=True):
    p = subprocess.run([str(build_tool()), str(img), *map(str, args)], capture_output=capture, text=True)
    if check and p.returncode:
        sys.exit(f'card.py: card_tool {" ".join(map(str, args))} failed ({p.returncode}): {p.stderr}')
    return p.stdout if capture else p.returncode


# ---------- formatting ----------

def mbr(start, count, ptype):
    def chs(lba):
        c, rest = divmod(lba, 255 * 63)
        h, s = divmod(rest, 63)
        if c > 1023:
            return bytes([254, 255, 255])
        return bytes([h, ((c >> 2) & 0xC0) | (s + 1), c & 255])
    e = bytes([0]) + chs(start) + bytes([ptype]) + chs(start + count - 1) + struct.pack('<II', start, count)
    b = bytearray(512)
    struct.pack_into('<I', b, 440, 0x44534247)   # disk signature 'GBSD'
    b[446:462] = e
    b[510:512] = b'\x55\xaa'
    return bytes(b)


def exfat_boot_checksum(region):
    c = 0
    for i, x in enumerate(region[:11 * 512]):
        if i in (106, 107, 112):
            continue
        c = ((c >> 1) | ((c & 1) << 31)) + x & 0xFFFFFFFF
    return c


def set_exfat_partition_offset(part, start):
    """mkfs.exfat on a file writes PartitionOffset 0; a card's says where the
    partition starts. Both boot regions, with their checksums."""
    with open(part, 'r+b') as f:
        for base in (0, 12 * 512):
            f.seek(base)
            r = bytearray(f.read(12 * 512))
            struct.pack_into('<Q', r, 64, start)
            r[11 * 512:12 * 512] = struct.pack('<I', exfat_boot_checksum(r)) * 128
            f.seek(base)
            f.write(r)


def format_partition(part, sectors, start, fs, cluster, bu, label):
    with open(part, 'wb') as f:
        f.truncate(sectors * 512)
    if fs == 'exfat':
        cmd = ['mkfs.exfat', '-q', '-c', str(cluster), '-b', str(bu // 2), '-L', label, str(part)]
        p = subprocess.run(cmd, capture_output=True, text=True)
        if p.returncode:
            sys.exit(f'card.py: {" ".join(cmd)} failed: {p.stdout}{p.stderr}')
        set_exfat_partition_offset(part, start)
        return
    spc, bus = cluster // 512, bu // 512
    # SD layout: reserved sectors chosen so that the data area (cluster 2)
    # starts on a boundary unit. mkfs.fat computes the FAT size; adjust and
    # format again until it lines up (the FAT only shrinks as rsc grows).
    rsc = 32
    for _ in range(6):
        cmd = ['mkfs.fat', '-F', '32', '-S', '512', '-s', str(spc), '-R', str(rsc), '-h', str(start), '-a',
               '-i', '47425344', '-n', label[:11], str(part)]
        p = subprocess.run(cmd, capture_output=True, text=True)
        if p.returncode:
            sys.exit(f'card.py: {" ".join(cmd)} failed: {p.stdout}{p.stderr}')
        with open(part, 'rb') as f:
            b = f.read(512)
        fat = struct.unpack_from('<I', b, 36)[0]
        data = rsc + 2 * fat
        if data % bus == 0:
            return
        rsc = -(-data // bus) * bus - 2 * fat
    sys.exit('card.py: FAT32 data area could not be aligned')


def make(out, size, fs='exfat', cluster=None, kind='sd', trees=(), puts=(), standard=False, end=False,
         keep_fill=False, tail=None, label=None, quiet=False):
    size = parse_size(size)
    start, cluster, bu = layout(size, fs, cluster, kind)
    if tail is None:   # room for what the tests write after the filler: 64 MiB, at least 16 clusters
        tail = max(64 * MiB, 16 * cluster)
    out = Path(out)
    label = label or ('LARGECARD' if fs == 'fat32' else 'LARGE CARD')
    count = size // 512 - start
    part = out.with_name(out.name + '.part.tmp')
    try:
        format_partition(part, count, start, fs, cluster, bu, label)
        if out.exists():
            out.unlink()
        with open(out, 'wb') as f:
            f.truncate(size)
            f.write(mbr(start, count, 0x07 if fs == 'exfat' else 0x0C))
        copy_sparse(part, out, 0, start * 512)
    finally:
        if part.exists():
            part.unlink()
    content = list(trees) + list(puts)
    tmp = None
    if standard:
        tmp = tempfile.TemporaryDirectory()
        content.insert(0, ('tree', standard_tree(Path(tmp.name) / 'LARGE'), '/LARGE'))
    try:
        if end and content:
            tool(out, 'fill', tail)
        for kind_, host, card in content:
            if kind_ == 'tree':
                tool(out, 'puttree', host, card)
            else:
                parent = card.rsplit('/', 1)[0]
                if parent:
                    tool(out, 'mkdir', parent)
                tool(out, 'put', host, card)
        if end and content and not keep_fill:
            tool(out, 'unfill')
    finally:
        if tmp:
            tmp.cleanup()
    dig_holes(out)
    if not quiet:
        print(f'{out}: {fs} {size} bytes, partition at sector {start}, cluster {cluster}, '
              f'boundary unit {bu}; {disk_bytes(out) // KiB} KiB on disk')
    return out


# ---------- checks ----------

def read_mbr(img):
    with open(img, 'rb') as f:
        b = f.read(512)
        size = os.fstat(f.fileno()).st_size
    assert b[510:512] == b'\x55\xaa', 'no MBR'
    ptype = b[446 + 4]
    start, count = struct.unpack_from('<II', b, 446 + 8)
    return ptype, start, count, size


def extract(img, out):
    ptype, start, count, _ = read_mbr(img)
    if Path(out).exists():
        Path(out).unlink()
    copy_sparse(img, out, start * 512, 0, count * 512, size=count * 512)


def fsck(img, quiet=False):
    ptype, *_ = read_mbr(img)
    with tempfile.TemporaryDirectory(dir=Path(img).resolve().parent) as t:
        part = Path(t) / 'part.img'
        extract(img, part)
        cmd = ['fsck.exfat', '-n', str(part)] if ptype == 0x07 else ['fsck.fat', '-n', '-V', str(part)]
        p = subprocess.run(cmd, capture_output=True, text=True)
    if not quiet or p.returncode:
        print(f'{img}: {" ".join(cmd[:-1])}: exit {p.returncode}\n{p.stdout}{p.stderr}'.rstrip())
    return p.returncode


def tree(img, path='/'):
    """{path: (is_dir, size, lba)} from card_tool (FatFs)."""
    out = {}
    for line in tool(img, 'tree', path).splitlines():
        k, size, lba, p = line.split(' ', 3)
        out[p] = (k == 'D', int(size), int(lba))
    return out


def info(img):
    s = tool(img, 'info').split()
    return {k: (v if k == 'fs' else int(v)) for k, v in (x.split('=') for x in s)}


def check(img, standard=True, near_end=True):
    """Everything about a card made by make(): returns a list of problems."""
    bad = []
    ptype, start, count, size = read_mbr(img)
    i = info(img)
    if start + count != size // 512:
        bad.append(f'partition ends at {start + count}, card at {size // 512}')
    _, bu = sda_row(size)
    if start % (bu // 512):
        bad.append(f'partition start {start} not on the boundary unit')
    if i['part_lba'] != start:
        bad.append(f'FatFs volume at {i["part_lba"]}, MBR says {start}')
    if (i['data_lba'] - start) % (bu // 1024):
        bad.append(f'data area at {i["data_lba"]} not on half a boundary unit')
    if fsck(img, quiet=True):
        bad.append('fsck failed')
        fsck(img)
    if standard:
        t = tree(img, '/LARGE')
        want = {'/LARGE/HELLO.TXT': len(HELLO), f'/LARGE/{LONG_NAME}': len(LONG_TEXT), '/LARGE/SUB/DATA.BIN': DATA_SIZE}
        for p, n in want.items():
            if p not in t or t[p][1] != n:
                bad.append(f'{p} missing or wrong size')
            elif near_end and t[p][2] < size // 512 * 0.99:
                bad.append(f'{p} at LBA {t[p][2]}, not near the end ({size // 512} sectors)')
        bad += independent_read(img, ptype, start)
    return bad


def read_independent(img, path):
    """A file's bytes read without FatFs: exfat_read.py (exFAT) or mtools
    (FAT32); None when it is not there (or mtools is missing)."""
    ptype, start, _, _ = read_mbr(img)
    if ptype == 0x07:
        sys.path.insert(0, str(GBASD / 'tests' / 'exfat_kit'))
        from exfat_read import Volume
        v = Volume(img)
        return v.file(path) if v.find(path) else None
    if not shutil.which('mcopy'):
        return None
    with tempfile.TemporaryDirectory() as t:
        o = Path(t) / 'out'
        r = subprocess.run(['mcopy', '-n', '-i', f'{img}@@{start * 512}', f'::{path}', str(o)], capture_output=True,
                           text=True, env={**os.environ, 'MTOOLS_SKIP_CHECK': '1'})
        return o.read_bytes() if r.returncode == 0 and o.exists() else None


def independent_read(img, ptype, start):
    """/LARGE read without FatFs."""
    if ptype != 0x07 and not shutil.which('mcopy'):
        print('SKIP: mtools missing, FAT32 card not read independently')
        return []
    data = bytes(data_byte(i) for i in range(DATA_SIZE))
    return [f'{p} differs when read without FatFs' for p, want in
            (('/LARGE/HELLO.TXT', HELLO), (f'/LARGE/{LONG_NAME}', LONG_TEXT), ('/LARGE/SUB/DATA.BIN', data))
            if read_independent(img, p) != want]


# ---------- command line ----------

def make_args(a):
    o = dict(trees=[], puts=[])
    it = iter(a)
    rest = []
    for x in it:
        if x in ('--size', '--fs', '--cluster', '--layout', '--tree', '--put', '--tail', '--label', '--only'):
            v = next(it)
            if x == '--tree':
                h, _, c = v.partition(':')
                o['trees'].append(('tree', h, c or '/'))
            elif x == '--put':
                h, _, c = v.rpartition(':')
                o['puts'].append(('put', h, c))
            elif x == '--cluster':
                o['cluster'] = parse_size(v)
            elif x == '--tail':
                o['tail'] = parse_size(v)
            elif x == '--layout':
                o['kind'] = v
            else:
                o[x[2:]] = v
        elif x in ('--standard', '--end', '--keep-fill'):
            o[x[2:].replace('-', '_')] = True
        else:
            rest.append(x)
    return o, rest


def main(argv):
    if not argv:
        sys.exit(__doc__)
    cmd, a = argv[0], argv[1:]
    if cmd == 'build':
        print(build_tool())
    elif cmd == 'make':
        o, rest = make_args(a)
        if len(rest) != 1 or 'size' not in o:
            sys.exit(__doc__)
        o.pop('only', None)
        make(rest[0], **o)
    elif cmd == 'set':
        o, rest = make_args(a)
        if len(rest) != 1:
            sys.exit(__doc__)
        only = o.pop('only', None)
        names = only.split(',') if only else list(STANDARD)
        d = Path(rest[0])
        d.mkdir(parents=True, exist_ok=True)
        for n in names:
            make(d / f'{n}.img', **{**o, **STANDARD[n]})
    elif cmd == 'fsck' and len(a) == 1:
        sys.exit(fsck(a[0]))
    elif cmd == 'check' and len(a) == 1:
        bad = check(a[0])
        print('\n'.join(bad) or f'{a[0]}: OK')
        sys.exit(1 if bad else 0)
    elif cmd == 'info' and len(a) == 1:
        ptype, start, count, size = read_mbr(a[0])
        print(f'card {size} bytes ({size // 512} sectors), partition type {ptype:#04x} at {start}, {count} sectors; '
              f'{disk_bytes(a[0]) // KiB} KiB on disk')
        print(tool(a[0], 'info').strip())
    elif cmd == 'tool' and len(a) >= 2:
        sys.exit(tool(a[0], *a[1:], check=False, capture=False))
    else:
        sys.exit(__doc__)


if __name__ == '__main__':
    main(sys.argv[1:])
