"""Compare the current index with a baseline using the v3 paired R8 protocol.

Set ZBI_V3_BENCH or ZBI_V4_BENCH to the corresponding earlier binary.
Alternatively use ZBI_REFERENCE=r8, crr, bs0, bs or rs to pair a reference
with v5 batch. Use rs_team or rs_trusted for the supplied SplineIndex and
the shared rs_pair harness. These select the interactive single-call path
when ZBI_NOHINT=1 and the original planning windows otherwise. rs_trusted
only skips the optional sortedness check. By default compare the bundled v2 with v5 in both modes.
ZBI_REFERENCE=probe uses the same binary with coverage and anchors off.
Optional ZBI_COUNTS=1,1000,... overrides the list of total query counts.
ZBI_BOTH_CALLS=1 adds individual calls for references other than R8.

The runs are those of compare/run_experiment.py (the team protocol): a new
process per run through the limited runner (512 MB), a sequential pre-read of
the data file before every run, hit/miss order alternating per repetition, the
Q order shuffled per repetition, every answer verified first.  The difference
is the schedule: for each (repetition, Q) the four programs (old batch, new batch,
new single, old single) run back to back, in an order that is reversed every other
repetition.  Each old run thus has a new partner measured seconds apart.  In
compare/run_r8proto_v3.sh one program runs all its repetitions before the next
starts, so partners are minutes apart and a drift of the VM in between enters
the difference.

On Windows the same script runs with the team's job_runner.exe (Job object, 512 MB) and r8_bench.exe
(build both with scripts/build_windows.ps1 or CMake).  The driver pins itself to the logical CPU
$RUNNER_CPU (default 2; the runner and its child inherit the mask) and stores, per run, the fraction of
all logical CPUs that were busy (sys_busy, any program) and the file-cache size (meminfo SystemCache).

usage: python3 compare/run_r8pair_v3.py OUT_DIR [REPEATS]       (Windows: py compare\run_r8pair_v3.py ...)
  query files: $ZBI_R8Q/{dense,sparse}/queries.{hit,miss}.bin (default work/r8q;
  600 MB per data set, not kept), made first with the protocol's generator and seed:
    build/zbi_r8bench gen $SOSD_DATA/uniform_<ds>_200M_uint32 $ZBI_R8Q/<ds>/queries 25000000 20261105
  data: $SOSD_DATA (default data/).
  their hashes are checked against the protocol's query_manifest.json.
Writes OUT_DIR/samples.jsonl, samples.csv, meta.json and summary.md.
Rebuild the summary with --summarize OUT_DIR from the metadata and
either samples file. Use a scratch copy for archived results.
"""
import csv, json, math, os, pathlib, random, statistics, subprocess, sys, time

if hasattr(sys.stdout, 'reconfigure'):               # Korean summaries on a Windows console (cp949) and in pipes
    sys.stdout.reconfigure(encoding='utf-8')

if __package__:
    from .pair_methods import meminfo, sha, warm, t975, cpu_times, pin_driver
else:
    from pair_methods import meminfo, sha, warm, t975, cpu_times, pin_driver

Z = pathlib.Path(__file__).resolve().parents[1]                     # repository root
WIN = os.name == 'nt'                                               # Windows: team job_runner.exe (Job object) and r8_bench.exe
EXE = '.exe' if WIN else ''
DATA = pathlib.Path(os.environ.get('SOSD_DATA', Z/'data'))
R8Q = pathlib.Path(os.environ.get('ZBI_R8Q', Z/'work'/'r8q'))
RUNNER = Z/'build'/('job_runner.exe' if WIN else 'job_runner_linux')
LIMIT = 512000000
PROGS = {'v2': Z/'build'/'v2'/('zbi_r8bench' + EXE), 'v5': Z/'build'/('zbi_r8bench' + EXE)}
REFERENCE = os.environ.get('ZBI_REFERENCE')
TEAM_RS = ('rs_team', 'rs_trusted')
if REFERENCE in TEAM_RS:
    PROGS = {name: Z/'build'/('rs_pair' + EXE) for name in (REFERENCE, 'v5')}
elif REFERENCE:
    if REFERENCE not in ('r8', 'crr', 'bs0', 'bs', 'rs', 'probe'):
        raise ValueError('unknown ZBI_REFERENCE')
    baseline = Z/'build'/('r8_bench.exe' if WIN else 'r8_bench_linux') if REFERENCE == 'r8' else PROGS['v5']
    PROGS = {REFERENCE: baseline, 'v5': PROGS['v5']}
