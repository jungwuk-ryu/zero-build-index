"""Compare the current index with a baseline using the v3 paired R8 protocol.

Set ZBI_V3_BENCH to the path of a v3 binary to compare v3 with v4.
Alternatively set ZBI_REFERENCE=r8, crr or bs0 to pair a reference
with v4 batch. By default compare the bundled v2 with v4 in both modes.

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

usage: python3 compare/run_r8pair_v3.py OUT_DIR [REPEATS]
  query files: $ZBI_R8Q/{dense,sparse}/queries.{hit,miss}.bin (default work/r8q;
  600 MB per data set, not kept), made first with the protocol's generator and seed:
    build/zbi_r8bench gen $SOSD_DATA/uniform_<ds>_200M_uint32 $ZBI_R8Q/<ds>/queries 25000000 20261105
  data: $SOSD_DATA (default data/).
  their hashes are checked against the protocol's query_manifest.json.
Writes OUT_DIR/samples.jsonl, samples.csv, meta.json and summary.md.
Rebuild the summary with --summarize OUT_DIR from the metadata and
either samples file. Use a scratch copy for archived results.
"""
import csv, hashlib, json, math, os, pathlib, random, statistics, subprocess, sys, time

Z = pathlib.Path(__file__).resolve().parents[1]                     # repository root
DATA = pathlib.Path(os.environ.get('SOSD_DATA', Z/'data'))
R8Q = pathlib.Path(os.environ.get('ZBI_R8Q', Z/'work'/'r8q'))
RUNNER = Z/'build'/'job_runner_linux'
LIMIT = 512000000
PROGS = {'v2': Z/'build'/'v2'/'zbi_r8bench', 'v4': Z/'build'/'zbi_r8bench'}
REFERENCE = os.environ.get('ZBI_REFERENCE')
if REFERENCE:
    baseline = {'r8': Z/'build'/'r8_bench_linux', 'crr': PROGS['v4'], 'bs0': PROGS['v4']}[REFERENCE]
    PROGS = {REFERENCE: baseline, 'v4': PROGS['v4']}
elif os.environ.get('ZBI_V3_BENCH'):
    PROGS = {'v3': pathlib.Path(os.environ['ZBI_V3_BENCH']), 'v4': PROGS['v4']}
COUNTS = [1, 10, 100, 1000, 10000, 100000, 1000000, 10000000, 50000000]
SEED = 20261105
T975 = {1: 12.706, 2: 4.303, 3: 3.182, 4: 2.776, 5: 2.571, 6: 2.447, 7: 2.365, 8: 2.306, 9: 2.262, 10: 2.228,
        11: 2.201, 12: 2.179, 13: 2.160, 14: 2.145, 15: 2.131, 19: 2.093, 29: 2.045}

def sha(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(8 << 20), b''): h.update(block)
    return h.hexdigest()

def warm(path):
    with open(path, 'rb') as f:
        while f.read(8 << 20): pass

def execute(args, call, program=None):
    env = dict(os.environ, ZBI_CALL=call)
    if program is not None:
        env['ZBI_METHOD'] = program if program in ('crr', 'bs0') else 'zbi'
    t = time.perf_counter()
    p = subprocess.run([str(x) for x in args], capture_output=True, text=True, env=env)
    wall = (time.perf_counter() - t) * 1000
    if p.returncode: raise RuntimeError(f'exit {p.returncode}\n{p.stdout}\n{p.stderr}')
    result = json.loads(p.stdout.strip().splitlines()[-1])
    job = None
    for line in p.stderr.splitlines():
        if line.startswith('{"limit_bytes"'): job = json.loads(line)
    if not job or job['child_exit_code'] or job['peak_job_commit_bytes'] > LIMIT: raise RuntimeError(f'runner check failed: {job}')
    return result, job, wall

