# Adversarial / edge-case SOSD-format uint32 files for robustness tests.
import numpy as np, struct, sys, os
out = sys.argv[1]; os.makedirs(out, exist_ok=True)
rng = np.random.default_rng(7)
def write(name, a):
    a = np.sort(np.asarray(a, dtype=np.uint64)).astype(np.uint32)
    with open(os.path.join(out, name), "wb") as f:
        f.write(struct.pack("<Q", len(a))); f.write(a.tobytes())
    print(f"{name}: n={len(a)} min={a.min()} max={a.max()} distinct={len(np.unique(a))}")
n = 10_000_000
write("outlier_10M", np.concatenate([np.arange(n - 1), [2**32 - 1]]))               # one huge outlier
write("exponential_10M", np.floor(np.exp(np.linspace(0, np.log(2**32 - 1), n))))     # extreme skew, dups at the start
write("lognormal_10M", np.clip(rng.lognormal(10, 2.5, n), 0, 2**32 - 1))            # heavy tail
write("clusters_10M", np.concatenate([rng.integers(0, 1000, n // 2), 2**31 + rng.integers(0, 10**6, n // 2) * 7]))
write("staircase_10M", np.repeat(np.arange(n // 1000) * 4096, 1000))                 # runs of 1000 duplicates
write("alldup_1M", np.full(1_000_000, 7))
write("single_1", [123456789])
write("pair_2", [0, 2**32 - 1])
write("dense_small_1000", np.arange(1000) + 5)