elif os.environ.get('ZBI_V4_BENCH'):
    PROGS = {'v4': pathlib.Path(os.environ['ZBI_V4_BENCH']), 'v5': PROGS['v5']}
elif os.environ.get('ZBI_V3_BENCH'):
    PROGS = {'v3': pathlib.Path(os.environ['ZBI_V3_BENCH']), 'v5': PROGS['v5']}
COUNTS = [1, 10, 100, 1000, 10000, 100000, 1000000, 10000000, 50000000]
SEED = 20261105
if os.environ.get('ZBI_COUNTS'):
    COUNTS = [int(q) for q in os.environ['ZBI_COUNTS'].split(',')]
    if min(COUNTS) < 1 or len(set(COUNTS)) != len(COUNTS):
        raise ValueError('counts must be positive and unique')

def host_info():
    import platform
    info = {'platform': platform.platform(), 'python': platform.python_version(), 'logical_cpus': os.cpu_count()}
    try:
        if WIN:
            import winreg
            with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r'HARDWARE\DESCRIPTION\System\CentralProcessor\0') as k:
                info['cpu'] = winreg.QueryValueEx(k, 'ProcessorNameString')[0].strip()
        else:
            info['cpu'] = next(l.split(':', 1)[1].strip() for l in open('/proc/cpuinfo', encoding='utf-8') if l.startswith('model name'))
    except (OSError, StopIteration):
        pass
    return info

def execute(args, call, program=None):
    env = dict(os.environ, ZBI_CALL=call, ZBI_STATS='1')
    if program == 'probe':
        env.update(ZBI_NOANCHOR='1', ZBI_NOCOVERAGE='1')
    if program is not None:
        env['ZBI_METHOD'] = program if program in ('crr', 'bs0', 'bs', 'rs') + TEAM_RS else 'zbi'
    c0 = cpu_times()
    t = time.perf_counter()
    p = subprocess.run([str(x) for x in args], capture_output=True, text=True, env=env, encoding='utf-8', errors='replace')
    wall = (time.perf_counter() - t) * 1000
    c1 = cpu_times()
    if p.returncode: raise RuntimeError(f'exit {p.returncode}\n{p.stdout}\n{p.stderr}')
    result = json.loads(p.stdout.strip().splitlines()[-1])
    if c0 and c1 and c1[1] > c0[1]:                  # Windows: fraction of all logical CPUs busy during the run (any program)
        result['sys_busy'] = round((c1[0] - c0[0]) / (c1[1] - c0[1]), 3)
    job = None
    for line in p.stderr.splitlines():
        if line.startswith('{"limit_bytes"'): job = json.loads(line)
        if line.startswith('{"queries"'):
            stats = json.loads(line)
            if stats.pop('queries') != int(args[-3]) + int(args[-2]):
                raise RuntimeError('inconsistent query counts')
            result.update(stats)
    if not job or job['child_exit_code'] or job['peak_job_commit_bytes'] > LIMIT: raise RuntimeError(f'runner check failed: {job}')
    return result, job, wall

