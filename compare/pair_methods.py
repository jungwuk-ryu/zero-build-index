"""Paired measurement of several methods of build/zbi_r8bench under the R8 protocol.

Same runs as compare/run_experiment.py (new process through the 512 MB runner,
a sequential pre-read of the data file before every run, hit/miss order
alternating per repetition, the Q order shuffled per repetition), but for each
(repetition, Q) the methods run back to back, in an order reversed every other
repetition, so that the methods compared are measured seconds apart
(AGENTS.md section 5).  The query files are those an earlier
compare/run_experiment.py or compare/quick_compare.py run generated.

usage: python3 compare/pair_methods.py DATA QUERY_PREFIX OUT_DIR [--counts ...] [--repeats N]
       [--method NAME=ENV,ENV ...]
  QUERY_PREFIX: path without .hit.bin / .miss.bin (e.g. work/compare/<run>/zbi/queries)
  --method: a name and the environment it runs with, e.g. bs0=ZBI_METHOD=bs0 or zbi= (default zbi and bs0).
  The first method is the base: the summary gives other/base per Q.
Writes OUT_DIR/samples.jsonl, config.json and summary.md.
"""
import argparse, hashlib, json, math, os, pathlib, random, statistics, subprocess, sys, time

Z = pathlib.Path(__file__).resolve().parents[1]
T975 = {1: 12.706, 2: 4.303, 3: 3.182, 4: 2.776, 5: 2.571, 6: 2.447, 7: 2.365, 8: 2.306, 9: 2.262, 10: 2.228,
        11: 2.201, 12: 2.179, 13: 2.160, 14: 2.145, 15: 2.131, 19: 2.093, 29: 2.045}

def t975(df):
    return T975.get(df) or T975[max(k for k in T975 if k <= df)]

def sha(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(8 << 20), b''): h.update(block)
    return h.hexdigest()

def warm(path):
    with open(path, 'rb') as f:
        while f.read(8 << 20): pass

def meminfo():
    out = {}
    if os.name == 'nt':
        # Windows has no /proc/meminfo.  GetPerformanceInfo's SystemCache (standby list +
        # system working set) is the nearest counterpart of Linux "Cached"; FileHugePages has none.
        import ctypes
        from ctypes import wintypes

        class PerfInfo(ctypes.Structure):
            _fields_ = [('cb', wintypes.DWORD)] + [(n, ctypes.c_size_t) for n in (
                'CommitTotal', 'CommitLimit', 'CommitPeak', 'PhysicalTotal', 'PhysicalAvailable', 'SystemCache',
                'KernelTotal', 'KernelPaged', 'KernelNonpaged', 'PageSize', 'HandleCount', 'ProcessCount', 'ThreadCount')]
        pi = PerfInfo(); pi.cb = ctypes.sizeof(pi)
        if ctypes.windll.psapi.GetPerformanceInfo(ctypes.byref(pi), pi.cb):
            kb = lambda pages: f'{pages * pi.PageSize // 1024} kB'
            out.update(MemTotal=kb(pi.PhysicalTotal), MemAvailable=kb(pi.PhysicalAvailable), SystemCache=kb(pi.SystemCache))
        return out
    try:
        for line in open('/proc/meminfo'):
            k, v = line.split(':', 1)
            if k in ('Cached', 'FileHugePages', 'MemTotal'): out[k] = v.strip()
    except OSError:
        pass
    return out


def cpu_times():
    """(busy, total) system-wide CPU seconds on Windows, None elsewhere.  Two readings around a run give
    the fraction of all logical CPUs that were busy during it (other programs included)."""
    if os.name != 'nt':
        return None
    import ctypes
    from ctypes import wintypes
    idle, kern, user = (wintypes.FILETIME() for _ in range(3))
    ctypes.windll.kernel32.GetSystemTimes(ctypes.byref(idle), ctypes.byref(kern), ctypes.byref(user))
    t = lambda f: ((f.dwHighDateTime << 32) | f.dwLowDateTime) / 1e7
    total = t(kern) + t(user)                      # kernel time includes idle time
    return total - t(idle), total


def pin_driver(cpu):
    """Windows: pin this process, and so the runner and its child that inherit the mask, to one logical CPU."""
    if os.name != 'nt' or cpu is None:
        return False
    import ctypes
    k32 = ctypes.windll.kernel32
    k32.GetCurrentProcess.restype = ctypes.c_void_p
    k32.SetProcessAffinityMask.argtypes = [ctypes.c_void_p, ctypes.c_size_t]
    return bool(k32.SetProcessAffinityMask(k32.GetCurrentProcess(), 1 << cpu))

def execute(args, env, limit):
    p = subprocess.run([str(x) for x in args], capture_output=True, text=True, env=env, encoding='utf-8', errors='replace')
    if p.returncode: raise RuntimeError(f'exit {p.returncode}\n{p.stdout}\n{p.stderr}')
    result = json.loads(p.stdout.strip().splitlines()[-1])
    job = None
    for line in p.stderr.splitlines():
        if line.startswith('{"limit_bytes"'): job = json.loads(line)
    if not job or job['child_exit_code'] or job['peak_job_commit_bytes'] > limit: raise RuntimeError(f'runner check failed: {job}')
    return result, job

