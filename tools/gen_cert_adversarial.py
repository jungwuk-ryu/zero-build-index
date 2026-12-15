# SOSD-format (u64 n, then n uint32) files that stress block certificates.
import numpy as np, sys, os
out = sys.argv[1]
BLK = 16384          # keys per 64 KB block; block b starts at key index 16384*b - 2 (b >= 1)
def first(b): return 0 if b == 0 else BLK * b - 2
def save(name, a):
    a = np.asarray(a, dtype=np.uint64)
    assert np.all(a[1:] >= a[:-1]) and a.max() <= 0xFFFFFFFF
    with open(os.path.join(out, name), "wb") as f:
        f.write(np.uint64(len(a)).tobytes()); f.write(a.astype(np.uint32).tobytes())
    print(name, len(a), int(a[0]), int(a[-1]))
rng = np.random.default_rng(11)
n = 3_000_000
# 1) arithmetic runs; at every 3rd block boundary the first key duplicates the previous one
a = np.arange(n, dtype=np.int64) + 1000
d = np.zeros(n, dtype=np.int64)
for b in range(1, n // BLK + 1, 3):
    s = first(b)
    if s < n: d[s:] -= 1
save("cert_dup_boundary", a + d)
# 2) arithmetic runs with gaps: some exactly at block starts, some inside blocks, some at the last key of a block
d = np.zeros(n, dtype=np.int64)
for b in range(1, n // BLK + 1):
    s = first(b)
    if s >= n: break
    r = b % 4
    if r == 0: d[s:] += 1000                      # gap at the block start (block stays certifiable)
    elif r == 1: d[s + 7777:] += 1                # gap inside the block (block not arithmetic)
    elif r == 2 and s + BLK - 1 < n: d[s + BLK - 1:] += 5   # gap at the block's last key
save("cert_gaps", a + d)
# 3) dense run ending exactly at 2^32-1 (uint32 wrap in the arithmetic check)
m = 1_000_000
save("cert_top", np.arange(2**32 - m, 2**32, dtype=np.int64))
# 4) dense with a duplicated tail and random duplicate runs
b = np.arange(n, dtype=np.int64) * 1 + 5
dup = rng.choice(n - 1, 40, replace=False)
b2 = np.sort(np.concatenate([b, b[dup]]))
save("cert_dupruns", np.concatenate([b2, np.full(5, b2[-1])]))
# 5) small dense (fewer keys than one block)
save("cert_small", np.arange(10_000, dtype=np.int64) + 77)
