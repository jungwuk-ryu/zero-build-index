#!/usr/bin/env python3
# Re-implementation of SOSD's official gen_uniform.py (learnedsystems/SOSD),
# producing bit-identical uniform_dense_200M_uint32 / uniform_sparse_200M_uint32.
#   seed = 42 (legacy numpy RandomState, stable across numpy versions)
#   sparse: np.random.randint(0, 4294967295, size=200M, dtype=uint32), sorted
#   dense : np.arange(42, 200M + 42, dtype=uint32)
#   file  : uint64 little-endian count, then the keys
import struct, sys, numpy as np

def write(data, path):
    with open(path, "wb") as f:
        f.write(struct.pack("<Q", len(data)))
        data.tofile(f)
    print("wrote", path, len(data))

def main(outdir, n=200_000_000):
    # The default (n = 200M) writes the two official files.  A smaller n (quick
    # tests, CI) uses the same recipe and names the files by size, e.g.
    # uniform_sparse_20M_uint32; those are not SOSD files.
    tag = f"{n // 1_000_000}M" if n % 1_000_000 == 0 else str(n)
    np.random.seed(42)
    d = np.random.randint(0, 4294967295, size=n, dtype="uint32")
    d.sort()
    write(d, f"{outdir}/uniform_sparse_{tag}_uint32")
    dup = int(n - np.count_nonzero(np.diff(d)))
    print(f"sparse: min={d[0]} max={d[-1]} duplicates={dup}")
    del d
    np.random.seed(42)
    d = np.arange(42, n + 42, dtype="uint32")
    write(d, f"{outdir}/uniform_dense_{tag}_uint32")
    print(f"dense : min={d[0]} max={d[-1]}")

if __name__ == "__main__":
    if len(sys.argv) not in (2, 3):
        sys.exit("usage: gen_sosd_uniform.py OUT_DIR [N]   (N defaults to 200,000,000: the official files)")
    main(sys.argv[1], int(sys.argv[2]) if len(sys.argv) == 3 else 200_000_000)
