# quick_compare: uniform_sparse_20M_uint32 (n = 20,000,000)

R8 protocol via compare/run_experiment.py, 10 runs per cell, mean ms. A smoke run, not a measurement (AGENTS.md section 5).

## total = build + all queries (ms)

| Q | bs0 | zbi |
|---:|---:|---:|
| 100 | 0.238 | 0.131 |
| 1,000 | 0.965 | 1.006 |
| 10,000 | 4.973 | 1.780 |

## build (ms)

| Q | bs0 | zbi |
|---:|---:|---:|
| 100 | 0.018 | 0.010 |
| 1,000 | 0.015 | 0.010 |
| 10,000 | 0.016 | 0.011 |

## peak commit (MB)

| Q | bs0 | zbi |
|---:|---:|---:|
| 100 | 2.5 | 2.5 |
| 1,000 | 2.5 | 2.5 |
| 10,000 | 2.5 | 3.8 |
