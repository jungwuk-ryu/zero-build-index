# quick_compare: uniform_sparse_200M_uint32 (n = 200,000,000)

R8 protocol via compare/run_experiment.py, 10 runs per cell, mean ms. A smoke run, not a measurement (AGENTS.md section 5).

## total = build + all queries (ms)

| Q | bs0 | zbi |
|---:|---:|---:|
| 1,000 | 1.610 | 1.223 |
| 10,000 | 8.876 | 9.759 |

## build (ms)

| Q | bs0 | zbi |
|---:|---:|---:|
| 1,000 | 0.015 | 0.011 |
| 10,000 | 0.020 | 0.011 |

## peak commit (MB)

| Q | bs0 | zbi |
|---:|---:|---:|
| 1,000 | 2.5 | 2.6 |
| 10,000 | 2.5 | 3.8 |
