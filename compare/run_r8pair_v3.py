"""v2 against v3 under the R8 protocol, measured in pairs.

The runs are those of compare/run_experiment.py (the team protocol): a new
process per run through the limited runner (512 MB), a sequential pre-read of
the data file before every run, hit/miss order alternating per repetition, the
Q order shuffled per repetition, every answer verified first.  The difference
is the schedule: for each (repetition, Q) the four programs (v2 batch, v3 batch,
v3 single, v2 single) run back to back, in an order that is reversed every other
repetition.  Each v2 run thus has a v3 partner measured seconds apart.  In
compare/run_r8proto_v3.sh one program runs all its repetitions before the next
starts, so partners are minutes apart and a drift of the VM in between enters
the difference.

usage: python3 compare/run_r8pair_v3.py OUT_DIR [REPEATS]
  query files: $ZBI_R8Q/{dense,sparse}/queries.{hit,miss}.bin (default work/r8q;
  600 MB per data set, not kept), made first with the protocol's generator and seed:
    build/zbi_r8bench gen $SOSD_DATA/uniform_<ds>_200M_uint32 $ZBI_R8Q/<ds>/queries 25000000 20261105
  data: $SOSD_DATA (default data/).
  their hashes are checked against the protocol's query_manifest.json.
Writes OUT_DIR/samples.jsonl, samples.csv and summary.md.
"""
import csv, hashlib, json, math, os, pathlib, random, statistics, subprocess, sys, time

Z = pathlib.Path(__file__).resolve().parents[1]                     # repository root
DATA = pathlib.Path(os.environ.get('SOSD_DATA', Z/'data'))
R8Q = pathlib.Path(os.environ.get('ZBI_R8Q', Z/'work'/'r8q'))
RUNNER = Z/'build'/'job_runner_linux'
LIMIT = 512000000
PROGS = {'v2': Z/'build'/'v2'/'zbi_r8bench', 'v3': Z/'build'/'zbi_r8bench'}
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

def execute(args, call):
    env = dict(os.environ, ZBI_CALL=call)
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
    cfgs = [('v2', 'batch'), ('v3', 'batch'), ('v3', 'single'), ('v2', 'single')]
    meta = {'programs': {k: {'path': str(v), 'sha256': sha(v)} for k, v in PROGS.items()}, 'runner': str(RUNNER),
            'limit': LIMIT, 'counts': COUNTS, 'repeats': reps, 'seed': SEED, 'schedule': 'per (rep, Q): v2b v3b v3s v2s, reversed on odd reps'}
    rows = []
    for ds in ['dense', 'sparse']:
        data = DATA/f'uniform_{ds}_200M_uint32'
        hit, miss = R8Q/ds/'queries.hit.bin', R8Q/ds/'queries.miss.bin'
        man = json.loads((Z/'results'/'r8proto'/'v3'/f'{ds}-zbi3'/'query_manifest.json').read_text())
        if sha(hit) != man['hit_sha256'] or sha(miss) != man['miss_sha256']: raise RuntimeError(f'{ds}: query files differ from the protocol')
        meta[ds] = {'data_sha256': sha(data), 'hit_sha256': man['hit_sha256'], 'miss_sha256': man['miss_sha256']}
        nh, nm = max(COUNTS) // 2, max(COUNTS) - max(COUNTS) // 2
        for prog, call in cfgs:                          # every answer of the largest Q checked first
            r, j, _ = execute([RUNNER, LIMIT, PROGS[prog], 'verify', data, hit, miss, nh, nm, 'hit'], call)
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
                    r, j, wall = execute([RUNNER, LIMIT, PROGS[prog], 'bench', data, hit, miss, q // 2, q - q // 2, order], call)
                    row = dict(dataset=ds, program=prog, call=call, repetition=rep + 1, queries=q, order=order, **r, **j, runner_wall_ms=wall)
                    with (out/'samples.jsonl').open('a') as f: f.write(json.dumps(row) + '\n')
                    rows.append(row)
            print(f'{ds} rep {rep + 1}/{reps} done', flush=True)
    (out/'meta.json').write_text(json.dumps(meta, indent=2))
    with (out/'samples.csv').open('w', newline='') as f:
        w = csv.DictWriter(f, fieldnames=list(rows[0])); w.writeheader(); w.writerows(rows)
    summarize(out, rows, reps)

def summarize(out, rows, reps):
    # as run_experiment.py: every run of a (data, Q) must give the same answers (checksums), v2 and v3 alike
    sums = {}
    for r in rows: sums.setdefault((r['dataset'], r['queries']), set()).add((r['hit_checksum'], r['miss_checksum']))
    diff = [k for k, v in sums.items() if len(v) != 1]
    if diff: raise RuntimeError(f'checksums differ between runs: {diff}')
    L = ['# v2 against v3, paired runs under the R8 protocol', '',
         f'{len(rows)} runs; answers verified before measuring (largest Q, every program); checksums equal across all runs of each (data, Q); '
         f'max peak commit {max(r["peak_job_commit_bytes"] for r in rows) / 1e6:.2f} MB.', '',
         f'{reps} repetitions; for each (repetition, Q) the four programs ran back to back (order reversed every other repetition).',
         'mean = mean total ms (build + all queries).  ratio = geometric mean over repetitions of v2 / v3 of the same repetition',
         '(> 1: v3 faster), with its 95% interval (t over log ratios).  wins = repetitions in which v3 was faster.', '']
    for ds in ['dense', 'sparse']:
        for call in ['batch', 'single']:
            L += [f'## {ds} {call}', '', '| Q | v2 mean | v3 mean | v2/v3 (paired) | 95% interval | wins |', '|---:|---:|---:|---:|---:|---:|']
            for q in COUNTS:
                a = {r['repetition']: r['total_ms'] for r in rows if (r['dataset'], r['call'], r['queries'], r['program']) == (ds, call, q, 'v2')}
                b = {r['repetition']: r['total_ms'] for r in rows if (r['dataset'], r['call'], r['queries'], r['program']) == (ds, call, q, 'v3')}
                lr = [math.log(a[k] / b[k]) for k in sorted(a) if k in b]
                m = statistics.mean(lr); s = statistics.stdev(lr) if len(lr) > 1 else 0.0
                h = T975.get(len(lr) - 1, 2.0) * s / math.sqrt(len(lr))
                L.append(f'| {q:,} | {statistics.mean(a.values()):.4g} | {statistics.mean(b.values()):.4g} | {math.exp(m):.3f} | '
                         f'{math.exp(m - h):.3f}–{math.exp(m + h):.3f} | {sum(x > 0 for x in lr)}/{len(lr)} |')
            L.append('')
    (out/'summary.md').write_text('\n'.join(L) + '\n')
    print('\n'.join(L))

if __name__ == '__main__':
    if len(sys.argv) > 2 and sys.argv[1] == '--summarize':
        p = pathlib.Path(sys.argv[2]); rows = [json.loads(x) for x in p.joinpath('samples.jsonl').read_text().splitlines()]
        summarize(p, rows, max(r['repetition'] for r in rows))
    else:
        main()