def main():
    out = pathlib.Path(sys.argv[1]).resolve(); reps = int(sys.argv[2]) if len(sys.argv) > 2 else 10
    if reps < 2:
        raise ValueError('a confidence interval needs at least two pairs')
    if 'ZBI_DECLARE' in os.environ:
        raise ValueError('paired runs must use the actual declaration or ZBI_NOHINT')
    out.mkdir(parents=True, exist_ok=False)
    old, new = PROGS
    cfgs = [(old, 'batch'), (new, 'batch')]
    if REFERENCE in TEAM_RS and 'ZBI_NOHINT' in os.environ:
        cfgs = [(old, 'single'), (new, 'single')]
    elif not REFERENCE or (REFERENCE != 'r8' and os.environ.get('ZBI_BOTH_CALLS')):
        cfgs.extend([(new, 'single'), (old, 'single')])
    cpu = int(os.environ.get('RUNNER_CPU', 2 if WIN else 1))
    if WIN and not pin_driver(cpu):                  # the runner and its child inherit the affinity mask (the Linux runner pins by itself)
        raise RuntimeError('could not pin the driver to one logical CPU')
    meta = {'programs': {k: {'path': os.path.relpath(v, Z), 'sha256': sha(v)} for k, v in PROGS.items()}, 'runner': os.path.relpath(RUNNER, Z),
            'meminfo_before': meminfo(), 'cpu': cpu,
            'limit': LIMIT, 'counts': COUNTS, 'repeats': reps, 'seed': SEED, 'nohint': 'ZBI_NOHINT' in os.environ,
            'schedule': 'per (rep, Q): ' + ' '.join(p + c[0] for p, c in cfgs) + ', reversed on even reps (numbered from 1)'}
    meta['host'] = host_info()
    rows = []
    if REFERENCE in TEAM_RS:
        meta.update(harness='rs_pair', plan_keys=1 << 22, search_keys=1 << 18,
                    validate=REFERENCE == 'rs_team', spline_sha256=sha(Z/'compare/rs_team/src/spline.hpp'))
    for ds in ['dense', 'sparse']:
        data = DATA/f'uniform_{ds}_200M_uint32'
        hit, miss = R8Q/ds/'queries.hit.bin', R8Q/ds/'queries.miss.bin'
        man = json.loads((Z/'results'/'r8proto'/'v3'/f'{ds}-zbi3'/'query_manifest.json').read_text(encoding='utf-8'))
        if sha(hit) != man['hit_sha256'] or sha(miss) != man['miss_sha256']: raise RuntimeError(f'{ds}: query files differ from the protocol')
        meta[ds] = {'meminfo_before': meminfo(), 'data_sha256': sha(data), 'hit_sha256': man['hit_sha256'], 'miss_sha256': man['miss_sha256']}
        nh, nm = max(COUNTS) // 2, max(COUNTS) - max(COUNTS) // 2
        for prog, call in cfgs:                          # every answer of the largest Q checked first
            warm(data)
            r, j, _ = execute([RUNNER, LIMIT, PROGS[prog], 'verify', data, hit, miss, nh, nm, 'hit'], call, prog)
            if r['mismatches'] != 0: raise RuntimeError(f'{ds} {prog} {call}: {r["mismatches"]} mismatches')
            meta[ds][f'verify_{prog}_{call}'] = 0
            print(f'{ds} verify {prog} {call}: 0 mismatches', flush=True)
        rng = random.Random(SEED)
        for rep in range(reps):
            counts = COUNTS.copy(); rng.shuffle(counts)
            order = 'hit' if rep % 2 == 0 else 'miss'
            seq = cfgs if rep % 2 == 0 else cfgs[::-1]
            for q in counts:
                for prog, call in seq:
                    warm(data)
                    r, j, wall = execute([RUNNER, LIMIT, PROGS[prog], 'bench', data, hit, miss, q // 2, q - q // 2, order], call, prog)
                    r.setdefault('method', prog)
                    row = dict(dataset=ds, program=prog, call=call, repetition=rep + 1, queries=q, order=order, **r, **j, runner_wall_ms=wall)
                    with (out/'samples.jsonl').open('a', encoding='utf-8', newline='\n') as f: f.write(json.dumps(row) + '\n')
                    rows.append(row)
            print(f'{ds} rep {rep + 1}/{reps} done', flush=True)
        meta[ds]['meminfo_after'] = meminfo()
    meta['meminfo_after'] = meminfo()
    (out/'meta.json').write_text(json.dumps(meta, indent=2), encoding='utf-8', newline='\n')
    with (out/'samples.csv').open('w', newline='', encoding='utf-8') as f:
        fields = list(dict.fromkeys(k for row in rows for k in row))
        w = csv.DictWriter(f, fieldnames=fields, lineterminator='\n')
        w.writeheader()
        w.writerows(rows)
    summarize(out, rows, reps)

def summarize(out, rows, reps):
    # Recover the schedule from metadata, including historical v2/v3 runs.
    meta = json.loads((out/'meta.json').read_text(encoding='utf-8'))
    old, new = meta['programs']
    calls = [call for call in ('batch', 'single') if f'verify_{old}_{call}' in meta['dense']]
    if not calls or len(rows) != 2 * len(meta['counts']) * len(calls) * 2 * reps:
        raise RuntimeError('incomplete pairs or duplicate runs')
    for ds in ('dense', 'sparse'):
        for call in calls:
            if any(meta[ds].get(f'verify_{p}_{call}') != 0 for p in (old, new)):
                raise RuntimeError(f'missing or failed verification: {ds} {call}')
    sums = {}
    for r in rows: sums.setdefault((r['dataset'], r['queries']), set()).add((r['hit_checksum'], r['miss_checksum']))
    diff = [k for k, v in sums.items() if len(v) != 1]
    if diff: raise RuntimeError(f'checksums differ between runs: {diff}')
    demand = '질의 수 선언 없음' if meta.get('nohint') else '질의 수 선언'
    protocol = '중간보고서 RadixSpline' if meta.get('harness') == 'rs_pair' else 'R8 프로토콜'
    L = [f'# {protocol} 짝 측정 · {old} 대 {new} · {demand}', '',
         f'최대 질의 수에서 두 구현의 답을 모두 검증했다. 총 {len(rows)}회 실행에서 데이터와 질의 수가 같은 경우 체크섬이 일치했다.',
         f'실행기가 관측한 최대 커밋은 {max(r["peak_job_commit_bytes"] for r in rows) / 1e6:.2f} MB다.', '',
         f'질의 수마다 {reps}회 반복했다. 회차별로 실행 순서를 뒤집었다. 시간은 빌드와 검색을 합한 평균(ms)이다.',
         f'배율은 같은 회차의 {old} / {new} 기하평균이다. 95% 구간은 로그 비율에 t 분포를 적용했다.',
         f'1보다 크면 {new}가 빠르다. 구간에 1이 들어 있으면 차이를 확인할 수 없다.', '']
    busy = sorted(float(r['sys_busy']) for r in rows if r.get('sys_busy') not in (None, ''))
    if busy:                                             # Windows runs: load of the whole machine during each run
        L.insert(4, f'각 실행 중 전체 논리 CPU 사용률(측정 프로그램 외 모든 프로세스 포함)은 중앙값 {busy[len(busy) // 2]:.0%}, 최댓값 {busy[-1]:.0%}였다.')
    for ds in ['dense', 'sparse']:
        for call in calls:
            L += [f'## {ds} {call}', '', f'| Q | {old} | {new} | 배율 | 95% 구간 | {new}가 빠른 횟수 |', '|---:|---:|---:|---:|---:|---:|']
            for q in meta['counts']:
                a = {r['repetition']: r['total_ms'] for r in rows if (r['dataset'], r['call'], r['queries'], r['program']) == (ds, call, q, old)}
                b = {r['repetition']: r['total_ms'] for r in rows if (r['dataset'], r['call'], r['queries'], r['program']) == (ds, call, q, new)}
                if set(a) != set(range(1, reps + 1)) or a.keys() != b.keys():
                    raise RuntimeError(f'incomplete pairs: {ds} {call} {q}')
                lr = [math.log(a[k] / b[k]) for k in sorted(a)]
                m = statistics.mean(lr); s = statistics.stdev(lr) if len(lr) > 1 else 0.0
                h = t975(len(lr) - 1) * s / math.sqrt(len(lr))
                L.append(f'| {q:,} | {statistics.mean(a.values()):.4g} | {statistics.mean(b.values()):.4g} | {math.exp(m):.3f} | '
                         f'{math.exp(m - h):.3f}–{math.exp(m + h):.3f} | {sum(x > 0 for x in lr)}/{len(lr)} |')
            L.append('')
    # Legacy archives ended in a blank line. Keep their checks reproducible.
    if 'meminfo_before' in meta and L[-1] == '':
        L.pop()
    (out/'summary.md').write_text('\n'.join(L) + '\n', encoding='utf-8', newline='\n')
    print('\n'.join(L))

if __name__ == '__main__':
    if len(sys.argv) > 2 and sys.argv[1] == '--summarize':
        p = pathlib.Path(sys.argv[2])
        if (p/'samples.jsonl').exists():
            rows = [json.loads(x) for x in (p/'samples.jsonl').read_text(encoding='utf-8').splitlines()]
        else:  # Compact archives retain only the CSV and metadata.
            with (p/'samples.csv').open(newline='', encoding='utf-8') as f:
                rows = list(csv.DictReader(f))
            for r in rows:
                for key in ('queries', 'repetition', 'peak_job_commit_bytes'):
                    r[key] = int(r[key])
                r['total_ms'] = float(r['total_ms'])
        summarize(p, rows, json.loads((p/'meta.json').read_text(encoding='utf-8'))['repeats'])
    else:
        main()
