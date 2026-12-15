#!/usr/bin/env python3
"""Run every compared structure through the team's R8 protocol on one data file.

  python compare/quick_compare.py DATA [--counts 1 1000 100000] [--repeats 3]
                                       [--methods r8 crr bs0 zbi] [--out DIR]

Each method goes through compare/run_experiment.py, the team's protocol: a new
process per run under the 512 MB limit (Job object on Windows, RLIMIT_DATA on
Linux), a sequential pre-read of the data file before every run, all answers
checked against an oracle under the limit, hit/miss order alternating.

  method  structure                                        executable in build/
  r8      team R8, unmodified (compare/r8_team/r8_search.cpp)  r8_bench.exe (Windows, team harness)
                                                               r8_bench_linux (Linux harness port)
  crr     CRR, re-implemented from its report (compare/crr.hpp) zbi_r8bench, ZBI_METHOD=crr
  bs0     binary search on the mapped file, no build            zbi_r8bench, ZBI_METHOD=bs0
  bs      full-pass binary search (midterm report)             zbi_r8bench, ZBI_METHOD=bs
  rs      chunked RadixSpline (midterm report)                 zbi_r8bench, ZBI_METHOD=rs
  zbi     this index, v5 (include/zbi.hpp)                      zbi_r8bench
  zbi_v2  the version measured in REPORT sections 0-6           v2/zbi_r8bench (optional)
  zbi_v3, zbi_v4  earlier headers built with ZBI_BUILD_HISTORY  v3/ and v4/zbi_r8bench

Prints mean build and total time (ms) per method and Q and the peak commit, and
writes the same tables to OUT/summary.md.  Exits non-zero if any method fails
or disagrees with the oracle.  This is a smoke run and a quick look: times on a
shared or busy machine are not measurements (AGENTS.md section 5 for those).
"""
import argparse, csv, datetime, os, pathlib, subprocess, sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
WIN = os.name == 'nt'
EXE = '.exe' if WIN else ''


def executables(build):
    zr = build / ('zbi_r8bench' + EXE)
    return {
        'r8': (build / ('r8_bench.exe' if WIN else 'r8_bench_linux'), None),
        'crr': (zr, 'crr'),
        'bs0': (zr, 'bs0'),
        'bs': (zr, 'bs'),
        'rs': (zr, 'rs'),
        'zbi': (zr, None),
        **{f'zbi_{v}': (build / v / ('zbi_r8bench' + EXE), None) for v in ('v2', 'v3', 'v4')},
    }


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('data', type=pathlib.Path)
    ap.add_argument('--counts', type=int, nargs='+', default=[1, 1000, 100000])
    ap.add_argument('--repeats', type=int, default=3)
    ap.add_argument('--methods', nargs='+', default=['r8', 'crr', 'bs0', 'zbi'],
                    choices=list(executables(ROOT / "build")))
    ap.add_argument('--build', type=pathlib.Path, default=ROOT / 'build')
    ap.add_argument('--out', type=pathlib.Path, default=None, help='new folder (default work/compare/...)')
    args = ap.parse_args()

    data = args.data.resolve()
    if not data.is_file():
        ap.error(f'no data file: {data}')
    with data.open('rb') as f:
        rows = int.from_bytes(f.read(8), 'little')
    build = args.build.resolve()
    runner = build / ('job_runner.exe' if WIN else 'job_runner_linux')
    exes = executables(build)
    missing = [str(p) for p in [runner] + [exes[m][0] for m in args.methods] if not p.exists()]
    if missing:
        ap.error('build first (cmake --build build); missing: ' + ', '.join(missing))
    stamp = datetime.datetime.now().strftime('%Y%m%d-%H%M%S')
    out = (args.out or ROOT / 'work' / 'compare' / f'{data.name}-{stamp}').resolve()
    if out.exists():
        ap.error(f'{out} exists; give a new --out')
    out.mkdir(parents=True)

    summaries, failed = {}, []
    for m in args.methods:
        bench, method = exes[m]
        env = os.environ.copy()
        env.pop('ZBI_METHOD', None)
        if method:
            env['ZBI_METHOD'] = method
        cmd = [sys.executable, '-X', 'utf8', str(ROOT / 'compare' / 'run_experiment.py'),
               '--data', str(data), '--out', str(out / m), '--expected-rows', str(rows),
               '--counts', *map(str, args.counts), '--repeats', str(args.repeats),
               '--source', 'compare/quick_compare.py', '--bench', str(bench), '--runner', str(runner)]
        print(f'== {m}: {bench.name}' + (f' (ZBI_METHOD={method})' if method else ''), flush=True)
        p = subprocess.run(cmd, env=env, capture_output=True, text=True, encoding='utf-8', errors='replace')
        (out / f'{m}.log').write_text(p.stdout + p.stderr, encoding='utf-8')
        if p.returncode:
            failed.append(m)
            print(f'   FAILED (exit {p.returncode}), log: {out / (m + ".log")}')
            print('\n'.join((p.stdout + p.stderr).strip().splitlines()[-8:]))
            continue
        with (out / m / 'summary.csv').open(encoding='utf-8-sig') as f:
            summaries[m] = {int(r['queries']): r for r in csv.DictReader(f)}
        print('   ok: answers match the oracle (verify step under the memory limit)', flush=True)

    ms = [m for m in args.methods if m in summaries]
    lines = [f'# quick_compare: {data.name} (n = {rows:,})', '',
             f'R8 protocol via compare/run_experiment.py, {args.repeats} runs per cell, mean ms. '
             'A smoke run, not a measurement (AGENTS.md section 5).', '']
    for title, col, scale, fmt in [('total = build + all queries (ms)', 'total_ms_mean', 1, '{:,.3f}'),
                                   ('build (ms)', 'build_ms_mean', 1, '{:,.3f}'),
                                   ('peak commit (MB)', 'peak_job_commit_bytes_max', 1e-6, '{:,.1f}')]:
        lines += [f'## {title}', '', '| Q | ' + ' | '.join(ms) + ' |', '|---:|' + '---:|' * len(ms)]
        for q in args.counts:
            cells = [fmt.format(float(summaries[m][q][col]) * scale) for m in ms]
            lines.append(f'| {q:,} | ' + ' | '.join(cells) + ' |')
        lines.append('')
    (out / 'summary.md').write_text('\n'.join(lines), encoding='utf-8')
    print('\n'.join(lines))
    print(f'results: {out}')
    if failed:
        print('FAILED: ' + ' '.join(failed))
        return 1
    print('QUICK_COMPARE_OK')
    return 0


if __name__ == '__main__':
    sys.exit(main())
