#!/usr/bin/env python3
"""exFAT free-cluster search and count: fuzz (bitmap_fuzz.c) of gbaSD's fast
path (GBASD_FF_FAST_EXFAT_FREE 1, with the window only and with 3- and
8-sector buffers, GBASD_FF_MULTI_BUF) against R0.15's bit-by-bit code
(GBASD_FF_FAST_EXFAT_FREE 0) and against the model in bitmap_fuzz.c.

Every case: the model agrees (ref=ok) in every build; the fast builds give the
same result, the same card image and the same sector writes in the same order
as R0.15, except
  - f_getfree (G) leaves a hint (last=) R0.15 does not (GW then shows that the
    allocation after it lands where R0.15's does);
  - ref=WRAP in the R0.15 build: its f_expand returned a block running past
    the last cluster on to cluster 2 (the fuzz lets cluster 2 be free; the
    fast path never does this, the model says what it must give instead).
The R0.15 build must show WRAP in some cases (proof the fuzz reaches it).

  python3 tests/fatfs/bitmap_fuzz.py [--config=off|on|PATH] [--cases=N] [--seed=N]"""
from pathlib import Path
import re, subprocess, sys, tempfile

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import ffbuild  # noqa: E402

BUILDS = {'r015': ['GBASD_FF_FAST_EXFAT_FREE=0'], 'fast': ['GBASD_FF_FAST_EXFAT_FREE=1'],
          'fast-buf3': ['GBASD_FF_FAST_EXFAT_FREE=1', 'GBASD_FF_MULTI_BUF=3'],
          'fast-buf8': ['GBASD_FF_FAST_EXFAT_FREE=1', 'GBASD_FF_MULTI_BUF=8']}


# R0.15's f_expand compares a 32-bit FSIZE_t (GBASD_FF_FSIZE32, config on) with 4 GiB:
# only a warning (no app has both FF_USE_EXPAND and GBASD_FF_FSIZE32)
NOWARN = ['-Wno-type-limits']


def fields(line):
    return dict(x.split('=', 1) for x in line.split()[2:] if '=' in x)


def main():
    a = sys.argv[1:]
    opt = {k: v for k, v in (x[2:].split('=', 1) for x in a if x.startswith('--') and '=' in x)}
    cfg, cases, seed = opt.get('config', 'off'), int(opt.get('cases', 3000)), int(opt.get('seed', 1))
    with tempfile.TemporaryDirectory() as t:
        conf = ffbuild.make_conf(Path(t) / 'conf', cfg)
        h = conf / 'ffconf.h'
        h.write_text(ffbuild.sub(h.read_text(), 'FF_USE_EXPAND', 1))
        out = {}
        for name, d in BUILDS.items():
            exe = ffbuild.build(Path(t) / f'bitmap_fuzz-{name}', [HERE / 'bitmap_fuzz.c'], conf, d, flags=('-std=gnu11', '-O2', '-g', *NOWARN))
            p = subprocess.run([str(exe), str(seed), str(cases)], capture_output=True, text=True)
            if p.returncode:
                sys.exit(f'FAIL: bitmap_fuzz {name}: exit {p.returncode}\n{p.stdout[-2000:]}{p.stderr[-2000:]}')
            out[name] = [ln for ln in p.stdout.splitlines() if ln.startswith('case ')]
            if len(out[name]) != cases:
                sys.exit(f'FAIL: bitmap_fuzz {name}: {len(out[name])} cases of {cases}')
    bad, wraps, sums = [], 0, {n: [0, 0] for n in BUILDS}
    ops = {}
    for i in range(cases):
        ref = fields(out['r015'][i])
        ops[ref['op']] = ops.get(ref['op'], 0) + 1
        wraps += ref['ref'] == 'WRAP'
        for name in BUILDS:
            f = fields(out[name][i])
            sums[name][0] += int(f['reads']); sums[name][1] += int(f['calls'])
            if f['ref'] != 'ok' and not (name == 'r015' and f['ref'] == 'WRAP'):
                bad.append(f'{name}: {out[name][i]}')
            if name == 'r015' or ref['ref'] == 'WRAP':
                continue
            skip = {'reads', 'calls'} | ({'last'} if f['op'] == 'G' else set())
            diff = [k for k in f if k not in skip and f[k] != ref.get(k)]
            if diff:
                bad.append(f'{name} differs from R0.15 in {",".join(diff)}:\n    {out[name][i]}\n    {out["r015"][i]}')
    print(f'bitmap fuzz [{cfg}]: {cases} cases ({", ".join(f"{k} {v}" for k, v in sorted(ops.items()))}), '
          f'{wraps} where R0.15 wraps past the last cluster')
    for name, (r, c) in sums.items():
        print(f'  {name:10s} sectors read {r:9d}, disk_read calls {c:8d}')
    for b in bad[:20]:
        print('  FAIL ' + b)
    if not wraps:
        bad.append('no case reached R0.15\'s wrap')
        print('  FAIL no case reached R0.15\'s wrap past the last cluster')
    if bad:
        sys.exit(f'FAIL: bitmap fuzz, {len(bad)} problem(s)')
    print('bitmap fuzz PASS')


if __name__ == '__main__':
    main()