def parse_method(text):
    name, _, envs = text.partition('=')
    env = {}
    for item in filter(None, envs.split(',')):
        k, _, v = item.partition('=')
        env[k] = v
    return name, env

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('data', type=pathlib.Path)
    ap.add_argument('queries', help='query file prefix (without .hit.bin / .miss.bin)')
    ap.add_argument('out', type=pathlib.Path)
    ap.add_argument('--counts', type=int, nargs='+', default=[100, 1000, 10000, 100000])
    ap.add_argument('--repeats', type=int, default=10)
    ap.add_argument('--method', action='append', default=None)
    ap.add_argument('--bench', type=pathlib.Path, default=Z/'build'/'zbi_r8bench')
    ap.add_argument('--runner', type=pathlib.Path, default=Z/'build'/'job_runner_linux')
    ap.add_argument('--limit', type=int, default=512000000)
    ap.add_argument('--seed', type=int, default=20261105)
    a = ap.parse_args()
    if a.repeats < 2:
        ap.error('paired intervals need at least two repetitions')
    if min(a.counts) < 1 or len(a.counts) != len(set(a.counts)):
        ap.error('counts must be positive and unique')
    methods = [parse_method(m) for m in (a.method or ['zbi=', 'bs0=ZBI_METHOD=bs0'])]
    hit, miss = pathlib.Path(a.queries + '.hit.bin'), pathlib.Path(a.queries + '.miss.bin')
    # The R8 format has an 8-byte count and (uint32, int64) records.
    for path, needed in ((hit, max(a.counts) // 2), (miss, (max(a.counts) + 1) // 2)):
        with path.open('rb') as f:
            per = int.from_bytes(f.read(8), 'little')
        if path.stat().st_size != 8 + 12 * per or per < needed:
            ap.error(f'invalid or insufficient query records in {path} (need {needed})')
    out = a.out.resolve(); out.mkdir(parents=True, exist_ok=False)
    base_env = {k: v for k, v in os.environ.items() if not k.startswith('ZBI_')}
    envs = {name: dict(base_env, **env) for name, env in methods}
    names = [n for n, _ in methods]
    cfg = {'data': str(a.data), 'data_sha256': sha(a.data), 'bench': str(a.bench), 'bench_sha256': sha(a.bench),
           'runner': str(a.runner), 'limit': a.limit, 'counts': a.counts, 'repeats': a.repeats, 'seed': a.seed,
           'methods': {n: e for n, e in methods}, 'hit_sha256': sha(hit), 'miss_sha256': sha(miss),
           'schedule': 'per (rep, Q): methods in order, reversed on odd reps', 'meminfo_before': meminfo()}
    nh, nm = max(a.counts) // 2, max(a.counts) - max(a.counts) // 2
    for n in names:                                   # every answer of the largest Q checked first
        warm(a.data)
        r, _ = execute([a.runner, a.limit, a.bench, 'verify', a.data, hit, miss, nh, nm, 'hit'], envs[n], a.limit)
        if r['mismatches'] != 0: raise RuntimeError(f'{n}: {r["mismatches"]} mismatches')
        cfg[f'verify_{n}'] = 0
        print(f'verify {n}: 0 mismatches', flush=True)
    rng = random.Random(a.seed)
    rows = []
    for rep in range(a.repeats):
        counts = a.counts.copy(); rng.shuffle(counts)
        order = 'hit' if rep % 2 == 0 else 'miss'
        for q in counts:
            qh, qm = q // 2, q - q // 2
            for n in (names if rep % 2 == 0 else names[::-1]):
                warm(a.data)
                r, j = execute([a.runner, a.limit, a.bench, 'bench', a.data, hit, miss, qh, qm, order], envs[n], a.limit)
                row = dict(rep=rep + 1, queries=q, method=n, order=order, total_ms=r['total_ms'], build_ms=r.get('build_ms'),
                           peak_commit=j['peak_job_commit_bytes'])
                rows.append(row)
                with (out/'samples.jsonl').open('a') as f: f.write(json.dumps(row) + '\n')
        print(f'rep {rep + 1}/{a.repeats} done', flush=True)
    cfg['meminfo_after'] = meminfo()
    (out/'config.json').write_text(json.dumps(cfg, indent=2))
    base = names[0]
    lines = [f'# paired: {a.data.name}', '',
             f'{a.repeats} pairs per Q, methods {", ".join(names)} back to back per (rep, Q), order reversed on odd reps.',
             f'Page cache before: {cfg["meminfo_before"]}; after: {cfg["meminfo_after"]}.', '',
             '## mean total ms', '', '| Q | ' + ' | '.join(names) + ' |', '|---:|' + '---:|' * len(names)]
    for q in a.counts:
        lines.append(f'| {q:,} | ' + ' | '.join(f'{statistics.mean(r["total_ms"] for r in rows if r["queries"] == q and r["method"] == n):.3f}' for n in names) + ' |')
    lines += ['', f'## ratio other / {base} (geometric mean, 95% interval; > 1 means {base} is faster)', '',
              '| Q | ' + ' | '.join(f'{n}/{base}' for n in names[1:]) + ' |', '|---:|' + '---:|' * (len(names) - 1)]
    for q in a.counts:
        cells = []
        for n in names[1:]:
            logs = []
            for rep in range(1, a.repeats + 1):
                b = [r['total_ms'] for r in rows if r['queries'] == q and r['method'] == base and r['rep'] == rep]
                o = [r['total_ms'] for r in rows if r['queries'] == q and r['method'] == n and r['rep'] == rep]
                logs.append(math.log(o[0] / b[0]))
            m = statistics.mean(logs); h = t975(len(logs) - 1) * statistics.stdev(logs) / math.sqrt(len(logs))
            cells.append(f'{math.exp(m):.3f} [{math.exp(m - h):.3f}, {math.exp(m + h):.3f}]')
        lines.append(f'| {q:,} | ' + ' | '.join(cells) + ' |')
    (out/'summary.md').write_text('\n'.join(lines) + '\n')
    print('\n'.join(lines))
    print('PAIR_METHODS_OK')

if __name__ == '__main__':
    main()
