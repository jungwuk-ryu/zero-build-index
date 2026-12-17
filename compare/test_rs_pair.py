"""Smoke-test the shared midterm harness and the unmodified source archive."""
import argparse
import bisect
import csv
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / 'compare' / 'rs_team'


def check_sources():
    for line in (SOURCE / 'SHA256SUMS.txt').read_text().splitlines():
        sha, name = line.split('  ')
        if hashlib.sha256((SOURCE / name).read_bytes()).hexdigest() != sha:
            raise ValueError(f'changed original: {name}')


def write_queries(path, keys, data):
    with path.open('wb') as out:
        out.write(struct.pack('<Q', len(keys)))
        for k in keys:
            pos = bisect.bisect_left(data, k)
            out.write(struct.pack('<Iq', k, pos if pos < len(data) and data[pos] == k else -1))


def replay(exe, results):
    """Outside the timers, compare every answer in both hit/miss orders."""
    from pair_methods import sha
    data = Path(os.environ.get('SOSD_DATA', ROOT / 'data'))
    queries = Path(os.environ.get('ZBI_R8Q', ROOT / 'work' / 'r8q'))
    checked = set()
    total = runs = 0
    for name in ('rs_team', 'rs_trusted', 'rs_team_single', 'rs_trusted_single'):
        folder = results / name
        meta = json.loads((folder / 'meta.json').read_text())
        with (folder / 'samples.csv').open(newline='') as f:
            samples = list(csv.DictReader(f))
        env = os.environ.copy()
        env.pop('ZBI_NOHINT', None)
        if meta['nohint']:
            env['ZBI_NOHINT'] = '1'
        env['ZBI_CALL'] = 'single' if meta['nohint'] else 'batch'
        for ds in ('dense', 'sparse'):
            paths = [data / f'uniform_{ds}_200M_uint32', queries / ds / 'queries.hit.bin',
                     queries / ds / 'queries.miss.bin']
            for path, kind in zip(paths, ('data', 'hit', 'miss')):
                digest = meta[ds][kind + '_sha256']
                if (path, digest) not in checked:
                    if sha(path) != digest:
                        raise ValueError(f'wrong {ds} {kind} hash')
                    checked.add((path, digest))
            for q in meta['counts']:
                rows = [r for r in samples if r['dataset'] == ds and int(r['queries']) == q]
                recorded = {(int(r['hit_checksum']), int(r['miss_checksum'])) for r in rows}
                for program in meta['programs']:
                    env['ZBI_METHOD'] = 'zbi' if program == 'v5' else program
                    for order in ('hit', 'miss'):
                        cmd = [exe.parent / 'job_runner_linux', str(meta['limit']), exe, 'verify',
                               *paths, str(q // 2), str(q - q // 2), order]
                        proc = subprocess.run(cmd, env=env, capture_output=True, text=True, check=True)
                        row = json.loads(proc.stdout)
                        if row['mismatches'] or recorded != {(row['hit_checksum'], row['miss_checksum'])}:
                            raise RuntimeError((ds, program, q, order, row))
                        runs += 1
                        total += q
            print(name, ds, 'counts=', len(meta['counts']), 'orders=2 mismatches=0', flush=True)
    print(f'RS_REPLAY_OK runs={runs} answers={total} mismatches=0')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build', type=Path, default=ROOT / 'build')
    parser.add_argument('--replay', type=Path, help='also verify every Q in a Linux result archive')
    args = parser.parse_args()
    check_sources()
    exe = args.build.resolve() / ('rs_pair.exe' if os.name == 'nt' else 'rs_pair')
    with tempfile.TemporaryDirectory() as scratch:
        root = Path(scratch)
        data, hit, miss = (root / s for s in ('data', 'hit', 'miss'))
        # Duplicates straddle the 65,536-row boundary. Make the last chunk short.
        keys = [2 * i for i in range(131100)]
        keys[65400:65700] = [keys[65400]] * 300
        data.write_bytes(struct.pack('<Q' + str(len(keys)) + 'I', len(keys), *keys))
        hits = [0, 2, keys[65536], keys[65700], keys[-1]] * 620
        misses = [1, keys[65536] + 2, keys[-1] - 1, 0xffffffff] * 550
        write_queries(hit, hits, keys)
        write_queries(miss, misses, keys)
        env = os.environ.copy()
        env.pop('ZBI_NOHINT', None)
        checksums = set()
        for call in ('batch', 'single'):
            env['ZBI_CALL'] = call
            if call == 'single':
                env['ZBI_NOHINT'] = '1'
            for method in ('rs_team', 'rs_trusted', 'zbi'):
                env['ZBI_METHOD'] = method
                for order in ('hit', 'miss'):
                    cmd = [exe, 'verify', data, hit, miss, str(len(hits)), str(len(misses)), order]
                    row = json.loads(subprocess.check_output(cmd, env=env))
                    if row['method'] != method or row['mismatches'] != 0:
                        raise RuntimeError(row)
                    if method != 'zbi' and not row['built_chunks']:
                        raise RuntimeError('spline model was not exercised')
                    checksums.add((row['hit_checksum'], row['miss_checksum']))
                    if abs(row['total_ms'] - row['initial_build_ms'] - row['plan_ms']
                           - row['hit_ms'] - row['miss_ms']) > 1e-6:
                        raise RuntimeError('inconsistent timing')
        if len(checksums) != 1:
            raise RuntimeError('checksums differ')
        # Check that verification actually consumes the independent positions.
        with hit.open('r+b') as f:
            f.seek(12)
            f.write(struct.pack('<q', -1))
        failure = subprocess.run(cmd, env=env, capture_output=True)
        if failure.returncode != 3 or json.loads(failure.stdout)['mismatches'] != 1:
            raise RuntimeError('corrupted oracle not detected')
    print('RS_PAIR_OK', flush=True)
    if args.replay:
        replay(exe, args.replay)


if __name__ == '__main__':
    main()
