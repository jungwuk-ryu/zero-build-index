# quick_compare: uniform_sparse_200M_uint32 (n = 200,000,000)

R8 protocol via compare/run_experiment.py, 5 runs per cell, mean ms. A smoke run, not a measurement (AGENTS.md section 5).

## total = build + all queries (ms)

| Q | bs0 | zbi |
|---:|---:|---:|
| 1,000 | 1.506 | 2.214 |
| 10,000 | 8.820 | 15.195 |
| 100,000 | 61.643 | 19.319 |
| 1,000,000 | 591.863 | 75.895 |

## build (ms)

| Q | bs0 | zbi |
|---:|---:|---:|
| 1,000 | 0.013 | 0.014 |
| 10,000 | 0.020 | 0.016 |
| 100,000 | 0.011 | 0.014 |
| 1,000,000 | 0.013 | 0.015 |

## peak commit (MB)

| Q | bs0 | zbi |
|---:|---:|---:|
| 1,000 | 2.5 | 2.6 |
| 10,000 | 2.5 | 3.9 |
| 100,000 | 2.5 | 7.8 |
| 1,000,000 | 2.5 | 16.2 |