def main():
    out = pathlib.Path(sys.argv[1]).resolve(); reps = int(sys.argv[2]) if len(sys.argv) > 2 else 10
    out.mkdir(parents=True, exist_ok=False)
    old, new = PROGS
    cfgs = [(old, 'batch'), (new, 'batch')]
    if not REFERENCE:
        cfgs.extend([(new, 'single'), (old, 'single')])
    meta = {'programs': {k: {'path': os.path.relpath(v, Z), 'sha256': sha(v)} for k, v in PROGS.items()}, 'runner': os.path.relpath(RUNNER, Z),
            'limit': LIMIT, 'counts': COUNTS, 'repeats': reps, 'seed': SEED, 'nohint': 'ZBI_NOHINT' in os.environ,
            'schedule': 'per (rep, Q): ' + ' '.join(p + c[0] for p, c in cfgs) + ', reversed on even reps (numbered from 1)'}
    rows = []
    for ds in ['dense', 'sparse']:
        data = DATA/f'uniform_{ds}_200M_uint32'
        hit, miss = R8Q/ds/'queries.hit.bin', R8Q/ds/'queries.miss.bin'
        man = json.loads((Z/'results'/'r8proto'/'v3'/f'{ds}-zbi3'/'query_manifest.json').read_text())
        if sha(hit) != man['hit_sha256'] or sha(miss) != man['miss_sha256']: raise RuntimeError(f'{ds}: query files differ from the protocol')
        meta[ds] = {'data_sha256': sha(data), 'hit_sha256': man['hit_sha256'], 'miss_sha256': man['miss_sha256']}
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
                    with (out/'samples.jsonl').open('a') as f: f.write(json.dumps(row) + '\n')
                    rows.append(row)
            print(f'{ds} rep {rep + 1}/{reps} done', flush=True)
    (out/'meta.json').write_text(json.dumps(meta, indent=2))
    with (out/'samples.csv').open('w', newline='') as f:
        w = csv.DictWriter(f, fieldnames=list(rows[0])); w.writeheader(); w.writerows(rows)
    summarize(out, rows, reps)

def summarize(out, rows, reps):
    # Recover the schedule from metadata, including historical v2/v3 runs.
    meta = json.loads((out/'meta.json').read_text())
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
    L = [f'# R8 프로토콜 짝 측정 · {old} 대 {new} · {demand}', '',
         f'최대 질의 수에서 두 구현의 답을 모두 검증했다. 총 {len(rows)}회 실행에서 데이터와 질의 수가 같은 경우 체크섬이 일치했다.',
         f'실행기가 관측한 최대 커밋은 {max(r["peak_job_commit_bytes"] for r in rows) / 1e6:.2f} MB다.', '',
         f'질의 수마다 {reps}회 반복했다. 회차별로 실행 순서를 뒤집었다. 시간은 빌드와 검색을 합한 평균(ms)이다.',
         f'배율은 같은 회차의 {old} / {new} 기하평균이다. 95% 구간은 로그 비율에 t 분포를 적용했다.',
         f'1보다 크면 {new}가 빠르다. 구간에 1이 들어 있으면 차이를 확인할 수 없다.', '']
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
                h = T975.get(len(lr) - 1, 2.0) * s / math.sqrt(len(lr))
                L.append(f'| {q:,} | {statistics.mean(a.values()):.4g} | {statistics.mean(b.values()):.4g} | {math.exp(m):.3f} | '
                         f'{math.exp(m - h):.3f}–{math.exp(m + h):.3f} | {sum(x > 0 for x in lr)}/{len(lr)} |')
            L.append('')
    (out/'summary.md').write_text('\n'.join(L) + '\n')
    print('\n'.join(L))

if __name__ == '__main__':
    if len(sys.argv) > 2 and sys.argv[1] == '--summarize':
        p = pathlib.Path(sys.argv[2])
        if (p/'samples.jsonl').exists():
            rows = [json.loads(x) for x in (p/'samples.jsonl').read_text().splitlines()]
        else:  # Compact archives retain only the CSV and metadata.
            with (p/'samples.csv').open(newline='') as f:
                rows = list(csv.DictReader(f))
            for r in rows:
                for key in ('queries', 'repetition', 'peak_job_commit_bytes'):
                    r[key] = int(r[key])
                r['total_ms'] = float(r['total_ms'])
        summarize(p, rows, json.loads((p/'meta.json').read_text())['repeats'])
    else:
        main()
